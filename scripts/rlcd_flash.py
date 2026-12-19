#!/usr/bin/env python3
"""Robust flasher for the Waveshare ESP32-S3-RLCD-4.2 board (COM port may vary).

Why not plain ``idf.py flash``:
  This board's USB-Serial-JTAG sometimes fails to enter download mode with the
  default DTR/RTS reset (``Could not open COMx`` / ``Failed to connect``).
  esptool's ``--before usb_reset`` drives the reset through the native
  USB-JTAG-serial logic instead and works reliably.

Usage (from the repo root, after ``idf.py build``):
  python scripts/rlcd_flash.py --port COM10                 # flash everything
  python scripts/rlcd_flash.py --port COM10 --erase-first   # erase-flash first
                                                            # (after partition changes)
  python scripts/rlcd_flash.py --port COM10 --baud 921600

Addresses/settings are read from build/flasher_args.json, so they always match
the current partition table (nothing hard-coded here).

If the board stays in download mode after flashing (app does not run, screen
stays blank), power-cycle it (unplug/replug PWR) - the USB-Serial-JTAG
occasionally does not come back from hard_reset on its own.
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path


def esptool_base(port: str, baud: int, chip: str) -> list:
    return [
        sys.executable, "-m", "esptool",
        "--chip", chip,
        "-p", port,
        "-b", str(baud),
        "--before", "usb_reset",
        "--after", "hard_reset",
    ]


def run(cmd: list) -> None:
    print("[flash]", " ".join(str(c) for c in cmd))
    result = subprocess.run(cmd)
    if result.returncode != 0:
        raise SystemExit(result.returncode)


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port, e.g. COM10")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--build-dir", default=str(repo_root / "build"))
    ap.add_argument("--erase-first", action="store_true",
                    help="erase the whole flash before writing (partition table changed)")
    args = ap.parse_args()

    build_dir = Path(args.build_dir).resolve()
    flasher_args_path = build_dir / "flasher_args.json"
    if not flasher_args_path.exists():
        raise SystemExit(f"[flash] {flasher_args_path} not found - run `idf.py build` first")

    fa = json.loads(flasher_args_path.read_text(encoding="utf-8"))
    chip = fa.get("extra_esptool_args", {}).get("chip", "esp32s3")
    write_flash_args = fa.get("write_flash_args", [])
    flash_files = fa["flash_files"]  # {"0x0": "bootloader/bootloader.bin", ...}

    if args.erase_first:
        run(esptool_base(args.port, args.baud, chip) + ["erase-flash"])

    cmd = esptool_base(args.port, args.baud, chip) + ["write_flash"] + list(write_flash_args)
    for addr in sorted(flash_files, key=lambda a: int(a, 16)):
        cmd += [addr, str(build_dir / flash_files[addr])]
    run(cmd)

    print("[flash] done. If the app does not start (blank screen), power-cycle the board.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
