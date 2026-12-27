#!/usr/bin/env python3
"""t24: deterministic MQTT failure-path broker for issue-24 leak repro.

Mimics the tenclass xiaozhi MQTT gateway just enough to drive the device
through the exact field-failure sequence seen in evidence/t23 (s6/s7/s9):

    connect -> server pushes mcp initialize + tools/list (paged)
            -> device publishes the ~7KB / ~5KB tool-list replies
            -> broker FAILS the connection mid-exchange (like the field
               "Writing didn't complete in specified timeout" / RST stalls)
            -> device esp-mqtt auto-reconnects after ~10s
            -> server re-sends initialize + tools/list  -> repeat

After --cycles failures the broker switches to "healthy" mode and serves
one clean exchange (recovery check), then keeps the connection up until
--seconds elapses.

Failure modes (--mode):
  rst         close the socket with unread inbound data (-> RST), the device
              write fails immediately ("Writing failed" signature)
  window-zero stop reading entirely; requires small lwip TCP_SND_BUF on the
              device to produce the 10s poll-timeout signature; use rst unless
              you rebuilt with the small-buffer sdkconfig.

Usage:
    python scripts/t24_fake_broker.py --port 1883 --cycles 5 --seconds 240 \
        --out t24_broker.log

Plain TCP (no TLS): EspMqtt selects MQTT_TRANSPORT_OVER_TCP for ports != 8883.
The device firmware needs the [DEBUG-t24] endpoint override in
MqttProtocol::StartMqttClient to be redirected here.
"""

import argparse
import json
import socket
import ssl
import struct
import sys
import threading
import time

LOG_LOCK = threading.Lock()
OUT_PATH = ""  # set by run() for live appending


def log(lines, msg):
    stamp = time.strftime("%H:%M:%S")
    line = f"[{stamp}] {msg}"
    with LOG_LOCK:
        print(line, flush=True)
        lines.append(line)
        if OUT_PATH:
            with open(OUT_PATH, "a", encoding="utf-8") as f:
                f.write(line + "\n")


# ---------------------------------------------------------------- MQTT wire

def encode_remaining_length(n):
    out = bytearray()
    while True:
        b = n % 128
        n //= 128
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def decode_remaining_length(recv):
    """recv: callable(n)->bytes exactly n bytes. Returns (value, raw_bytes)."""
    raw = b""
    mult = 1
    value = 0
    while True:
        b = recv(1)
        raw += b
        value += (b[0] & 0x7F) * mult
        if not (b[0] & 0x80):
            return value, raw
        mult *= 128


def build_publish(topic: str, payload: bytes) -> bytes:
    data = struct.pack("!H", len(topic)) + topic.encode() + payload
    return b"\x30" + encode_remaining_length(len(data)) + data


def build_connack() -> bytes:
    return b"\x20\x02\x00\x00"


def build_suback(msg_id: bytes) -> bytes:
    return b"\x90\x03" + msg_id + b"\x00"


def build_pingresp() -> bytes:
    return b"\xd0\x00"


class RecvTimeout(Exception):
    pass


def make_recv(conn, timeout, lines, tag):
    def recv(n):
        conn.settimeout(timeout)
        buf = b""
        while len(buf) < n:
            try:
                chunk = conn.recv(n - len(buf))
            except socket.timeout:
                raise RecvTimeout()
            if not chunk:
                raise ConnectionError(f"{tag}: peer closed")
            buf += chunk
        return buf
    return recv


# ------------------------------------------------------------- broker logic

