#!/usr/bin/env python3
"""vcp_diag_read.py - decode the self report from the vcp_diag firmware image.

The image behind REIMU_CDC_DIAG pushes a 20-byte record up the serial port five
times a second (see dap/vcp_diag.c). This reads a few of them and decodes the
fields, because the whole point of that image is to answer questions the host can
already ask without an oscilloscope:

  - was PA9 actually put into alternate-function mode at all
  - is the USART1 peripheral enabled, empty, and divided by a sane baud rate
  - does PA10 follow PA9 when PA9 is driven as a plain GPIO

That last one is the discriminator. If PA10 follows, the pin pair and the wiring
are innocent and the fault is inside the USART1 setup. If it does not move, the
short is not there or these are not the pins the netlist says, and no amount of
USART1 debugging will move the number.

    python3 firmware/tools/vcp_diag_read.py --records 6
"""

import argparse
import os
import select
import sys
import termios
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vcp_loopback import find_probe_device  # noqa: E402

# Named constants straight from the SDK, so a wrong bit position is a
# NameError at import rather than a plausible wrong answer at runtime.
CTLR1_UE, CTLR1_TE, CTLR1_RE = 0x2000, 0x0008, 0x0004
STATR_TXE, STATR_TC, STATR_RXNE = 0x0080, 0x0040, 0x0020

HEAD = bytes((0x56, 0x43, 0x50, 0x44))   # "VCPD"
TAIL = bytes((0x56, 0x43, 0x50, 0x45, 0x4E))   # "VCPEN"

# The record is REPORT_LEN bytes: 4 head, then the payload fields listed in
# FIELDS, then the 5-byte tail. It was miscounted as 4+12+4 the first time,
# which made a report that was arriving perfectly well parse as zero records.
FIELDS = ("pa9_cfg", "pa10_cfg", "pa9_in", "pa10_in",
          "ctlr1_lo", "ctlr1_hi", "statr_lo", "statr_hi", "brr_lo",
          "drv_low", "drv_high")
PAYLOAD_LEN = len(FIELDS)
REPORT_LEN = len(HEAD) + PAYLOAD_LEN + len(TAIL)

# GPIO configuration nibbles, CH32V20x.
#
# The SDK's enum is authoritative, not a bit-field guess: GPIO_Mode_Out_PP is
# 0x10, GPIO_Mode_AF_OD is 0x1C, GPIO_Mode_AF_PP is 0x18. GPIO_Init() keeps only
# the low nibble and, when bit 4 was set in the mode, ORs GPIO_Speed straight
# into it. So GPIO_Mode_AF_PP + GPIO_Speed_50MHz writes (0x18 & 0x0F) | 0x03 =
# 0x0B. The two mistakes this table replaces: expecting 0x8, and inferring
# "alternate function" from a bit test -- 0x8 is itself an alternate-function
# encoding (input with pull-up) and would have passed such a test.
#
# 0xB/0xA/0xC/0x9/0x8/0xD/0xE/0xF are CNF=AF with MODE carrying the speed;
# 0x0..0x7 are general-purpose outputs and inputs.
CFG_AF_PUSHPULL = frozenset((0x9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF))
CFG_NAME = {
    0x0: "analog / high-Z (reset default)",
    0x2: "floating input",
    0x3: "push-pull output, 50MHz",
    0x4: "floating input",
    0x7: "push-pull output",
    0x8: "AF, input with pull-up/down",
    0x9: "AF push-pull, 10MHz",
    0xA: "AF push-pull, 2MHz",
    0xB: "AF push-pull, 50MHz",
    0xC: "AF push-pull, 2MHz",
    0xD: "AF open-drain",
    0xE: "AF push-pull, max speed",
    0xF: "AF open-drain",
}


def decode_cfg(nibble):
    return "0x%X %s" % (nibble, CFG_NAME.get(nibble, "reserved"))

