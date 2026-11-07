#!/usr/bin/env python3
"""Capture the board's LED state for N seconds and summarise what moved.

`led_diag.py --watch` streams, which is fine when the operator and the sampler
are watching each other. This variant records first and reports afterwards, so a
press that lands at an unexpected moment is still visible: every field is reduced
to min/max and the run is split into the stretches where the hold was active.

Usage:
    python3 firmware/tools/led_capture.py --seconds 30
    python3 firmware/tools/led_capture.py --seconds 30 --raw   # print every sample
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from ble_diag_read import find_hidraw, read_report  # noqa: E402

CMD_LED_DIAG = 0x1B

FIELDS = [
    "menu_active", "menu_cursor", "menu_breath",
    "press_target", "press_gauge", "press_pulsation",
    "press_lift", "pulse_level", "fury_gauge",
    "activity_gauge", "hue_ease_frames", "boot_frames",
    "pattern_mode", "uptime_x1024ms",
]


def sample(path):
    reply = read_report(path, 1.0, CMD_LED_DIAG)
    if reply is None or len(reply) < 1 + len(FIELDS):
        return None
    if reply[0] != 0x80:
        return None
    return dict(zip(FIELDS, reply[1:1 + len(FIELDS)]))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--seconds", type=float, default=30.0)
    parser.add_argument("--interval", type=float, default=0.05)
    parser.add_argument("--raw", action="store_true")
    args = parser.parse_args()

    path = find_hidraw()
    if path is None:
        sys.exit("没有 1a86:8019 的 hidraw 节点，板子插好了吗？")

    rows = []
    deadline = time.time() + args.seconds
    while time.time() < deadline:
        state = sample(path)
        if state is not None:
            state["_t"] = time.time()
            rows.append(state)
        time.sleep(args.interval)

    if not rows:
        sys.exit("一条样本都没读到")

    t0 = rows[0]["_t"]
    if args.raw:
        for r in rows:
            print("%6.2f menu=%d cur=%d breath=%3d tgt=%3d gauge=%3d puls=%3d "
                  "lift=%3d pulse=%3d act=%2d ease=%2d"
                  % (r["_t"] - t0, r["menu_active"], r["menu_cursor"],
                     r["menu_breath"], r["press_target"], r["press_gauge"],
                     r["press_pulsation"], r["press_lift"], r["pulse_level"],
                     r["activity_gauge"], r["hue_ease_frames"]))
        print()

    print("== %d 样本 / %.1f s ==" % (len(rows), rows[-1]["_t"] - t0))
    print("%-16s %4s %4s %4s" % ("field", "min", "max", "span"))
    for key in FIELDS:
        values = [r[key] for r in rows]
        lo, hi = min(values), max(values)
        print("%-16s %4d %4d %4d%s" % (key, lo, hi, hi - lo,
                                       "   <-- moved" if hi != lo else ""))

    held = [r for r in rows if r["press_target"] > 0 or r["press_gauge"] > 0]
    print()
    if not held:
        print("按住期间 press_target 一直是 0：按键层没有把蓄力推上来。")
    else:
        print("检测到 %d 个按键样本（%.2f s）" % (len(held),
                                                 len(held) * args.interval))
        for key in ("press_target", "press_gauge", "press_lift",
                    "press_pulsation"):
            values = [r[key] for r in held]
            print("  %-16s %3d .. %3d" % (key, min(values), max(values)))

    menu = [r for r in rows if r["menu_active"] != 0]
    print()
    if not menu:
        print("整段没有 menu_active：菜单没打开过。")
    else:
        values = [r["menu_breath"] for r in menu]
        print("菜单打开 %d 个样本；menu_breath %d .. %d（跨度 %d，设计值 0..40）"
              % (len(menu), min(values), max(values), max(values) - min(values)))


if __name__ == "__main__":
    main()
