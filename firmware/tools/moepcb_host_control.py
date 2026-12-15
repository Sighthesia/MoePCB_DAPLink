#!/usr/bin/env python3
"""Read stable MoePCB identity and apply temporary host lighting controls.

Examples:
  python3 firmware/tools/moepcb_host_control.py --device /dev/hidraw7 --identity
  python3 firmware/tools/moepcb_host_control.py --device /dev/hidraw7 --pattern 4 --brightness 2
  python3 firmware/tools/moepcb_host_control.py --device /dev/hidraw7 --locate

HID reports are 65 bytes on Linux: report ID 0 followed by a 64-byte DAP packet.
"""
from __future__ import annotations
import argparse
import os
import select

REPORT_SIZE = 64
VENDOR = 0x80
IDENTITY = 0x22
LED_CONTROL = 0x23


def exchange(path: str, subcommand: int, payload: bytes = b"", timeout: float = 1.0) -> bytes:
    if len(payload) > REPORT_SIZE - 2:
        raise ValueError("vendor payload exceeds HID report")
    packet = bytes((VENDOR, subcommand)) + payload
    fd = os.open(path, os.O_RDWR)
    try:
        written = os.write(fd, b"\x00" + packet.ljust(REPORT_SIZE, b"\x00"))
        if written != REPORT_SIZE + 1:
            raise OSError(f"short HID report write: {written}")
        ready, _, _ = select.select([fd], [], [], timeout)
        if not ready:
            raise TimeoutError(f"no response to vendor command 0x{subcommand:02x}")
        report = os.read(fd, REPORT_SIZE)
    finally:
        os.close(fd)
    if len(report) < 2 or report[0] != VENDOR:
        raise RuntimeError("invalid DAP vendor response")
    return report


def read_identity(path: str) -> bytes:
    body = exchange(path, IDENTITY)
    if (len(body) < 9 or body[1] != 0x64 or body[2] != 1
            or body[3:9] in (bytes(6), b"\xff" * 6)):
        raise RuntimeError("device identity unavailable")
    return body[3:9]


def set_lighting(path: str, pattern: int | None, brightness: int | None, locate: bool) -> tuple[int, int, int]:
    if not isinstance(locate, bool) or (pattern is None and brightness is None and not locate):
        raise ValueError("invalid or empty lighting request")
    for value, maximum in ((pattern, 6), (brightness, 3)):
        if value is not None and (type(value) is not int or not 0 <= value <= maximum):
            raise ValueError("lighting field outside firmware range")
    p = 0xFF if pattern is None else pattern
    b = 0xFF if brightness is None else brightness
    flags = int(locate)
    body = exchange(path, LED_CONTROL, bytes((0xA5, 1, p, b, flags)))
    if len(body) < 5 or body[1] != 0x65:
        raise RuntimeError("device did not return lighting-control status")
    if body[2] != 1:
        raise RuntimeError("device rejected lighting request")
    if body[3] > 6 or body[4] > 3 or p not in (255, body[3]) or b not in (255, body[4]):
        raise RuntimeError("unexpected applied lighting state")
    return body[2], body[3], body[4]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", required=True)
    parser.add_argument("--identity", action="store_true")
    parser.add_argument("--pattern", type=int, choices=range(7))
    parser.add_argument("--brightness", type=int, choices=range(4))
    parser.add_argument("--locate", action="store_true")
    args = parser.parse_args()
    if args.identity:
        print(read_identity(args.device).hex())
    else:
        if args.pattern is None and args.brightness is None and not args.locate:
            parser.error("choose --identity or at least one lighting option")
        _, pattern, brightness = set_lighting(
            args.device, args.pattern, args.brightness, args.locate
        )
        print(f"applied temporarily: pattern={pattern} brightness={brightness}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