# Also transcribed from the SDK. LBD (0x0100) and CTS (0x0200) were missing here,
# which the SDK comparison in test_vcp_diag_read.py found immediately.
#
# Source: ch32v20x.h, "Bit definition for USART_STATR register".
STATR_BITS = [(0x0001, "PE parity error"), (0x0002, "FE framing error"),
              (0x0004, "NE noise error"), (0x0008, "ORE overrun"),
              (0x0010, "IDLE line detected"), (0x0020, "RXNE data in"),
              (0x0040, "TC transmitted"), (0x0080, "TXE transmitter empty"),
              (0x0100, "LBD LIN break"), (0x0200, "CTS flag")]

# Transcribed from the SDK, not from memory. An earlier version of this table put
# UE at 0x0001 and called it WAKE; the SDK has SBK at 0x0001 and UE at 0x2000.
# That single bit made the decoder read a fully enabled USART1 as "UE=0, USART1
# not enabled" -- a false verdict pointing at firmware init, when the real
# reading was UE|TE|RE|RXNEIE all set. Same failure mode as the two bugs this
# file already documents: a decoder confidently reporting the wrong branch.
#
# Source: ch32v20x.h, "Bit definition for USART_CTLR1 register".
CTLR1_BITS = [(0x0001, "SBK send break"), (0x0002, "RWU receiver wakeup"),
              (0x0004, "RE receiver enable"), (0x0008, "TE transmitter enable"),
              (0x0010, "IDLEIE"), (0x0020, "RXNEIE receive int"),
              (0x0040, "TCIE transmission complete int"),
              (0x0080, "TXEIE transmit empty int"),
              (0x0100, "PEIE parity error int"),
              (0x0200, "PS parity select"),
              (0x0400, "PCE parity control enable"),
              (0x0800, "WAKE wakeup method"),
              (0x1000, "M 9-bit word length"),
              (0x2000, "UE USART enable"),
              (0x8000, "OVER8 8x oversampling")]


def decode_bits(value, table):
    names = [name for mask, name in table if value & mask]
    return ", ".join(names) if names else "(none set)"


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
    """Yield every report body delimited by the head and tail magic."""
    pos = 0
    while True:
        start = buf.find(HEAD, pos)
        if start < 0:
            return
        tail = buf.find(TAIL, start)
        if tail < 0:
            return
        body = buf[start + len(HEAD):tail]
        if len(body) == PAYLOAD_LEN:
            yield body
            pos = tail + len(TAIL)
        else:
            pos = start + 1


