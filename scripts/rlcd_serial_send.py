#!/usr/bin/env python3
"""Send text commands to the RLCD board's USB-Serial-JTAG port and capture output.

The board runs a silent line-listener (ui/host/control_plane.cc) on the same
USB-Serial-JTAG port that carries logs. Commands and replies both surface as
log lines (tag "ControlPlane"), so this script simply:

  1. opens the port (optionally after a hard reset via esptool),
  2. waits for boot (optional),
  3. sends each command line (with delay in between),
  4. captures everything received into a log file.

Usage (IDF python env; pyserial is an esptool dependency):

    python scripts/rlcd_serial_send.py --port COM10 --send "screen hello" --send "back" \
        --seconds 20 --out serial_cmd.log
    python scripts/rlcd_serial_send.py --port COM10 --reset-first --boot-wait 25 \
        --send "status" --send "screen listdemo" --send "screen hello" --send "back" \
        --seconds 40 --out serial_cmd.log --send-delay 4

Exit code 0 when at least one byte was captured.
"""

import argparse
import subprocess
import sys
import time


def hard_reset_via_esptool(port: str, chip: str = "esp32s3") -> None:
    cmd = [
        sys.executable, "-m", "esptool",
        "--chip", chip,
        "-p", port,
        "--before", "usb_reset",
        "--after", "hard_reset",
        "--no-stub",
        "chip_id",
    ]
    print("[send] hard reset:", " ".join(cmd))
    subprocess.run(cmd, check=True, timeout=60)


def open_serial(port: str, baud: int, retries: int = 10):
    import serial  # pyserial
    last_err = None
    for i in range(retries):
        try:
            return serial.Serial(port, baud, timeout=0.25)
        except Exception as err:
            last_err = err
            print(f"[send] open {port} failed ({err}); retry {i + 1}/{retries}")
            time.sleep(1.0)
    raise SystemExit(f"[send] cannot open {port}: {last_err}")


def echo_form(line: str, plaintext: bool) -> str:
    """命令回显形态（工单 51 / 审计 Q-04）。

    默认掩码：只保留首个 token（命令名），参数一律 "***"——命令原文可能含
    WiFi 凭据 / API Key / 令牌 / 备忘正文等敏感形，stdout 与 capture 落盘
    都不再原样保留。--plaintext 显式 opt-in 才回显原文。
    """
    if plaintext:
        return line
    head = line.split(" ", 1)[0] if line.strip() else line
    return f"{head} ***" if len(line.strip()) > len(head) else head


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default="COM10")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--send", action="append", default=[],
                    help="command line to send (repeatable, sent in order)")
    ap.add_argument("--send-delay", type=float, default=3.0,
                    help="seconds between commands (default 3)")
    ap.add_argument("--boot-wait", type=float, default=0.0,
                    help="seconds to wait (capturing boot log) before first command")
    ap.add_argument("--seconds", type=float, default=20.0,
                    help="total capture duration")
    ap.add_argument("--out", default="serial_send.log")
    ap.add_argument("--reset-first", action="store_true",
                    help="hard-reset the board via esptool before capturing")
    ap.add_argument("--plaintext", action="store_true",
                    help="回显命令原文（默认掩码：仅命令名+***，防凭据落盘；工单 51）")
    args = ap.parse_args()

    if not args.plaintext and args.send:
        print("[send] 命令参数回显已掩码（stdout 与 capture 同形态）；"
              "需要原文加 --plaintext（注意日志落盘含敏感形）")

    if args.reset_first:
        hard_reset_via_esptool(args.port)

    ser = open_serial(args.port, args.baud)
    print(f"[send] capturing {args.port} for {args.seconds:.0f}s -> {args.out}")

    start = time.monotonic()
    pending = list(args.send)
    next_send_at = start + args.boot_wait if pending else None
    total = 0
    with open(args.out, "wb") as fh:
        while time.monotonic() - start < args.seconds:
            now = time.monotonic()
            if pending and next_send_at is not None and now >= next_send_at:
                line = pending.pop(0)
                delay = args.send_delay
                # 可选逐命令延时后缀："key boot down@0.12" = 发送后等 0.12s 再发下一条
                if "@" in line:
                    head, _, tail = line.rpartition("@")
                    try:
                        delay = float(tail)
                        line = head
                    except ValueError:
                        pass
                print(f"[send] >>> {echo_form(line, args.plaintext)}")
                ser.write((line + "\n").encode("utf-8"))
                ser.flush()
                fh.write(f"\n>>>> SENT: {echo_form(line, args.plaintext)}\n".encode("utf-8"))
                next_send_at = time.monotonic() + delay if pending else None
            chunk = ser.read(4096)
            if chunk:
                total += len(chunk)
                fh.write(chunk)
                try:
                    sys.stdout.write(chunk.decode("utf-8", errors="replace"))
                    sys.stdout.flush()
                except Exception:
                    pass
    ser.close()
    print(f"\n[send] done: {total} bytes -> {args.out}")
    return 0 if total > 0 else 2


if __name__ == "__main__":
    sys.exit(main())
