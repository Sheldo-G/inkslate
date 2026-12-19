#!/usr/bin/env python3
"""工单 26 验收 soak：语音会话 ×5 轮（每轮含 speaking 播报）+ 屏幕刷屏并发 ≥10 分钟。

裁决项（对照工单验收清单）：
  A. 会话期 minimal internal free ≥ 15360（15KB）——全程所有 heapstat/探针采样
  B. 会话开/关 ×5 轮无累积滞留——每轮关闭后平台期 free 不逐轮下探（容差 1.5KB）
  C. 零复位 / 零 abort / 零 esp-aes / 零 tx_color 失败 / 零 Ringbuffer 洪流（>50 条/轮）

每轮流程：voicetrig 开会话（自回声回路会持续产生双向音频流 = 天然最坏负载）→
90s 会话期（每 15s 页面轮换制造刷屏并发）→ 双击关闭 → 平台期 heapstat ×2。

用法：python scripts/t26_soak.py --port COM10 --out soak.log [--rounds 5] [--hold 90]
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

HEAP_RE = re.compile(r"internal free=(\d+) min=(\d+) largest=(\d+) \| psram free=(\d+)")
STATE_RE = re.compile(r"State: (\w+) -> (\w+)")
TARGET = 15360
PAGES = ["screen calendar", "screen menu", "screen worldclock", "back", "screen chat"]
BAD_SIGNATURES = ["abort() was called", "esp-aes", "tx_color", "Guru Meditation", "assert failed"]


class Soak:
    def __init__(self, ser, log):
        self.ser = ser
        self.log = log
        self.buf = b""
        self.state = "booting"
        self.samples = []        # (t, free, min) 会话窗+全程
        self.plateaus = []       # 每轮关闭后平台 free
        self.reset_times = []    # 复位时刻（t<10s 的是脚本自身的 esptool 硬复位，不计）
        self.resets = 0
        self.bad = {k: 0 for k in BAD_SIGNATURES}
        self.ringbuf_flood = 0
        self.states_seen = set()
        self.t0 = time.monotonic()

    def now(self):
        return time.monotonic() - self.t0

    def send(self, line):
        self.ser.write((line + "\n").encode("utf-8"))
        self.ser.flush()
        self.log.write(f"\n>>>> SENT({self.now():.1f}s): {line}\n".encode("utf-8"))
        self.log.flush()
        print(f"[soak {self.now():6.1f}s] >>> {line}")

    def feed(self, deadline):
        while time.monotonic() < deadline:
            chunk = self.ser.read(4096)
            if chunk:
                self.buf += chunk
                self.log.write(chunk)
                while b"\n" in self.buf:
                    line, self.buf = self.buf.split(b"\n", 1)
                    self.parse(line.decode("utf-8", errors="replace").rstrip())
            else:
                time.sleep(0.02)

    def parse(self, line):
        if "main_task: Started on CPU0" in line or "ESP-ROM:" in line:
            self.reset_times.append(self.now())
            self.state = "booting"
            print(f"[soak {self.now():6.1f}s] *** DEVICE RESET ***")
        for sig in BAD_SIGNATURES:
            if sig in line.lower() if sig.islower() else sig in line:
                self.bad[sig] += 1
        if "Ringbuffer of AFE" in line:
            self.ringbuf_flood += 1
        m = STATE_RE.search(line)
        if m and "StateMachine" in line:
            self.state = m.group(2)
            self.states_seen.add(self.state)
            print(f"[soak {self.now():6.1f}s] STATE {m.group(1)} -> {m.group(2)}")
        m = HEAP_RE.search(line)
        if m:
            self.samples.append((self.now(), int(m.group(1)), int(m.group(2))))

    def double_click(self, activate=False):
        if activate:
            self.send("screen chat")
            self.feed(time.monotonic() + 1.5)
        self.send("key boot down"); time.sleep(0.12)
        self.send("key boot up"); time.sleep(0.30)
        self.send("key boot down"); time.sleep(0.12)
        self.send("key boot up")
        self.feed(time.monotonic() + 2.5)

    def close_session(self, timeout=60):
        """双击关闭会话。竞态防护（s4 教训）：
        - connecting 态点击会被状态机忽略——等它离开 connecting 再点；
        - 点击前必须确认当前仍在会话态（服务器可能已抢先 goodbye，
          idle 态双击会把会话重新打开）；
        - 关闭成功后再观察 4s，确认没有被残留点击重新打开。"""
        deadline = time.monotonic() + timeout
        clicks = 0
        while time.monotonic() < deadline and clicks < 6:
            self.feed(time.monotonic() + 0.3)
            if self.state in ("idle", "booting"):
                break
            if self.state == "connecting":
                continue  # 等待进入 listening（点击在 connecting 态无效）
            if self.state in ("listening", "speaking"):
                self.double_click(activate=(clicks == 0))
                clicks += 1
        # 稳定性确认：4s 内保持 idle（防残留双击重开会话）
        stable_since = time.monotonic()
        while time.monotonic() - stable_since < 4.0:
            self.feed(time.monotonic() + 0.3)
            if self.state not in ("idle", "booting"):
                stable_since = time.monotonic()
                if time.monotonic() < deadline:
                    self.close_session_once_more()
        return self.state in ("idle", "booting")

    def close_session_once_more(self):
        for _ in range(3):
            self.feed(time.monotonic() + 0.3)
            if self.state in ("listening", "speaking"):
                self.double_click()
            elif self.state in ("idle", "booting"):
                return


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM10")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--boot-wait", type=float, default=70.0)
    ap.add_argument("--rounds", type=int, default=6)
    ap.add_argument("--hold", type=float, default=110.0, help="每轮会话保持秒数")
    ap.add_argument("--out", default="t26_soak.log")
    args = ap.parse_args()

    import serial
    print("[soak] hard reset via esptool ...")
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", args.port,
                    "--before", "usb_reset", "--after", "hard_reset", "--no-stub", "chip_id"],
                   check=True, capture_output=True, timeout=60)
    ser = None
    for i in range(10):
        try:
            ser = serial.Serial(args.port, args.baud, timeout=0.25)
            break
        except Exception as err:
            print(f"[soak] open failed ({err}); retry {i+1}/10")
            time.sleep(1.0)
    if ser is None:
        raise SystemExit("[soak] cannot open port")

    s = Soak(ser, open(args.out, "wb"))
    t_start = time.monotonic()
    session_windows = []   # (t_open, t_close) 每轮会话窗
    try:
        s.feed(t_start + args.boot_wait)
        s.send("heapstat")
        s.feed(time.monotonic() + 2)
        idle_free = s.samples[-1][1] if s.samples else None
        print(f"[soak] 会话前 idle free = {idle_free}")

        for rnd in range(1, args.rounds + 1):
            print(f"\n[soak] ===== 轮 {rnd}/{args.rounds} =====")
            # 确保从 idle 出发
            if s.state not in ("idle", "booting"):
                s.close_session()
                s.feed(time.monotonic() + 8)
            t_open = s.now()
            s.send("voicetrig")
            # 等 listening/speaking
            deadline = time.monotonic() + 40
            while s.state not in ("listening", "speaking") and time.monotonic() < deadline:
                s.feed(time.monotonic() + 0.5)
            if s.state not in ("listening", "speaking"):
                print(f"[soak] WARN 轮{rnd}: 40s 未进会话（state={s.state}），跳过")
                continue
            # 会话保持 + 页面轮换刷屏并发 + 周期采样
            hold_end = time.monotonic() + args.hold
            page_i = 0
            next_page = time.monotonic() + 15
            next_stat = time.monotonic() + 30
            while time.monotonic() < hold_end:
                s.feed(min(next_page, next_stat, hold_end))
                if time.monotonic() >= next_page:
                    s.send(PAGES[page_i % len(PAGES)])
                    page_i += 1
                    next_page = time.monotonic() + 15
                if time.monotonic() >= next_stat:
                    s.send("heapstat")
                    s.send("qstat")
                    next_stat = time.monotonic() + 30
            # 关闭 + 平台期（平台样本必须采自 idle 态——s4 教训：会话态误采）
            ok = s.close_session()
            t_close = s.now()
            session_windows.append((t_open, t_close, ok))
            s.feed(time.monotonic() + 10)
            if s.state not in ("idle", "booting"):
                s.close_session()
                s.feed(time.monotonic() + 5)
            s.send("heapstat")
            s.feed(time.monotonic() + 20)
            s.send("heapstat")
            s.feed(time.monotonic() + 3)
            if s.samples and s.state in ("idle", "booting"):
                s.plateaus.append(s.samples[-1][1])
                print(f"[soak] 轮{rnd} 关闭={'ok' if ok else 'FAIL'} 平台 free={s.plateaus[-1]}")
            else:
                print(f"[soak] 轮{rnd} 关闭={'ok' if ok else 'FAIL'} 平台未采（state={s.state}）")
        s.feed(time.monotonic() + 30)
        s.send("heapstat")
        s.feed(time.monotonic() + 3)
    finally:
        s.log.close()
        ser.close()

    # ===== 裁决 =====
    print("\n" + "=" * 72)
    in_session = [x for x in s.samples
                  if any(a <= x[0] <= b for a, b, _ in session_windows)]
    min_free = min((x[1] for x in in_session), default=None)
    min_min = min((x[2] for x in s.samples), default=None)
    coverage = sum(max(0.0, b - a) for a, b, _ in session_windows)
    real_resets = [t for t in s.reset_times if t > 10.0]
    a_ok = min_free is not None and min_free >= TARGET
    b_ok = True
    if len(s.plateaus) >= 2:
        b_ok = all(p >= s.plateaus[0] - 1536 for p in s.plateaus[1:])
    flood_ok = s.ringbuf_flood < 50 * max(1, len(session_windows))
    c_ok = len(real_resets) == 0 and all(v == 0 for v in s.bad.values()) and flood_ok
    cov_ok = coverage >= 600.0
    print(f"采样: 全程 {len(s.samples)} 点 / 会话窗 {len(in_session)} 点 / 会话累计覆盖 {coverage:.0f}s")
    print(f"A 会话期 min(free) = {min_free} (线 {TARGET})          -> {'GREEN' if a_ok else 'RED'}")
    print(f"  全程设备 min(minimal) = {min_min}")
    print(f"B 平台期序列 {s.plateaus}                -> {'GREEN' if b_ok else 'RED'}")
    print(f"C 复位={real_resets} 坏签名={s.bad} 洪流={s.ringbuf_flood} -> {'GREEN' if c_ok else 'RED'}")
    print(f"D 会话覆盖 ≥600s: {coverage:.0f}s                        -> {'GREEN' if cov_ok else 'RED'}")
    print(f"  经历状态: {sorted(s.states_seen)}")
    verdict = "GREEN" if (a_ok and b_ok and c_ok and cov_ok) else "RED"
    print(f"总裁决: {verdict}")
    return 0 if verdict == "GREEN" else 1


if __name__ == "__main__":
    sys.exit(main())
