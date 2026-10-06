#!/usr/bin/env python3
"""vcp_txe_read.py - is USART1's TXE interrupt draining the TX ring?

Companion to dap/vcp_txe_probe.c. The register readout in vcp_diag_read.py already
established that USART1 is configured correctly and idle-empty (PA9 cfg 0x0B,
CTLR1 0x202C = UE|TE|RE|RXNEIE, STATR TXE set, BRR 0x41) while selftest -- which
fills the TX ring -- puts nothing on PA9. That leaves two unrelated faults under
one description:

    A. the interrupt never fires at all
    B. it fires and does not drain

This report separates them. It needs nothing attached to PA9: every number is
the firmware's own count.

    isr_count == 0                 -> A. Interrupt not delivered (NVIC, vector, or
                                       the peripheral enable).
    drained == 0 with a full ring   -> B. Drained nowhere. err_returns tells you
                                       whether the ISR's error branch -- which
                                       returns without touching TXE -- is the way
                                       out.
    drained > 0                     -> the drain works. Look at the pin and the
                                       wire, not at the firmware.

    python3 firmware/tools/vcp_txe_read.py --seconds 5
"""

import argparse
import os
import re
import sys
import termios
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vcp_loopback import find_probe_device  # noqa: E402

HEAD = bytes((0x54, 0x58, 0x45, 0x50))   # "TXEP"
TAIL = bytes((0x54, 0x58, 0x45))   # 3 bytes: rep[] is 20 = 4 + 13 + 3

# Named to match the firmware's own variables so the source-derived layout can
# be compared against this list verbatim.
FIELDS = ("head_lo", "head_hi", "tail_lo", "tail_hi",
          "isr_count_lo", "isr_count_hi", "drained_lo", "drained_hi",
          "err_returns_lo", "err_returns_hi",
          "ctlr1_lo", "ctlr1_hi", "statr_lo")
PAYLOAD_LEN = len(FIELDS)
REPORT_LEN = len(HEAD) + PAYLOAD_LEN + len(TAIL)

RING_SIZE = 512
RING_MASK = RING_SIZE - 1

# Named bit positions, from the SDK's ch32v20x.h.
CTLR1_UE, CTLR1_TE, CTLR1_RE = 0x2000, 0x0008, 0x0004
CTLR1_TXEIE, CTLR1_RXNEIE = 0x0080, 0x0020
STATR_TXE, STATR_TC, STATR_RXNE = 0x0080, 0x0040, 0x0020


def layout_from_source(path=None):
    """Recover the payload layout from dap/vcp_txe_probe.c itself.

    The report layout is transcribed by hand in three places otherwise, and the
    diag decoder already shipped one wrong hand-transcription that made 937
    arriving reports parse as zero. So the field order is read out of the
    firmware source instead, and the header comment is checked against it.

    Returns (ordered field names, declared array size).
    """
    if path is None:
        here = os.path.dirname(os.path.abspath(__file__))
        path = os.path.join(here, "..", "dap", "vcp_txe_probe.c")
    if not os.path.exists(path):
        return None, None

    text = open(path).read()

    size = None
    m = re.search(r"uint8_t\s+rep\s*\[\s*(\d+)\s*\]", text)
    if m:
        size = int(m.group(1))

    # "rep[4]  = (uint8_t)(head & 0xFFU);" -> index 4 holds the low byte of head.
    #
    # Each accepted form is listed explicitly rather than pattern-matched
    # loosely: an earlier version of this parser silently produced
    # ['reg', 'CTLR1', 'reg', 'STATR'] for a report whose real layout is 13
    # fields, which would have reported a mismatch forever and never a real
    # answer. Match narrowly, and say which forms are supported.
    pairs = []
    for idx, rhs in re.findall(r"rep\[\s*(\d+)\s*\]\s*=\s*(.*?);", text, re.S):
        rhs = " ".join(rhs.split())
        name = None
        # (uint8_t)(VAR & 0xFFU) or (uint8_t)(VAR >> 8)
        m = re.fullmatch(r"\(uint8_t\)\(\s*(\w+)\s*(?:&\s*0xFFU|>>\s*8)\s*\)", rhs)
        if m:
            half = "hi" if ">>" in rhs else "lo"
            name = "%s_%s" % (m.group(1), half)
        else:
            # (uint8_t)(USART1->REG & 0xFFU)
            m = re.fullmatch(r"\(uint8_t\)\(\s*USART1->(\w+)\s*&\s*0xFFU\s*\)", rhs)
            if m:
                name = "%s_lo" % m.group(1).lower()
            else:
                # (uint8_t)((USART1->REG >> 8) & 0xFFU)
                m = re.fullmatch(r"\(uint8_t\)\(\(USART1->(\w+)\s*>>\s*8\)"
                                 r"\s*&\s*0xFFU\s*\)", rhs)
                if m:
                    name = "%s_hi" % m.group(1).lower()
        if name:
            pairs.append((int(idx), name))

    pairs.sort()
    return [name for _, name in pairs], size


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


