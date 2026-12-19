#!/usr/bin/env python3
"""Capture serial boot logs from the Waveshare ESP32-S3-RLCD-4.2 board.

This board uses the ESP32-S3 native USB-Serial-JTAG (Type-C) as its console,
so a plain 115200 read works without DTR/RTS juggling. Unlike
``idf.py monitor`` this script exits on its own after N seconds, which makes
it usable from agents/CI.

Usage (IDF python env, pyserial is an esptool dependency so it is present):

    python scripts/rlcd_serial_capture.py --port COM10 --seconds 45 --out boot.log
    python scripts/rlcd_serial_capture.py --port COM10 --seconds 45 --out boot.log --reset-first

Options:
  --reset-first  Before capturing, pulse the board through esptool
                 (--before usb_reset --after hard_reset) so the capture
                 starts at boot. If the COM port briefly disappears during
                 the reset the script retries opening it for a few seconds.
  (no reset)     The capture starts mid-run; press the RST button on the
                 board ~2 s after the script prints "capturing" to record a
                 clean boot.

Exit code 0 when at least one byte was captured.
"""

import argparse
import subprocess
import sys
import time


def hard_reset_via_esptool(port: str, chip: str = "esp32s3") -> None:
    """Enter download mode with usb_reset, then hard-reset into the app."""
    cmd = [
        sys.executable, "-m", "esptool",
        "--chip", chip,
        "-p", port,
        "--before", "usb_reset",
        "--after", "hard_reset",
        "--no-stub",
        "chip_id",
    ]
    print("[capture] hard reset:", " ".join(cmd))
    subprocess.run(cmd, check=True, timeout=60)


def open_serial(port: str, baud: int, retries: int = 10):
    import serial  # pyserial
    last_err = None
    for i in range(retries):
        try:
            return serial.Serial(port, baud, timeout=0.25)
        except Exception as err:  # port busy / re-enumerating after reset
            last_err = err
            print(f"[capture] open {port} failed ({err}); retry {i + 1}/{retries}")
            time.sleep(1.0)
    raise SystemExit(f"[capture] cannot open {port}: {last_err}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default="COM10")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=45.0)
    ap.add_argument("--out", default="serial_capture.log")
    ap.add_argument("--reset-first", action="store_true",
                    help="hard-reset the board via esptool right before capturing")
    args = ap.parse_args()

    if args.reset_first:
        hard_reset_via_esptool(args.port)

    ser = open_serial(args.port, args.baud)
    print(f"[capture] capturing {args.port} @ {args.baud} for {args.seconds:.0f}s "
          f"-> {args.out} (press RST now for a clean boot if not using --reset-first)")
    deadline = time.monotonic() + args.seconds
    total = 0
    with open(args.out, "wb") as fh:
        while time.monotonic() < deadline:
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
    print(f"\n[capture] done: {total} bytes -> {args.out}")
    return 0 if total > 0 else 2


if __name__ == "__main__":
    sys.exit(main())
