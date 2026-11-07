#!/usr/bin/env python3
"""Read the live LED render state from the board over CMSIS-DAP HID.

This exists because five rounds of "the breath does not run / the hold does
nothing" were argued from a host harness that reproduces the render path. Such a
harness can prove the code is correct; it cannot prove the board is running that
code, and from the outside the two failures look identical. Vendor command 0x1B
asks the board directly.

Payload (see LED_Animation_DebugState in firmware/dap/led_animation.h):
    0  menu_active         1  menu_cursor          2  menu_breath
    3  press_target        4  press_gauge          5  press_pulsation
    6  press_lift          7  pulse_level          8  fury_gauge
    9  activity_gauge     10  hue_ease_frames     11  boot_frames (0xFF = done)
   12  pattern_mode       13  millis >> 10

Usage:
    python3 firmware/tools/led_diag.py                  # one sample
    python3 firmware/tools/led_diag.py --watch 12       # sample for 12 s
"""
import argparse
import os
import sys
import time

VID = 0x1A86
PID = 0x8019

CMD_LED_DIAG = 0x1B

FIELDS = [
    "menu_active", "menu_cursor", "menu_breath",
    "press_target", "press_gauge", "press_pulsation",
    "press_lift", "pulse_level", "fury_gauge",
    "activity_gauge", "hue_ease_frames", "boot_frames",
    "pattern_mode", "uptime_x1024ms",
]


def _open_device():
    try:
        import hid
    except ImportError:
        sys.exit("需要 hidapi：pip install hidapi")

    matches = []
    for info in hid.enumerate(VID, PID):
        usage_page = info.get("usage_page", 0)
        usage = info.get("usage", 0)
        if (usage_page, usage) == (0, 0):
            matches.append(info)

    if not matches:
        sys.exit("没找到 %04x:%04x，先确认探针已枚举（lsusb）" % (VID, PID))

    device = hid.device()
    device.open_path(matches[0]["path"])
    device.set_nonblocking(0)
    return device


def sample(device):
    # 65 bytes: report id 0 + a 64-byte CMSIS-DAP packet. The v1 transport is a
    # bare command with no 4-byte header; adding one makes pyocd and this tool
    # disagree.
    device.write([0x00, CMD_LED_DIAG] + [0x00] * 63)
    reply = device.read(65, 2000)
    if not reply:
        sys.exit("没有应答：设备在忙，或还有别的 hidraw 客户端占着")

    if reply[0] != CMD_LED_DIAG:
        sys.exit("应答命令字节是 0x%02X，不是 0x%02X——协议不匹配"
                 % (reply[0], CMD_LED_DIAG))

    payload = reply[1:1 + len(FIELDS)]
    if len(payload) < len(FIELDS):
        sys.exit("应答太短：%d 字节" % len(reply))

    return dict(zip(FIELDS, payload))


def describe(state):
    parts = []
    for key in FIELDS:
        parts.append("%s=%s" % (key, state[key]))
    return "  ".join(parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--watch", type=float, default=0.0,
                        help="持续采样这么多秒（默认只采一次）")
    parser.add_argument("--interval", type=float, default=0.1,
                        help="采样间隔秒（默认 0.1）")
    args = parser.parse_args()

    device = _open_device()
    try:
        if args.watch <= 0.0:
            state = sample(device)
            width = max(len(k) for k in FIELDS)
            for key in FIELDS:
                print("%-*s %3d  0x%02X" % (width, key, state[key], state[key]))
            return

        deadline = time.time() + args.watch
        t0 = None
        while time.time() < deadline:
            state = sample(device)
            if t0 is None:
                t0 = state["uptime_x1024ms"]
            elapsed = ((state["uptime_x1024ms"] - t0) & 0xFF) * 1.024
            print("%6.1fs  menu=%d cursor=%d breath=%3d | "
                  "tgt=%3d gauge=%3d puls=%3d lift=%3d pulse=%3d | "
                  "act=%2d ease=%2d pat=%2d"
                  % (elapsed, state["menu_active"], state["menu_cursor"],
                     state["menu_breath"],
                     state["press_target"], state["press_gauge"],
                     state["press_pulsation"], state["press_lift"],
                     state["pulse_level"], state["activity_gauge"],
                     state["hue_ease_frames"], state["pattern_mode"]))
            sys.stdout.flush()
            time.sleep(args.interval)
    finally:
        device.close()


if __name__ == "__main__":
    main()