def find_records(buf):
    """Yield every report body delimited by the head and tail markers."""
    pos = 0
    while True:
        start = buf.find(HEAD, pos)
        if start < 0:
            return
        tail = buf.find(TAIL, start + len(HEAD))
        if tail < 0:
            return
        body = buf[start + len(HEAD):tail]
        if len(body) == PAYLOAD_LEN:
            yield body
            pos = tail + len(TAIL)
        else:
            pos = start + 1


def decode(rec):
    v = {}
    for name, byte in zip(FIELDS, rec):
        # Strip the trailing _lo/_hi rather than partitioning on the first "_".
        # isr_count_lo and err_returns_lo both contain an underscore of their own,
        # so partition("_") yielded the key "isr" and the verdict then raised
        # KeyError on v["isr_count"] -- caught by feeding the decoder synthetic
        # records, which is cheaper than learning it from a silent port.
        base, half = (name[:-3], "hi") if name.endswith("_hi") else (
            name[:-3], "lo") if name.endswith("_lo") else (name, "lo")
        v.setdefault(base, 0)
        v[base] |= byte << 8 if half == "hi" else byte
    v["statr"] = v.pop("statr", 0)
    v["pending"] = (v["head"] - v["tail"]) & RING_MASK
    return v


def verdict(v):
    """Return (verdict text, explanation lines) for one decoded report."""
    out = []
    isr = v["isr_count"]
    drained, err, pending = v["drained"], v["err_returns"], v["pending"]

    if isr == 0:
        out.append("A -- the interrupt is never delivered.")
        out.append("   USART1_IRQHandler has not run once, though TXEIE gets armed")
        out.append("   and NVIC_EnableIRQ(USART1_IRQn) is in the init path. Look at")
        out.append("   the vector slot and the peripheral interrupt enable, not at")
        out.append("   the ring logic.")
    elif drained == 0 and pending > 0:
        out.append("B -- the interrupt fires but drains nothing.")
        out.append("   %d entries, %d of them out the error branch, 0 bytes to DATAR,"
                   % (isr, err))
        out.append("   %d bytes still queued." % pending)
        if err:
            out.append("   The error branch reads DATAR and STATR and RETURNS,")
            out.append("   skipping the TXE branch entirely. With PA9 tied to PA10 the")
            out.append("   probe hears itself, so a framing/overrun/noise error is the")
            out.append("   steady state -- and each of those returns is a byte that")
            out.append("   does not get handed over. This matches the counts.")
        else:
            out.append("   No error-branch returns at all, so the early return is NOT")
            out.append("   the cause here. The TXE branch is being skipped for another")
            out.append("   reason.")
    elif drained > 0:
        out.append("The drain works -- %d bytes reached DATAR." % drained)
        out.append("   The TX ring holds %d and the ISR ran %d times. Software is"
                   % (pending, isr))
        out.append("   doing its job, so the fault is at the pin, the mux or the wire.")
    else:
        out.append("Undecidable: isr=%d drained=%d pending=%d"
                   % (isr, drained, pending))

    return out


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--records", type=int, default=3)
    ap.add_argument("--seconds", type=float, default=5.0)
    ap.add_argument("--trigger", action="store_true",
                    help="open the port, then write the firmware's 0x7E TXE trigger")
    ap.add_argument("--trigger-delay", type=float, default=0.0,
                    help="with --trigger, collect control reports for this many seconds first")
    args = ap.parse_args()

    # Layout check before touching hardware: a stale reader is indistinguishable
    # from a silent firmware, which is exactly the confusion this file's sibling
    # decoder caused once already.
    src_names, src_size = layout_from_source()
    if src_names is not None:
        layout_ok = (src_names == list(FIELDS) and src_size == REPORT_LEN)
        print("layout vs. dap/vcp_txe_probe.c: %s (%d bytes = %d head + %d payload"
              " + %d tail)"
              % ("ok" if layout_ok else "MISMATCH", src_size or -1, len(HEAD),
                 src_size - len(HEAD) - len(TAIL) if src_size else -1, len(TAIL)))
        if not layout_ok:
            print("  firmware order: %s" % src_names)
            print("  reader  order:  %s" % (list(FIELDS),))
            return 1

    if args.device:
        device, serial = args.device, "(given)"
    else:
        device, serial = find_probe_device()
        print("probe serial=%s -> %s" % (serial, device))

    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    buf = bytearray()
    try:
        configure(fd, args.baud)
        if args.trigger:
            if args.trigger_delay > 0.0:
                pre_deadline = time.time() + args.trigger_delay
                while time.time() < pre_deadline:
                    import select
                    remaining = pre_deadline - time.time()
                    r, _, _ = select.select([fd], [], [], min(0.2, remaining))
                    if not r:
                        continue
                    try:
                        buf += os.read(fd, 4096)
                    except OSError:
                        break
            # The firmware has a host-triggered variant specifically to remove
            # reset/open timing from this experiment. Send the trigger only
            # after termios is configured and the port is held open.
            os.write(fd, bytes((0x7E,)))
            print("sent TXE trigger 0x7E after %.3f s" % args.trigger_delay)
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

    records = list(find_records(buf))
    print("\n%d bytes, %d report(s)\n" % (len(buf), len(records)))
    if not records:
        print("FAIL  no report arrived. This image pushes one every 2000 main-loop")
        print("      passes, so silence means the wrong image is flashed.")
        print("      raw head: %s" % bytes(buf[:40]).hex(" "))
        return 1

    decoded = [decode(r) for r in records]

    # The firmware sends a few reports with TXE still disarmed, then arms it and
    # keeps reporting. TXEIE in CTLR1 says which phase a report came from, so the
    # split does not depend on ordering or on counting bytes.
    pre = [v for v in decoded if not (v["ctlr1"] & CTLR1_TXEIE)]
    post = [v for v in decoded if (v["ctlr1"] & CTLR1_TXEIE)]

    print("phase split by CTLR1.TXEIE (firmware's own flag, not by timing):")
    print("  TXE disarmed : %d report(s)" % len(pre))
    print("  TXE armed    : %d report(s)" % len(post))
    print("")

    if not pre:
        print("  Note: no pre-arm report arrived. The host opened the port after the")
        print("  firmware had already armed TXE, so there is no control phase here.")
        print("")

    for i, v in enumerate(post[:args.records] if post else []):
        print("armed report %d:" % (i + 1))
        print("  ISR ran      %6d" % v["isr_count"])
        print("  drained      %6d bytes to DATAR" % v["drained"])
        print("  err returns  %6d" % v["err_returns"])
        print("  ring         head=%d tail=%d pending=%d/%d"
              % (v["head"], v["tail"], v["pending"], RING_SIZE))
        print("  CTLR1        0x%04X  UE=%d TE=%d TXEIE=%d RXNEIE=%d"
              % (v["ctlr1"], bool(v["ctlr1"] & CTLR1_UE), bool(v["ctlr1"] & CTLR1_TE),
                 bool(v["ctlr1"] & CTLR1_TXEIE), bool(v["ctlr1"] & CTLR1_RXNEIE)))
        print("  STATR        0x%04X  TXE=%d TC=%d RXNE=%d"
              % (v["statr"], bool(v["statr"] & STATR_TXE), bool(v["statr"] & STATR_TC),
                 bool(v["statr"] & STATR_RXNE)))
        print("")

    if not post:
        print("NO ARMED REPORT ARRIVED.")
        print()
        if pre:
            print("  Reports with TXE disarmed arrived, then nothing once TXE was")
            print("  armed. The firmware stops the moment TXEIE is set, so whatever")
            print("  is wrong happens inside USART1_IRQHandler -- the interrupt")
            print("  vector, the handler itself, or a storm that never lets the main")
            print("  loop run again.")
            print("  This is NOT the same as USART1 failing to transmit: the probe")
            print("  wedged itself before it could report on the transmit side.")
        else:
            print("  Nothing arrived at all, so even the pre-arm control phase is")
            print("  missing. That is a port or image problem, not a USART1 finding.")
        return 1

    first, last = post[0], post[-1]
    if last["isr_count"] > first["isr_count"]:
        print("  ISR count advanced %d -> %d across armed reports, so the handler is"
              % (first["isr_count"], last["isr_count"]))
        print("  genuinely being called, not just not crashing.\n")

    print("verdict on the last armed report:")
    for line in verdict(last):
        print("  " + line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
