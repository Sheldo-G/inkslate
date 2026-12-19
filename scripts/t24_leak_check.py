#!/usr/bin/env python3
"""t24: MQTT failure-path leak spiral — log analyzer / verdict tool.

Feedback loop for issue 24. Feed it a serial capture (rlcd_serial_capture.py)
and it decides:

  RED      - MQTT failure cycles happened AND internal free heap shows a
             downward spiral (retention across cycles)
  GREEN    - MQTT failure cycles happened but free heap stayed flat
             (no retention) -> leak fixed / not present
  NO-REPRO - not enough MQTT failure cycles in the capture to judge;
             re-run with a longer capture or worse network

Usage:
    python scripts/t24_leak_check.py capture.log [--drop-kb 10] [--quiet]

Exit codes: 0=GREEN, 1=RED, 2=NO-REPRO.

Signal lines it consumes:
    SystemInfo: free sram: N minimal sram: M
    DEBUG-t24: <tag> free=N ...            (instrumented probes, optional)
    MQTT: MQTT disconnected, ...
    mqtt_client: Writing didn't complete / Writing failed / Error transport connect
    MQTT: Failed to publish message
"""

import argparse
import re
import sys

RE_SRAM = re.compile(r"\((\d+)\)\s+SystemInfo: free sram: (\d+) minimal sram: (\d+)")
RE_DEBUG = re.compile(r"\((\d+)\)\s+DEBUG-t24: (.+?) free=(\d+)(?:\s+largest=(\d+))?(.*)")
RE_DISCONNECT = re.compile(r"MQTT disconnected, schedule reconnect")
RE_WRITE_FAIL = re.compile(r"Writing didn't complete|Writing failed|Error transport connect|Failed to connect to endpoint")
RE_PUB_FAIL = re.compile(r"Failed to publish message")
RE_CONNECTED = re.compile(r"MQTT: Connected to endpoint|DEBUG-t24: OnConnected")