class FakeBroker:
    def __init__(self, args):
        self.args = args
        self.lines = []
        self.cycle = 0
        self.stop = False

    # --- one device connection (may span reconnects handled by caller)
    def serve_connection(self, conn, addr, t_end):
        lines = self.lines
        tag = f"cycle{self.cycle}"
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if self.args.mode == "window-zero":
            # tiny receive buffer: once we stop reading, the device's ~7.2KB
            # tools/list publish exceeds sndbuf(5760)+rcvbuf and blocks in
            # esp-mqtt's 10s poll -> exact field signature
            # "Writing didn't complete in specified timeout"
            try:
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            except OSError as e:
                log(lines, f"{tag}: SO_RCVBUF set failed: {e}")
        recv = make_recv(conn, 30, lines, tag)
        log(lines, f"{tag}: device connected from {addr}")
        topic = "xiaozhi/device"
        next_id = [10001]
        seen_initialize_reply = threading.Event()

        def send_packet(data, what):
            try:
                conn.sendall(data)
                log(lines, f"{tag}: -> {what} ({len(data)}B)")
                return True
            except OSError as e:
                log(lines, f"{tag}: -> {what} FAILED: {e}")
                return False

        def read_packet(what_expected):
            hdr = recv(1)
            ptype = hdr[0] >> 4
            length, raw_len = decode_remaining_length(recv)
            body = recv(length) if length else b""
            return ptype, body

        # 1) CONNECT -> CONNACK
        try:
            ptype, body = read_packet("CONNECT")
        except (RecvTimeout, ConnectionError) as e:
            log(lines, f"{tag}: no CONNECT: {e}")
            return False
        if ptype != 1:
            log(lines, f"{tag}: expected CONNECT got ptype={ptype}")
            return False
        send_packet(build_connack(), "CONNACK")

        # reader thread: consume device publishes, extract topic + MCP replies
        inbound = {"topic": topic, "replies": [], "closed": False}
        stall_flag = {"now": False}  # window-zero mode: stop draining on demand

        def reader():
            try:
                r = make_recv(conn, 1, lines, tag)
                while not self.stop:
                    if stall_flag["now"]:
                        time.sleep(0.2)
                        continue
                    try:
                        hdr = r(1)
                    except RecvTimeout:
                        continue
                    except ConnectionError:
                        break
                    ptype = hdr[0] >> 4
                    length, _ = decode_remaining_length(r)
                    body = r(length) if length else b""
                    if ptype == 3:  # PUBLISH qos0
                        tlen = struct.unpack("!H", body[:2])[0]
                        t = body[2:2 + tlen].decode(errors="replace")
                        payload = body[2 + tlen:]
                        inbound["topic"] = t
                        log(lines, f"{tag}: <- PUBLISH topic={t} {len(payload)}B")
                        try:
                            obj = json.loads(payload)
                            p = obj.get("payload", {})
                            inbound["replies"].append((p.get("id"), len(payload)))
                        except Exception:
                            pass
                    elif ptype == 8:  # SUBSCRIBE
                        send_packet(build_suback(body[:2]), "SUBACK")
                    elif ptype == 12:  # PINGREQ
                        send_packet(build_pingresp(), "PINGRESP")
                    elif ptype == 14:  # DISCONNECT
                        break
            except (ConnectionError, OSError):
                pass
            inbound["closed"] = True

        def mcp(method, params, mid):
            env = {"session_id": "", "type": "mcp",
                   "payload": {"jsonrpc": "2.0", "id": mid, "method": method, "params": params}}
            return build_publish(inbound["topic"], json.dumps(env, ensure_ascii=False).encode())

        th = threading.Thread(target=reader, daemon=True)
        th.start()

        def wait_reply(expected_id, timeout=20):
            t0 = time.time()
            base = len(inbound["replies"])
            while time.time() - t0 < timeout:
                if len(inbound["replies"]) > base:
                    rid, size = inbound["replies"][-1]
                    return rid, size
                if inbound["closed"]:
                    return None, 0
                time.sleep(0.05)
            return None, 0

        # window-zero stall cycle: drain one healthy exchange, then burst 3x
        # tools/list and stop reading entirely. With device lwip sndbuf (5760)
        # + our rcvbuf exhausted, the next 7.2KB publish blocks inside
        # esp-mqtt's 10s poll -> "Writing didn't complete in specified timeout"
        # -> abort -> DISCONNECTED + failed publishes + alerts (exact field
        # s6/s9 cycle shape).
        if self.args.mode == "window-zero" and self.cycle < self.args.cycles:
            mid = next_id[0]; next_id[0] += 1
            send_packet(mcp("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                           "clientInfo": {"name": "t24-fake", "version": "1.0"}}, mid),
                        f"mcp initialize id={mid}")
            wait_reply(mid)
            mid = next_id[0]; next_id[0] += 1
            send_packet(mcp("tools/list", {}, mid), f"mcp tools/list id={mid}")
            wait_reply(mid, timeout=25)
            stall_flag["now"] = True
            log(lines, f"{tag}: STALL: reader paused, bursting 3x tools/list, holding {self.args.stall_seconds}s")
            for _ in range(3):
                mid = next_id[0]; next_id[0] += 1
                send_packet(mcp("tools/list", {}, mid), f"mcp tools/list (stall burst) id={mid}")
            time.sleep(self.args.stall_seconds)
            try:
                conn.close()
            except OSError:
                pass
            self.cycle += 1
            log(lines, f"{tag}: stall cycle complete, socket closed")
            return False

        ok = True
        # The device does not validate the downlink topic (MqttProtocol::OnMessage
        # ignores it), so we can push on a placeholder topic; once the device
        # publishes, inbound["topic"] mirrors its real topic anyway.

        # initialize
        mid = next_id[0]; next_id[0] += 1
        ok &= send_packet(mcp("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                             "clientInfo": {"name": "t24-fake", "version": "1.0"}}, mid),
                          f"mcp initialize id={mid}")
        rid, size = wait_reply(mid)
        log(lines, f"{tag}: initialize reply id={rid} size={size}")

        # tools/list page 1
        mid = next_id[0]; next_id[0] += 1
        ok &= send_packet(mcp("tools/list", {}, mid), f"mcp tools/list id={mid}")
        rid, size1 = wait_reply(mid, timeout=25)
        log(lines, f"{tag}: tools/list#1 reply id={rid} size={size1}")

        # tools/list page 2 (cursor: server learned nextCursor in real flow; we just re-ask,
        # the device replies from the beginning again -- same size class, fine for repro)
        mid = next_id[0]; next_id[0] += 1
        ok &= send_packet(mcp("tools/list", {}, mid), f"mcp tools/list id={mid}")
        rid, size2 = wait_reply(mid, timeout=25)
        log(lines, f"{tag}: tools/list#2 reply id={rid} size={size2}")

        if not ok or inbound["closed"]:
            log(lines, f"{tag}: connection dropped during exchange")
            self.cycle += 1
            return False

        # 3) fail the connection the way the field did
        self.cycle += 1
        if self.cycle <= self.args.cycles:
            log(lines, f"{tag}: FAIL (rst): closing with unread data")
            # push one more request right before killing so a big publish is in flight
            mid = next_id[0]; next_id[0] += 1
            send_packet(mcp("tools/list", {}, mid), f"mcp tools/list (rst bait) id={mid}")
            time.sleep(0.4)
            try:
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            except OSError:
                pass
            conn.close()
            return False
        else:
            log(lines, f"{tag}: HEALTHY mode — keeping connection, serving pings")
            while not self.stop and not inbound["closed"] and time.time() < t_end:
                time.sleep(0.5)
            conn.close()
            return True

    def run(self):
        global OUT_PATH
        OUT_PATH = self.args.out
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        # NOTE: no SO_REUSEADDR — on Windows it lets a second process hijack the
        # port while a zombie still holds it; we want a loud bind failure instead.
        # SO_RCVBUF must be set on the LISTENING socket BEFORE bind so accepted
        # sockets inherit it (setting it after accept does not cap the Windows
        # receive-window autotuning). 1024B + device lwip sndbuf 5760B < one
        # 7.4KB tools/list reply -> guaranteed mid-publish write stall.
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
        srv.bind((self.args.listen, self.args.port))
        srv.listen(1)
        srv.settimeout(1.0)
        log(self.lines, f"listening on {self.args.listen}:{self.args.port} "
                        f"mode={self.args.mode} cycles={self.args.cycles}")
        t_end = time.time() + self.args.seconds
        while time.time() < t_end and not self.stop:
            try:
                conn, addr = srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            if self.args.tls_cert:
                try:
                    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                    ctx.load_cert_chain(self.args.tls_cert, self.args.tls_key)
                    conn = ctx.wrap_socket(conn, server_side=True)
                except (ssl.SSLError, OSError) as e:
                    log(self.lines, f"TLS handshake failed from {addr}: {e}")
                    try:
                        conn.close()
                    except OSError:
                        pass
                    continue
            try:
                self.serve_connection(conn, addr, t_end)
            except Exception as e:  # keep the broker alive no matter what
                log(self.lines, f"connection error: {e!r}")
            # small gap so the device's auto-reconnect (10s) is the pacer
            time.sleep(0.5)
        srv.close()
        log(self.lines, f"done. total device connections: {self.cycle}")
        if self.args.out:
            with open(self.args.out, "w", encoding="utf-8") as f:
                f.write("\n".join(self.lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--listen", default="127.0.0.1",
                    help="监听地址，缺省 %(default)s（工单 51：loopback——调试注入器"
                         "不默认暴露局域网；真机联调需显式 --listen 0.0.0.0 并在设备侧可达）")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--cycles", type=int, default=5, help="failed cycles before healthy mode")
    ap.add_argument("--mode", choices=["rst", "window-zero"], default="rst")
    ap.add_argument("--tls-cert", default="", help="server cert PEM (enables TLS)")
    ap.add_argument("--tls-key", default="")
    ap.add_argument("--stall-seconds", type=int, default=25)
    ap.add_argument("--seconds", type=int, default=240, help="total broker lifetime")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    # 显式警告（工单 51 / 审计 Q-04）：非 loopback 监听 = 局域网可达的无认证
    # 明文注入器；无 TLS 时任何同网段主机都可连接并被注入伪造 broker 流量
    if args.listen not in ("127.0.0.1", "localhost", "::1"):
        warn = (f"[WARN] 监听 {args.listen}:{args.port} —— 非 loopback，局域网内任意主机可连；"
                "本调试 broker 无认证")
        if not args.tls_cert:
            warn += "且无 TLS（明文 MQTT）。仅限受控测试网络使用"
        print(warn, file=sys.stderr)
    try:
        FakeBroker(args).run()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
