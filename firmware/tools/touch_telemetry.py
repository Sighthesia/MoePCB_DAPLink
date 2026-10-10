#!/usr/bin/env python3
"""Capture runtime touch telemetry over the CMSIS-DAP HID interface.

The runtime image answers vendor command [0x80, 0x11] with one snapshot:
  [0]    0x80
  [1]    0x01 (available)
  [2]    0x03 (pad count)
  [3..]  per pad: baseline u16, raw u16, delta s16, active u8, pressed u8

Linux hidraw requires a leading zero Report ID on writes. The script writes a
CSV so a long idle run can be compared with later touch events.
"""

import argparse
import csv
import os
import select
import struct
import time


VID = 0x1A86
PID = 0x8019
REPORT_SIZE = 64
TOUCH_SNAPSHOT = [0x80, 0x11]


def find_hidraw():
    base = "/sys/class/hidraw"
    if not os.path.isdir(base):
        return None
    for name in sorted(os.listdir(base)):
        uevent_path = os.path.join(base, name, "device", "uevent")
        try:
            text = open(uevent_path, encoding="ascii").read()
        except OSError:
            continue
        for line in text.splitlines():
            if not line.startswith("HID_ID="):
                continue
            _, vendor, product = line.split("=", 1)[1].split(":")
            if int(vendor, 16) == VID and int(product, 16) == PID:
                return f"/dev/{name}"
    return None


def read_snapshot(fd, timeout):
    packet = bytes(TOUCH_SNAPSHOT).ljust(REPORT_SIZE, b"\x00")
    os.write(fd, b"\x00" + packet)
    ready, _, _ = select.select([fd], [], [], timeout)
    if not ready:
        raise TimeoutError("no CMSIS-DAP response")
    response = os.read(fd, REPORT_SIZE)
    if len(response) < 27 or response[0] != 0x80 or response[1] != 1:
        raise RuntimeError(f"unexpected response: {response.hex()}")
    if response[2] != 3:
        raise RuntimeError(f"unexpected pad count: {response[2]}")

    pads = []
    offset = 3
    for _ in range(3):
        baseline, raw, delta = struct.unpack_from("<HHh", response, offset)
        active = response[offset + 6]
        pressed = response[offset + 7]
        pads.append((baseline, raw, delta, active, pressed))
        offset += 8
    return pads


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device", help="hidraw path; auto-detect by VID/PID otherwise")
    parser.add_argument("--output", default="touch_telemetry.csv")
    parser.add_argument("--seconds", type=float, default=600.0)
    parser.add_argument("--interval", type=float, default=0.1)
    parser.add_argument("--timeout", type=float, default=2.0)
    args = parser.parse_args()

    path = args.device or find_hidraw()
    if not path:
        raise SystemExit("runtime HID probe not found; flash usb-dap-native-runtime first")

    started = time.time()
    end = started + args.seconds
    with os.fdopen(os.open(path, os.O_RDWR), "rb+", closefd=True) as hid, \
            open(args.output, "w", newline="", encoding="ascii") as out:
        writer = csv.writer(out)
        writer.writerow([
            "elapsed_s",
            "skirt_baseline", "skirt_raw", "skirt_delta", "skirt_active", "skirt_pressed",
            "chest_baseline", "chest_raw", "chest_delta", "chest_active", "chest_pressed",
            "head_baseline", "head_raw", "head_delta", "head_active", "head_pressed",
        ])
        while time.time() < end:
            now = time.time()
            pads = read_snapshot(hid.fileno(), args.timeout)
            row = [f"{now - started:.3f}"]
            for pad in pads:
                row.extend(pad)
            writer.writerow(row)
            out.flush()
            remaining = args.interval - (time.time() - now)
            if remaining > 0:
                time.sleep(remaining)


if __name__ == "__main__":
    main()
