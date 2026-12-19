#!/usr/bin/env python3
"""工单 26 反馈环：一条命令产出语音会话前/中/后三点内存曲线 + 归因 + 裁决。

流程（状态感知，自动跟随 StateMachine 日志转移）：
  1. 硬复位 → 等待 boot 至 idle 稳态（默认 70s）→ heapstat（T_before）
  2. 会话 #1（voicetrig 远程唤醒路径：开通道 + detect 文本 → 服务器 TTS 播报）
     - listening/speaking 期间 heapstat×N + qstat×N
     - 等 TTS 播完回 listening → BOOT 双击关闭
  3. 关闭后 +5s/+20s/+60s heapstat（滞留平台期）
  4. 会话 #2（BOOT 双击手动路径：listening 30s → 双击关闭）
  5. 裁决：会话窗（connecting→最终 idle）内 minimal internal free ≥ 15360 → GREEN，否则 RED

用法（IDF python 环境；pyserial 为 esptool 依赖）：
    python scripts/t26_session_loop.py --port COM10 --out t26_run.log
    python scripts/t26_session_loop.py --port COM10 --flash   # 先烧录 build/ 再跑

固件需含 [DEBUG-t26] 插桩（afe.init/create、as.evp、mq.open/close 探针 + qstat 命令）。
串口关闭可能触发设备复位（工单 21 观察项）——抓取完成后复位无害。
"""

import argparse
import re
import subprocess
import sys
import time

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

LINE_RE = re.compile(r"^I \((\d+)\)")
STATE_RE = re.compile(r"State: (\w+) -> (\w+)")
HEAP_RE = re.compile(r"internal free=(\d+) min=(\d+) largest=(\d+) \| psram free=(\d+)")
PROBE_RE = re.compile(r"\[DEBUG-t26\] (\S+) free=(\d+) min=(\d+) largest=(\d+) psram=(\d+)")
QSTAT_RE = re.compile(r"state=(\d+) dec=(\d+) send=(\d+) enc=(\d+) play=(\d+) bytes=(\d+)")

TARGET_MIN_FREE = 15360  # 验收线：会话期 minimal internal free ≥ 15KB


class Loop:
    def __init__(self, ser, log):
        self.ser = ser
        self.log = log
        self.buf = b""
        self.state = "booting"
        self.events = []          # (t_wall, kind, detail)
        self.heapstats = []       # (t_wall, device_ms, free, min, largest, psram, tasks_raw)
        self.probes = []          # (t_wall, device_ms, point, free, min, largest, psram)
        self.qstats = []          # (t_wall, device_ms, tuple)
        self.pending_heapstat = False
        self.pending_qstat = False
        self.session1_opened = False
        self.session1_closed = False
        self.session2_opened = False
        self.session2_closed = False
        self.t_speaking_seen = None
        self.t_listening_after_speak = None
        self.last_send = 0.0

    def now(self):
        return time.monotonic() - self.t0

    def send(self, line, tag=""):
        self.ser.write((line + "\n").encode("utf-8"))
        self.ser.flush()
        self.log.write(f"\n>>>> SENT({self.now():.1f}s): {line}\n".encode("utf-8"))
        self.log.flush()
        print(f"[loop {self.now():6.1f}s] >>> {line} {tag}")
        self.last_send = time.monotonic()
        self.events.append((self.now(), "send", line))

    def boot_double_click(self, why, activate=False):
        # t24 配方：按压 <800ms、间隔 <400ms = ToggleChat；
        # 注入前需 screen chat 激活 framework（休眠/legacy 态按键注入被丢弃）
        if activate:
            self.send("screen chat")
            self.feed(time.monotonic() + 1.5)
        self.send("key boot down")
        time.sleep(0.12)
        self.send("key boot up")
        time.sleep(0.30)
        self.send("key boot down")
        time.sleep(0.12)
        self.send("key boot up")
        self.events.append((self.now(), "doubleclick", why))

    def close_session(self, why, timeout=70):
        """双击关闭会话：speaking 态第一击=AbortSpeaking→listening，再双击=CloseAudioChannel。"""
        deadline = time.monotonic() + timeout
        clicks = 0
        while time.monotonic() < deadline and clicks < 4:
            self.feed(time.monotonic() + 0.3)
            if self.state in ("idle", "booting"):
                return True
            if self.state in ("listening", "speaking"):
                self.boot_double_click(f"{why}(state={self.state})", activate=(clicks == 0))
                clicks += 1
                self.feed(time.monotonic() + 3)
        return self.state in ("idle", "booting")

    def feed(self, deadline):
        """读到 deadline（monotonic），逐行解析。"""
        while time.monotonic() < deadline:
            chunk = self.ser.read(4096)
            if chunk:
                self.buf += chunk
                self.log.write(chunk)
                try:
                    sys.stdout.write(chunk.decode("utf-8", errors="replace"))
                    sys.stdout.flush()
                except Exception:
                    pass
                while b"\n" in self.buf:
                    line, self.buf = self.buf.split(b"\n", 1)
                    self.parse_line(line.decode("utf-8", errors="replace").rstrip())
            else:
                time.sleep(0.02)

    def parse_line(self, line):
        if "main_task: Started on CPU0" in line or "ESP-ROM:" in line:
            # 设备复位（崩溃或串口关 port 复位，工单 21 观察项）——记录时刻
            self.state = "booting"
            self.events.append((self.now(), "RESET", line[:60]))
            print(f"[loop {self.now():6.1f}s] *** DEVICE RESET ***")
        m = LINE_RE.match(line)
        dev_ms = int(m.group(1)) if m else -1
        m = STATE_RE.search(line)
        if m and "StateMachine" in line:
            old, new = m.group(1), m.group(2)
            self.state = new
            self.events.append((self.now(), "state", f"{old}->{new}"))
            print(f"[loop {self.now():6.1f}s] STATE {old} -> {new}")
            return
        if "CMD> heapstat" in line:
            self.pending_heapstat = True
            return
        if self.pending_heapstat and "internal free=" in line:
            self.pending_heapstat = False
            m = HEAP_RE.search(line)
            if m:
                self.heapstats.append((self.now(), dev_ms, int(m.group(1)), int(m.group(2)),
                                       int(m.group(3)), int(m.group(4)), line))
            return
        if "CMD> qstat" in line:
            self.pending_qstat = True
            return
        if self.pending_qstat:
            self.pending_qstat = False
            m = QSTAT_RE.search(line)
            if m:
                self.qstats.append((self.now(), dev_ms) + tuple(int(g) for g in m.groups()))
            return
        m = PROBE_RE.search(line)
        if m:
            self.probes.append((self.now(), dev_ms, m.group(1), int(m.group(2)),
                                int(m.group(3)), int(m.group(4)), int(m.group(5))))
            print(f"[loop {self.now():6.1f}s] PROBE {m.group(1)} free={m.group(2)} min={m.group(3)}")


