#!/usr/bin/env python3
"""vcp_loopback.py - TX/RX loopback check for the CDC-ACM serial bridge.

What it proves, and what it does not
-----------------------------------
With H1.2 (PA9 = USART1_TX) shorted to H1.4 (PA10 = USART1_RX), every byte the
host writes should come back byte-for-byte. A pass therefore exercises the whole
path in one go: the CDC class requests, EP5 OUT, the USART3/1 transmit ring, the
TXE interrupt, the pin actually driving, the wire, the pin actually receiving,
the RX ring, EP6 IN, and the host's read. That is a genuine end-to-end check and
a pass is trustworthy on its own.

A *fail* proves nothing by itself, because the same silence would come from a
fault anywhere on that path. Put a scope on PA9 first (firmware/tools/
VCP_SERIAL.md step 4): a waveform that the host cannot see means the USB side,
no waveform at all means the USART1 side.

The device is picked by VID:PID -> sysfs -> serial, never by a column guess.
Picking the wrong probe is silent -- the Horco benchmark unit also exposes a
cdc_acm port, so a mis-selected /dev/ttyACMx looks exactly like a pass.

Usage:
    vcp_loopback.py                       # auto-pick, 115200 8N1
    vcp_loopback.py --device /dev/ttyACM1
    vcp_loopback.py --baud 9600 --bytes 512
"""

import argparse
import os
import pty
import select
import sys
import termios
import tty
import time

OUR_VID = "1a86"
OUR_PID = "8019"


def _usb_identity(sysfs_start):
    """Walk up from a sysfs node to the USB device that owns it.

    Returns (vendor, product, serial) or None. Walking up rather than building a
    path by hand is the point: the interface directory name embeds the bus and
    port numbers (3-2.2:1.3), which is not knowable from the device tree layout
    and was guessed wrong the first time.
    """
    node = os.path.realpath(sysfs_start)
    while node and node != "/":
        vid = os.path.join(node, "idVendor")
        if os.path.exists(vid):
            product = os.path.join(node, "idProduct")
            serial = ""
            if not os.path.exists(product):
                return None
            with open(vid) as fh:
                v = fh.read().strip()
            with open(product) as fh:
                p = fh.read().strip()
            spath = os.path.join(node, "serial")
            if os.path.exists(spath):
                with open(spath) as fh:
                    serial = fh.read().strip()
            return v, p, serial
        node = os.path.dirname(node)
    return None


def find_probe_device():
    """Return (tty_path, serial) for our 1a86:8019 probe, or raise.

    Enumerates the ttyACM nodes the kernel already created and keeps only the one
    whose USB ancestor carries our VID:PID. That makes choosing the Horco
    benchmark unit structurally impossible instead of merely unlikely.
    """
    import glob
    seen = []
    for tty_path in sorted(glob.glob("/dev/ttyACM*")):
        node = os.path.join("/sys/class/tty", os.path.basename(tty_path), "device")
        ident = _usb_identity(node)
        if ident is None:
            seen.append((tty_path, "无法解析 USB 祖先"))
            continue
        v, p, serial = ident
        if v == OUR_VID and p == OUR_PID:
            return tty_path, serial
        seen.append((tty_path, "%s:%s serial=%s" % (v, p, serial or "?")))

    detail = "\n  ".join("%s -> %s" % (t, d) for t, d in seen) or "(系统里没有 ttyACM 节点)"
    raise SystemExit(
        "没有找到 %s:%s 的串口节点。当前 /dev/ttyACM* 的归属：\n  %s\n"
        "  如果 Horco 也列在这里，它不是本探针，不要往它上面敲字符。"
        % (OUR_VID, OUR_PID, detail)
    )


def configure(fd, baud):
    """115200 8N1, raw, no flow control, non-blocking reads with a short timer."""
    attrs = termios.tcgetattr(fd)
    iflag, oflag, cflag, lflag, ispeed, ospeed, cc = attrs
    iflag = 0                                   # no parity mark/space, no CR/NL translation
    oflag = 0
    lflag = 0                                   # no echo: the loopback is the only echo
    cflag &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | termios.CRTSCTS)
    cflag |= termios.CS8 | termios.CLOCAL | termios.CREAD
    ispeed = ospeed = getattr(termios, "B%d" % baud)
    cc = list(cc)
    cc[termios.VMIN] = 0                        # non-blocking read
    cc[termios.VTIME] = 1                       # 100 ms per read
    termios.tcsetattr(fd, termios.TCSANOW,
                      [iflag, oflag, cflag, lflag, ispeed, ospeed, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)


def read_exact(fd, want, timeout):
    """Read up to `want` bytes, give up after `timeout` seconds of silence."""
    buf = bytearray()
    deadline = time.time() + timeout
    while len(buf) < want:
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        r, _, _ = select.select([fd], [], [], remaining)
        if not r:
            continue
        try:
            chunk = os.read(fd, want - len(buf))
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
    return bytes(buf)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", help="tty path; default auto-detected from VID:PID")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--bytes", type=int, default=64,
                    help="payload length; 64 is one full-speed packet, the case "
                         "where the endpoint and the rings interact most")
    ap.add_argument("--rounds", type=int, default=10)
    ap.add_argument("--timeout", type=float, default=2.0)
    args = ap.parse_args()

    if args.device:
        device, serial = args.device, "(given)"
    else:
        device, serial = find_probe_device()
        print("probe %s:%s serial=%s -> %s" % (OUR_VID, OUR_PID, serial, device))

    if not os.path.exists(device):
        raise SystemExit("%s does not exist" % device)

    # The CDC driver only sends SET_LINE_CODING and SET_CONTROL_LINE_STATE while a
    # process holds the port open, so the port must stay open across the whole
    # test. Opening it also asserts DTR, which is what makes the firmware publish
    # a SERIAL_STATE notification.
    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        configure(fd, args.baud)
        time.sleep(0.2)

        # A pattern that would not survive a framing or bit-order mistake: no
        # run of identical bytes, no 0x00/0xFF that a stuck line would fake.
        payload = bytes(((i * 37 + 11) & 0x7F) | 0x01 for i in range(args.bytes))

        passed = 0
        first_bad = None
        for r in range(args.rounds):
            os.write(fd, payload)
            got = read_exact(fd, len(payload), args.timeout)
            if got == payload:
                passed += 1
                if r == 0:
                    print("round 1: %d bytes echoed back exactly" % len(got))
            else:
                if first_bad is None:
                    first_bad = (r, got)

        print("")
        print("loopback: %d/%d rounds, %d bytes each, %d baud 8N1"
              % (passed, args.rounds, args.bytes, args.baud))
        if passed == args.rounds:
            print("PASS  %s returns every byte unchanged" % device)
            return 0

        r, got = first_bad
        print("FAIL  first bad round %d: got %d of %d bytes" % (r, len(got), len(payload)))
        if got:
            shown = min(len(got), 32)
            print("  sent  : %s" % payload[:shown].hex(" "))
            print("  recv  : %s" % got[:shown].hex(" "))
            if len(got) < len(payload):
                print("  note  : short read. With the scope on PA9, a waveform "
                      "here points at the USB side; silence points at USART1.")
        else:
            print("  nothing came back at all. Do NOT read this as a USB fault:")
            print("  put a 10x probe on PA9 (H1.2) and send the payload again.")
            print("  waveform -> the host is not draining EP6;")
            print("  silence   -> the UART is not transmitting.")
        return 1
    finally:
        os.close(fd)


if __name__ == "__main__":
    sys.exit(main())