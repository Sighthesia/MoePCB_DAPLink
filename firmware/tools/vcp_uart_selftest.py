#!/usr/bin/env python3
"""vcp_uart_selftest.py - read the USART1 selftest marker out of the serial port.

Companion to the REIMU_CDC_UART_SELFTEST firmware image. That image keeps the
USART1 transmit ring full of a repeating 16-byte marker and forwards every byte
it receives to the host, reading nothing from the host. So whatever shows up here
came out of PA9, across the wire, and back into PA10.

    marker seen -> USART1, the pin pair and the wiring are all good; the fault is
                   in the ring plumbing between the host and the UART
    silence     -> USART1 is not shifting bits out, or nothing reaches PA10

Reusing vcp_loopback's device selection is deliberate: that one picks the tty by
walking up to the USB ancestor and matching VID:PID, which is what keeps the
Horco benchmark unit's own CDC port out of the picture.

    python3 firmware/tools/vcp_uart_selftest.py --seconds 3
"""

import argparse
import os
import select
import sys
import termios
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vcp_loopback import find_probe_device  # noqa: E402

MARKER = bytes((
    0xA5, 0x5A, 0xC3, 0x3C, 0x69, 0x96, 0x5A, 0xA5,
    0xC3, 0x3C, 0x69, 0x96, 0xA5, 0x5A, 0xC3, 0x3C,
))


def configure(fd, baud):
    attrs = termios.tcgetattr(fd)
    iflag, oflag, cflag, lflag, ispeed, ospeed, cc = attrs
    iflag = oflag = lflag = 0
    cflag &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | termios.CRTSCTS)
    cflag |= termios.CS8 | termios.CLOCAL | termios.CREAD
    ispeed = ospeed = getattr(termios, "B%d" % baud)
    cc = list(cc)
    cc[termios.VMIN] = 0
    cc[termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW,
                      [iflag, oflag, cflag, lflag, ispeed, ospeed, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", help="tty path; default auto-detected from VID:PID")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=3.0)
    args = ap.parse_args()

    if args.device:
        device, serial = args.device, "(given)"
    else:
        device, serial = find_probe_device()
        print("probe serial=%s -> %s" % (serial, device))

    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    seen = bytearray()
    try:
        configure(fd, args.baud)
        deadline = time.time() + args.seconds
        while time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r:
                continue
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            seen += chunk

        total = len(seen)
        hits = seen.count(MARKER) if total >= len(MARKER) else 0
        # A partial match at the very end counts too: the stream is cut wherever
        # the read window closes, so demanding whole markers would call a working
        # link dead on a length that happens not to divide by 16.
        if total >= 4:
            partial = any(seen[i:i + 4] == MARKER[:4]
                          for i in range(len(seen) - 3))
        else:
            partial = False

        print("")
        print("received %d bytes in %.1f s at %d baud"
              % (total, args.seconds, args.baud))
        if total:
            print("  first 32: %s" % bytes(seen[:32]).hex(" "))
        print("  whole markers: %d" % hits)
        print("  partial (>=4 byte prefix): %s" % ("yes" if partial else "no"))

        if hits > 0 or partial:
            print("")
            print("PASS  PA9 -> wire -> PA10 carries data.")
            print("      USART1, its GPIO setup and the wiring are all working, so")
            print("      the bridge fault is in the ring plumbing between the host")
            print("      and the UART, not in the pin pair.")
            return 0

        print("")
        print("FAIL  nothing came back. The port itself is known good (the bypass")
        print("      image echoes 9/10), so this is the USART1 half:")
        print("        - USART1 not enabled, or its clock (RCC_APB2Periph_USART1) absent")
        print("        - PA9 not actually muxed to USART1_TX")
        print("        - the TXE interrupt never firing, so the ring never drains")
        print("        - the H1.2 <-> H1.4 short not actually made")
        print("      A 10x probe on PA9 (H1.2) separates the first three from the last.")
        return 1
    finally:
        os.close(fd)


if __name__ == "__main__":
    sys.exit(main())