def verdict(loop, marks):
    """会话窗 minimal free 裁决 + 归因表打印。"""
    t_sess_begin, t_sess_end = marks["session_window"]
    samples = []
    for (t, dev, free, mn, largest, psram, _raw) in loop.heapstats:
        if t_sess_begin <= t <= t_sess_end:
            samples.append((t, free, mn))
    for (t, dev, point, free, mn, largest, psram) in loop.probes:
        if t_sess_begin <= t <= t_sess_end:
            samples.append((t, free, mn))
    if not samples:
        return "NO-DATA（会话窗内无采样——检查固件插桩/触发时序）"
    min_free = min(s[1] for s in samples)
    min_min = min(s[2] for s in samples)
    ok = min_free >= TARGET_MIN_FREE
    print("\n" + "=" * 72)
    print(f"裁决: {'GREEN' if ok else 'RED'}  会话窗[{t_sess_begin:.0f}s..{t_sess_end:.0f}s] "
          f"采样 {len(samples)} 点  min(free)={min_free}  min(minimal)={min_min}  "
          f"（验收线 {TARGET_MIN_FREE}）")
    return "GREEN" if ok else "RED"


def attribution(loop):
    def probe(point, which=3):
        for p in loop.probes:
            if p[2] == point:
                return p[which]
        return None
    print("-" * 72)
    print("归因（插桩 Δ，internal free）:")
    pairs = [
        ("AFE#2 创建(含内部任务)", "afe.create.before", "afe.task.after"),
        ("UDP 通道(任务+socket)", "mq.open.hello.done", "mq.open.udp.connected"),
        ("UDP 关闭回收", "mq.close.enter", "mq.close.udp.freed"),
    ]
    for label, a, b in pairs:
        pa, pb = probe(a), probe(b)
        if pa is not None and pb is not None:
            print(f"  {label:28s} {a}({pa}) -> {b}({pb})  Δ={pa - pb:+d}B")
    if loop.heapstats:
        first = loop.heapstats[0]
        last = loop.heapstats[-1]
        print(f"  {'会话前 idle':28s} free={first[2]}")
        print(f"  {'末次 heapstat':28s} free={last[2]}（滞留 = 会话前 - 末次）")
    if loop.qstats:
        qb = max(q[7] for q in loop.qstats)
        print(f"  {'队列 payload 峰值':28s} {qb}B")
    print("-" * 72)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default="COM10")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--flash", action="store_true", help="先 idf.py flash 再跑")
    ap.add_argument("--boot-wait", type=float, default=70.0)
    ap.add_argument("--listen-hold", type=float, default=30.0,
                    help="会话#2 listening 保持秒数")
    ap.add_argument("--post-close-wait", type=float, default=60.0)
    ap.add_argument("--out", default="t26_session_loop.log")
    args = ap.parse_args()

    if args.flash:
        print("[loop] flashing build/ ...")
        r = subprocess.run([sys.executable, str(__import__("pathlib").Path(__file__).parent / "rlcd_flash.py"),
                            "--port", args.port], capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout[-2000:])
            print(r.stderr[-2000:])
            raise SystemExit("[loop] flash failed")

    import serial
    print("[loop] hard reset via esptool ...")
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", args.port,
                    "--before", "usb_reset", "--after", "hard_reset", "--no-stub", "chip_id"],
                   check=True, capture_output=True, timeout=60)

    ser = None
    for i in range(10):
        try:
            ser = serial.Serial(args.port, args.baud, timeout=0.25)
            break
        except Exception as err:
            print(f"[loop] open {args.port} failed ({err}); retry {i+1}/10")
            time.sleep(1.0)
    if ser is None:
        raise SystemExit("[loop] cannot open port")

    loop = Loop(ser, open(args.out, "wb"))
    loop.t0 = time.monotonic()
    t_start = time.monotonic()

    try:
        # ---- 阶段 1：boot → idle 稳态 ----
        loop.feed(t_start + args.boot_wait)
        loop.send("heapstat", "(T_before)")
        loop.feed(time.monotonic() + 2)
        loop.send("qstat")
        loop.feed(time.monotonic() + 2)

        # ---- 阶段 2：会话 #1（voicetrig 唤醒路径 + 服务器 TTS）----
        t_open = loop.now()
        loop.send("voicetrig", "(会话#1 唤醒路径)")
        # 等 listening（AFE 创建窗）
        t_deadline = time.monotonic() + 30
        while loop.state not in ("listening",) and time.monotonic() < t_deadline:
            loop.feed(time.monotonic() + 0.5)
        loop.feed(time.monotonic() + 3)
        loop.send("heapstat", "(listening)")
        loop.send("qstat")
        loop.feed(time.monotonic() + 2)

        # 等 speaking（TTS 播报）
        t_deadline = time.monotonic() + 40
        while loop.state != "speaking" and time.monotonic() < t_deadline:
            loop.feed(time.monotonic() + 0.5)
        if loop.state == "speaking":
            loop.t_speaking_seen = loop.now()
            loop.feed(time.monotonic() + 4)
            loop.send("heapstat", "(speaking+4s)")
            loop.send("qstat")
            loop.feed(time.monotonic() + 8)
            loop.send("heapstat", "(speaking+12s)")
            loop.send("qstat")
            # 等回 listening（TTS 播完，realtime 模式）
            t_deadline = time.monotonic() + 90
            while loop.state == "speaking" and time.monotonic() < t_deadline:
                loop.feed(time.monotonic() + 0.5)
            loop.t_listening_after_speak = loop.now()
            loop.feed(time.monotonic() + 3)
            loop.send("heapstat", "(TTS 播完回 listening)")
        else:
            print("[loop] WARN: 40s 内未进入 speaking（服务器未回 TTS？）")

        # 关闭会话 #1：listening 态双击 = CloseAudioChannel（speaking 则先打断）
        closed = loop.close_session("关闭会话#1")
        print(f"[loop] 会话#1 关闭: {'ok' if closed else 'FAIL state=' + loop.state}")
        loop.feed(time.monotonic() + 5)
        loop.send("heapstat", "(close+5s)")
        loop.feed(time.monotonic() + 15)
        loop.send("heapstat", "(close+20s)")
        loop.feed(time.monotonic() + 40)
        loop.send("heapstat", "(close+60s 平台期)")
        loop.feed(time.monotonic() + 2)
        t_sess1_end = loop.now()

        # ---- 阶段 3：会话 #2（BOOT 双击手动路径，验证 AFE 复用）----
        t2 = loop.now()
        loop.boot_double_click("会话#2 手动开", activate=True)
        t_deadline = time.monotonic() + 30
        while loop.state not in ("listening",) and time.monotonic() < t_deadline:
            loop.feed(time.monotonic() + 0.5)
        loop.feed(time.monotonic() + 3)
        loop.send("heapstat", "(会话#2 listening)")
        loop.send("qstat")
        loop.feed(time.monotonic() + args.listen_hold)
        loop.send("heapstat", "(会话#2 listening+%ds)" % args.listen_hold)
        closed2 = loop.close_session("关闭会话#2")
        print(f"[loop] 会话#2 关闭: {'ok' if closed2 else 'FAIL state=' + loop.state}")
        loop.feed(time.monotonic() + 5)
        loop.send("heapstat", "(会话#2 close+5s)")
        loop.feed(time.monotonic() + 25)
        loop.send("heapstat", "(会话#2 close+30s)")
        loop.feed(time.monotonic() + args.post_close_wait)
        loop.send("heapstat", "(末态平台)")
        loop.feed(time.monotonic() + 3)
        t_all_end = loop.now()
    finally:
        loop.log.close()
        ser.close()

    marks = {"session_window": (t_open, t_all_end)}
    attribution(loop)
    result = verdict(loop, marks)
    print(f"[loop] log -> {args.out}")
    return 0 if result == "GREEN" else 1


if __name__ == "__main__":
    sys.exit(main())
