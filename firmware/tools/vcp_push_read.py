#!/usr/bin/env python3
"""vcp_push_read.py - read the PUSH frames from the vcp_push_test firmware image.

Companion to dap/vcp_push_test.c, which pushes a PUSH-prefixed frame on a timer
and reads nothing from the host. The frame is 32 bytes: a four-byte magic, 24
bytes of fixed filler, then a 32-bit sequence number that counts up, so a gap in
the stream is visible rather than merely suspected.

This is the experiment that separates two things the earlier bisection left
conflated. bypass echoes 9/10 and diag pushes nothing; both use the same ring
and the same endpoint, and differ only in whether a host write supplied the
bytes.

    frames seen -> pushing on a timer works, so the fault is inside diag
    silence     -> pushing without a host write never works, and bypass's 9/10
                   is only ever about the round trip

    python3 firmware/tools/vcp_push_read.py --seconds 5
"""

import argparse
import os
import sys
import termios
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vcp_loopback import find_probe_device  # noqa: E402

MAGIC = bytes((0x50, 0x55, 0x53, 0x48))   # "PUSH"
FRAME_LEN = 32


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


def frames_in(buf):
    out = []
    pos = 0
    while True:
        start = buf.find(MAGIC, pos)
        if start < 0:
            return out
        frame = buf[start:start + FRAME_LEN]
        if len(frame) < FRAME_LEN:
            return out
        seq = int.from_bytes(frame[28:32], "little")
        out.append(seq)
        pos = start + FRAME_LEN


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=5.0)
    args = ap.parse_args()

    if args.device:
        device, serial = args.device, "(given)"
    else:
        device, serial = find_probe_device()
        print("probe serial=%s -> %s" % (serial, device))

    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    buf = bytearray()
    try:
        configure(fd, args.baud)
        deadline = time.time() + args.seconds
        while time.time() < deadline:
            import select
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r:
                continue
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
    finally:
        os.close(fd)

    seqs = frames_in(buf)
    print("\n%d bytes in %.1f s, %d PUSH frame(s)" % (len(buf), args.seconds, len(seqs)))
    if seqs:
        print("  sequence numbers: %s%s" % (seqs[:12], " ..." if len(seqs) > 12 else ""))
        gaps = [b - a for a, b in zip(seqs, seqs[1:]) if b != a + 1]
        if gaps:
            print("  gaps in the sequence: %d (%s)" % (len(gaps), gaps[:8]))
        else:
            print("  sequence is contiguous")
        print("")
        print("PASS  the bridge pushes on a timer without a host write.")
        print("      So the ring, EP6 and USB_CDC_Service() are all fine, and the")
        print("      fault is inside what diag/selftest do differently.")
        return 0

    print("")
    print("FAIL  no PUSH frame arrived, though the image sends one every")
    print("      2000 main-loop passes without waiting for anything.")
    print("      Raw bytes for comparison: %s" % bytes(buf[:48]).hex(" "))
    print("      Check first that this image is the one flashed:")
    print("        lsusb | grep 1a86:8019")
    return 1


if __name__ == "__main__":
    sys.exit(main())