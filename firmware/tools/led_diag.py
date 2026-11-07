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

# The vendor commands are sub-commands of ID_DAP_Vendor0 (0x80): the packet is
# [0x80, <sub>], NOT [<sub>]. Sending the sub-command alone gets it interpreted
# as a standard CMSIS-DAP command -- 0x1B is ID_DAP_SWO_Status, which is why the
# first version of this tool was answered with 0xFF (ID_DAP_Invalid).
from ble_diag_read import find_hidraw, read_report  # noqa: E402

CMD_LED_DIAG = 0x1B

FIELDS = [
    "menu_active", "menu_cursor", "menu_breath",
    "press_target", "press_gauge", "press_pulsation",
    "press_lift", "pulse_level", "fury_gauge",
    "activity_gauge", "hue_ease_frames", "boot_frames",
    "pattern_mode", "uptime_x1024ms",
    "key_active", "key_raw_pin", "key_hold_ticks", "key_debounce",
    "key_pressed_edge", "key_released_edge",
]


def sample(path):
    reply = read_report(path, 1.0, CMD_LED_DIAG)
    if reply is None:
        sys.exit("没有应答：设备在忙，或还有别的 hidraw 客户端占着")

    # 应答是 [0x80, <14 字节负载>] —— 只有命令 ID 回显，没有子命令回显。
    # 这一点与直觉相反，实测确认：0x17 回 [0x80, 'EOMC'...]，负载从字节 1 开始。
    if len(reply) < 1 + len(FIELDS):
        sys.exit("应答只有 %d 字节（需要 %d）：要么板上这份固件没有 0x1B，"
                 "要么命令还没被服务。重新烧录后再试。"
                 % (len(reply), 1 + len(FIELDS)))
    if reply[0] != 0x80:
        sys.exit("应答首字节是 %02X，不是 80——协议不匹配" % reply[0])
    reply = reply[1:]  # drop the 0x80 echo; reply[0] is now the first field

    payload = reply[0:len(FIELDS)]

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

    path = find_hidraw()
    if path is None:
        sys.exit("没找到探针：没有 1a86:8019 的 hidraw 节点。板子插好了吗？")

    if True:
        if args.watch <= 0.0:
            state = sample(path)
            width = max(len(k) for k in FIELDS)
            for key in FIELDS:
                print("%-*s %3d  0x%02X" % (width, key, state[key], state[key]))
            return

        deadline = time.time() + args.watch
        t0 = None
        while time.time() < deadline:
            state = sample(path)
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


if __name__ == "__main__":
    main()