def parse(path):
    sram, debug = [], []
    disconnects, writefails, pubfails, connects = [], [], [], []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            m = RE_SRAM.search(line)
            if m:
                sram.append((int(m.group(1)), int(m.group(2)), int(m.group(3))))
            m = RE_DEBUG.search(line)
            if m:
                debug.append({
                    "t": int(m.group(1)),
                    "tag": m.group(2).strip(),
                    "free": int(m.group(3)),
                    "largest": int(m.group(4)) if m.group(4) else None,
                    "rest": m.group(5).strip(),
                })
            t = None
            mt = re.search(r"\((\d+)\)", line)
            if mt:
                t = int(mt.group(1))
            if RE_DISCONNECT.search(line):
                disconnects.append(t)
            if RE_WRITE_FAIL.search(line):
                writefails.append(t)
            if RE_PUB_FAIL.search(line):
                pubfails.append(t)
            if RE_CONNECTED.search(line):
                connects.append(t)
    return sram, debug, disconnects, writefails, pubfails, connects


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logfile")
    ap.add_argument("--drop-kb", type=float, default=10.0,
                    help="baseline-to-end free drop (KB) that counts as a spiral")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    sram, debug, disconnects, writefails, pubfails, connects = parse(args.logfile)

    cycles = len(disconnects)
    print(f"[t24] capture={args.logfile}")
    print(f"[t24] events: disconnects={cycles} write/connect-fails={len(writefails)} "
          f"publish-fails={len(pubfails)} connects={len(connects)} sram-samples={len(sram)}")

    if cycles < 2 or len(sram) < 4:
        print("[t24] verdict: NO-REPRO (need >=2 MQTT disconnect cycles and >=4 sram samples)")
        return 2

    # --- cross-cycle drift: the real leak signal -------------------------
    # Quiet-peak trend: 30s buckets from the first disconnect; bucket value =
    # MAX free sample in the bucket (the per-cycle quiescent ceiling, immune
    # to mid-cycle transient dips from handshakes/publishes). A spiral shows
    # the ceiling itself declining bucket over bucket down to the floor.
    # window starts at the EARLIEST failure event of any kind (disconnect,
    # write/connect failure, publish failure) — s7-style spirals collapse
    # during connect-failure cycles before the first "disconnected" log.
    fail_times = [t for t in (disconnects + writefails + pubfails) if t is not None]
    first_fail = min(fail_times) if fail_times else None
    win = [s for s in sram if first_fail is None or s[0] >= first_fail]
    bucket_peaks = []
    if len(win) >= 6 and first_fail is not None:
        b0 = win[0][0]
        buckets = {}
        for t, free, _min in win:
            buckets.setdefault((t - b0) // 30000, []).append(free)
        bucket_peaks = [max(v) for _k, v in sorted(buckets.items())]
        print(f"[t24] quiet-peak buckets (30s): {bucket_peaks}")
    ceiling_drop_kb = None
    if len(bucket_peaks) >= 3:
        ceiling_drop_kb = (bucket_peaks[0] - bucket_peaks[-1]) / 1024.0
        # also catch monotone-ish sustained decline
        declines = sum(1 for a, b in zip(bucket_peaks, bucket_peaks[1:]) if b < a - 1024)
        print(f"[t24] ceiling drop={ceiling_drop_kb:+.1f}KB across {len(bucket_peaks)} buckets, declining steps={declines}")

    # probe-based drift (instrumented builds): OnDisconnected anchors.
    # Trim cycle-0 (often pre-AFE-boot confounded) and use medians of 3.
    disc_probes = [d["free"] for d in debug if d["tag"] == "OnDisconnected"]
    probe_drift = None
    if len(disc_probes) >= 5:
        head = sorted(disc_probes[1:4])[1]
        tailv = sorted(disc_probes[-3:])[1]
        probe_drift = tailv - head
        print(f"[t24] OnDisconnected probe drift (trimmed medians): head={head} tail={tailv} ({probe_drift:+d}B over {len(disc_probes)} cycles)")

    # baseline info (informational only — boot peak vs end)
    baseline_t, baseline, _ = max(sram[:6], key=lambda s: s[1])
    tail = sorted(s[1] for s in sram[-3:])
    end = tail[len(tail) // 2]
    end_min = min(s[2] for s in sram)
    drop_kb = (baseline - end) / 1024.0
    print(f"[t24] free sram: baseline={baseline} (@{baseline_t}ms) end_median={end} "
          f"drop={drop_kb:.1f}KB minimal_ever={end_min}")

    if not args.quiet and debug:
        print("[t24] DEBUG-t24 probe trace (tag, t_ms, free, largest, rest):")
        for d in debug:
            lg = f" largest={d['largest']}" if d["largest"] is not None else ""
            print(f"    {d['t']:>8}  {d['tag']:<28} free={d['free']}{lg} {d['rest']}")

    # per-cycle deltas from DEBUG probes: OnConnected -> next OnConnected
    if debug:
        cyc = [d for d in debug if d["tag"] in ("OnConnected", "OnDisconnected")]
        print("[t24] probe deltas across disconnect/connect events:")
        for a, b in zip(cyc, cyc[1:]):
            print(f"    {a['tag']}@{a['t']} free={a['free']}  ->  {b['tag']}@{b['t']} free={b['free']}  delta={b['free']-a['free']:+d}")

    # verdict: based on cross-cycle drift, not boot-vs-end drop
    if ceiling_drop_kb is not None and ceiling_drop_kb >= 10.0:
        print(f"[t24] verdict: RED — spiral reproduced ({cycles} cycles, quiet-peak ceiling dropped {ceiling_drop_kb:.1f}KB)")
        return 1
    if probe_drift is not None and probe_drift <= -8 * 1024:
        print(f"[t24] verdict: RED — spiral reproduced ({cycles} cycles, OnDisconnected probe drift {probe_drift:+d}B)")
        return 1
    if probe_drift is None and ceiling_drop_kb is None:
        # too little data for a drift verdict; fall back to baseline drop
        if drop_kb >= args.drop_kb:
            print(f"[t24] verdict: RED (weak basis) — baseline-to-end drop {drop_kb:.1f}KB")
            return 1
        print(f"[t24] verdict: NO-REPRO (insufficient cycling window for drift analysis)")
        return 2
    basis = (f"probe drift {probe_drift:+d}B" if probe_drift is not None else "") + \
            (f" ceiling drop {ceiling_drop_kb:+.1f}KB" if ceiling_drop_kb is not None else "")
    print(f"[t24] verdict: GREEN — {cycles} failure cycles, no cross-cycle retention ({basis.strip()})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