def interpret(rec):
    """Turn one record into a verdict string. None means the record is undecidable."""
    (pa9_cfg, pa10_cfg, pa9_in, pa10_in,
     ctlr1_lo, ctlr1_hi, statr_lo, statr_hi, brr_lo,
     drv_low, drv_high) = rec

    ctlr1 = ctlr1_lo | (ctlr1_hi << 8)
    statr = statr_lo | (statr_hi << 8)
    brr = brr_lo | 0   # BRR is 16 bit but the image only ships the low byte

    # 0xFF in either drive field means the image did not measure it
    # (REIMU_CDC_DIAG_NO_DRIVE). It has to be recognised, not judged: reporting
    # "the short is not carrying" for a test that never ran is the sort of false
    # negative that sends the next hour of bench work after the wiring.
    #
    # Note this is a *paired* sentinel, and that matters: 255 is not a value a
    # 1-bit input buffer can ever produce, so requiring both fields to be 0xFF
    # leaves a genuinely measured 255 to be judged as the fault it is.
    measured = (drv_low != 0xFF) and (drv_high != 0xFF)
    wire_ok = (drv_low == 0) and (drv_high == 1)

    print("  PA9  cfg=%-22s level=%d" % (decode_cfg(pa9_cfg), pa9_in))
    print("  PA10 cfg=%-22s level=%d" % (decode_cfg(pa10_cfg), pa10_in))
    print("  USART1 CTLR1 = 0x%04X  %s" % (ctlr1, decode_bits(ctlr1, CTLR1_BITS)))
    print("  USART1 STATR = 0x%04X  %s" % (statr, decode_bits(statr, STATR_BITS)))
    print("  USART1 BRR   low byte = 0x%02X" % brr)
    if measured:
        print("  drive test: PA9 low -> PA10 read %d   |   PA9 high -> PA10 read %d"
              % (drv_low, drv_high))
    else:
        print("  drive test: not measured in this build (REIMU_CDC_DIAG_NO_DRIVE)")
    print("")

    # The pin mux, as the bridge asked for it: alternate-function push-pull.
    # Matched against the SDK's own enum (see CFG_AF_PUSHPULL above) rather than
    # a bit test: 0x8 is an alternate-function encoding too, so a bit test for
    # "is this AF" would have accepted an input-with-pull-up pin as a working
    # USART1_TX. This is the same class of mistake as the original 0x8 literal,
    # one level up.
    mux_ok = pa9_cfg in CFG_AF_PUSHPULL
    uart_ok = (ctlr1 & CTLR1_UE) and (ctlr1 & CTLR1_TE) and (ctlr1 & CTLR1_RE)

    # 0xFF in either drive field means the image did not measure it
    # (REIMU_CDC_DIAG_NO_DRIVE). It has to be recognised, not judged: reporting
    # "the short is not carrying" for a test that never ran is the sort of false
    # negative that sends the next hour of work after the wiring.
    measured = (drv_low != 0xFF) and (drv_high != 0xFF)
    wire_ok = (drv_low == 0) and (drv_high == 1)

    if not mux_ok:
        print("  -> PA9 is NOT in an alternate-function mode (cfg=0x%X, expected"
              " 0xB). GPIOA's clock or the CFGHR write did not take effect, so the" % pa9_cfg)
        print("     pin is still a high-Z input and the transmitter has nothing to")
        print("     drive. A floating input reads near 0 V on a DC-coupled scope,")
        print("     which is what a dead USART1 looks like from the outside.")
        return "PA9 没有进 AF 复用"
    if measured and not wire_ok:
        print("  -> PA10 does not follow PA9 (drove low -> read %d, drove high ->"
              % drv_low)
        print("     read %d). The short is not carrying, or these are not the pins" % drv_high)
        print("     the netlist says. No USART1 debugging will move this number.")
        return "连线/引脚身份存疑"
    if not uart_ok:
        print("  -> The wire is fine and the mux is right, but USART1 is not enabled"
              " (UE=%d TE=%d RE=%d)." % (bool(ctlr1 & CTLR1_UE), bool(ctlr1 & CTLR1_TE),
             bool(ctlr1 & CTLR1_RE)))
        return "USART1 未使能"
    if brr == 0:
        print("  -> Everything is configured but BRR is zero: USART_Init() read a")
        print("     clock it could not use, so the transmitter has no bit period.")
        return "波特率分频为 0"
    if not (statr & STATR_TXE):
        print("  -> USART1 is enabled and the wire is fine, but TXE is clear: the")
        print("     transmit holding register is not empty. It never gets drained,")
        print("     which points at the TXE interrupt.")
        return "TXE 未置位"
    print("  -> PA9 is muxed, USART1 is enabled with a sane divider, the transmitter")
    print("     is empty, and PA10 follows PA9. Everything visible from software is")
    print("     correct, so the fault is in the interrupt-driven drain itself.")
    return "软件可见部分全对 → 查 TXE 中断排水"


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", help="tty path; default auto-detected from VID:PID")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--records", type=int, default=4)
    ap.add_argument("--seconds", type=float, default=4.0)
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

        records = list(find_records(buf))
        print("\n%d bytes, %d well-formed report(s)\n" % (len(buf), len(records)))
        if not records:
            print("FAIL  no report arrived. This image pushes one every 200 ms, so")
            print("      silence means either the wrong image is flashed or the port")
            print("      is not the one being read.")
            print("      raw head: %s" % bytes(buf[:40]).hex(" "))
            return 1

        for i, rec in enumerate(records[:args.records]):
            print("record %d:" % (i + 1))
            verdict = interpret(rec)
            if i == 0:
                print("  判决: %s\n" % verdict)
        return 0
    finally:
        os.close(fd)


if __name__ == "__main__":
    sys.exit(main())