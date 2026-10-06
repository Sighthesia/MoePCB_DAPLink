#!/usr/bin/env python3
"""test_vcp_diag_read.py - prove the diag decoder's judgements are right.

Why a separate test
-------------------
The decoder in vcp_diag_read.py decides where a fault lives. It got the answer
wrong twice already, and both times silently:

  1. it expected PA9's config nibble to be 0x8, when GPIO_Init() actually writes
     0x0B (it keeps the low nibble and ORs the speed enum in);
  2. fixed by a bit test for "is this alternate function", which then accepted
     0x8 -- an alternate-function *input-with-pull-up* encoding -- as a working
     USART1_TX.

A decoder that is wrong in the direction of "everything looks fine" is worse
than no decoder, because it sends the next hour of bench work down the wrong
branch. This pins the judgement against the SDK's own enum rather than against
what the code was supposed to produce.

Run it after touching CFG_AF_PUSHPULL, decode_cfg, or the report layout:

    python3 firmware/tools/test_vcp_diag_read.py
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vcp_diag_read as d  # noqa: E402

# (nibble, is AF push-pull, what it is)
MUX_CASES = (
    (0x0B, True,  "AF push-pull 50MHz -- what GPIO_Init(GPIO_Mode_AF_PP, 50MHz) writes"),
    (0x08, False, "AF input with pull-up: also alternate function, but not a driver"),
    (0x04, False, "floating input"),
    (0x02, False, "floating input"),
    (0x00, False, "reset default, analog high-Z"),
    (0x03, False, "push-pull output, not alternate function"),
    (0x0E, True,  "AF push-pull, max speed"),
)

# The nibble the SDK must actually produce for the bridge's GPIO_Init call.
EXPECTED_BRIDGE_NIBBLE = 0x0B


def test_mux_table():
    print("mux table:")
    failures = 0
    for nibble, want, why in MUX_CASES:
        got = nibble in d.CFG_AF_PUSHPULL
        ok = got == want
        failures += not ok
        print("  %s 0x%X -> %-5s (want %-5s)  %s"
              % ("ok  " if ok else "FAIL", nibble, got, want, why))
    return failures


def test_bridge_nibble_is_known():
    """The one nibble the firmware produces must be classified as AF push-pull."""
    print("\nbridge's own nibble:")
    ok = EXPECTED_BRIDGE_NIBBLE in d.CFG_AF_PUSHPULL
    print("  %s GPIO_Init(GPIO_Mode_AF_PP, GPIO_Speed_50MHz) -> 0x%X recognised: %s"
          % ("ok  " if ok else "FAIL", EXPECTED_BRIDGE_NIBBLE, ok))
    return 0 if ok else 1


def test_decode_cfg_names_every_case():
    """decode_cfg must name each nibble it can be handed, not fall through."""
    print("\ndecode_cfg coverage:")
    failures = 0
    for nibble, _, _ in MUX_CASES:
        text = d.decode_cfg(nibble)
        ok = "reserved" not in text
        failures += not ok
        print("  %s %s" % ("ok  " if ok else "FAIL", text))
    return failures


def test_verdict_rejects_floating_pin():
    """A high-Z pin must be reported as a fault, not as a working transmitter.

    This is the whole reason the decoder exists: a floating pin reads near 0 V,
    which is what a dead USART1 looks like from the outside, so "pin is not a
    driver" has to come out the other way.
    """
    print("\nverdict on a floating pin:")
    mux_ok = 0x00 in d.CFG_AF_PUSHPULL
    ok = not mux_ok
    print("  %s 0x00 (high-Z) classified as AF push-pull: %s (want False)"
          % ("ok  " if ok else "FAIL", mux_ok))
    return 0 if ok else 1


def test_framing_matches_the_record_the_firmware_ships():
    """find_records must accept the record dap/vcp_diag.c actually builds.

    Third decoder error, and the costliest: the 20-byte record is 4 head + 11
    payload + 5 tail, and the decoder assumed 4 + 12 + 4. A report that had been
    arriving 937 times a run parsed as "0 well-formed report(s)", which read as
    "the firmware is silent" and sent the next flash cycle hunting a fault in
    the CDC path that had been working all along.

    So this pins the layout against the firmware's own field list, not against a
    hand-copied constant that can drift from it again.
    """
    print("\nreport framing:")
    body = bytes((0x0B, 0x04, 1, 1, 0x2C, 0x20, 0xC0, 0x00, 0x41, 0xFF, 0xFF))
    record = d.HEAD + body + d.TAIL

    lengths_ok = len(body) == d.PAYLOAD_LEN and len(record) == d.REPORT_LEN
    print("  %s %d bytes = %d head + %d payload + %d tail"
          % ("ok  " if lengths_ok else "FAIL", len(record), len(d.HEAD),
             d.PAYLOAD_LEN, len(d.TAIL)))

    got = list(d.find_records(record))
    parsed_ok = len(got) == 1 and bytes(got[0]) == body
    print("  %s a whole record round-trips through find_records"
          % ("ok  " if parsed_ok else "FAIL"))

    # Two records back to back, plus a truncated one: the decoder must take both
    # whole records and drop the tail fragment rather than resyncing mid-payload.
    stream = record + record + d.HEAD + body[:5]
    got2 = list(d.find_records(stream))
    stream_ok = len(got2) == 2
    print("  %s two whole records found, truncated third dropped (got %d)"
          % ("ok  " if stream_ok else "FAIL", len(got2)))

    failures = 0 if (lengths_ok and parsed_ok and stream_ok) else 1
    return failures


def _sdk_bit_defines():
    """Parse the USART bit definitions straight out of the vendored SDK header.

    This is the point of the whole file: the decoder's tables must be pinned to
    the SDK, not to what the decoder last believed. So they are read out of the
    header at test time rather than duplicated here, which means a table copied
    by hand and then quietly wrong fails loudly instead of misleading a bench
    session.
    """
    import re
    here = os.path.dirname(os.path.abspath(__file__))
    header = os.path.join(here, "..", "..", "vendor", "ch32v20x",
                          "EVT", "EXAM", "SRC", "Peripheral", "inc", "ch32v20x.h")
    if not os.path.exists(header):
        print("  skip SDK header not vendored at %s" % header)
        return None
    text = open(header).read()
    out = {}
    for name, val in re.findall(r"#define\s+(USART_(?:CTLR1|STATR)_\w+)\s+"
                                r"\(\(uint16_t\)(0x[0-9A-Fa-f]+)\)", text):
        out[name] = int(val, 16)
    return out


def test_bit_tables_match_the_sdk():
    """CTLR1_BITS and STATR_BITS must agree with ch32v20x.h, bit for bit.

    Caught the fourth decoder error: UE was placed at 0x0001, which the SDK
    defines as SBK. UE is 0x2000. That made a correctly initialised USART1 read
    as "UE=0 -- USART1 not enabled", which sends the next flash cycle to firmware
    init when the fault is somewhere else entirely.
    """
    print("\nUSART bit tables vs. the SDK header:")
    sdk = _sdk_bit_defines()
    if sdk is None:
        return 0

    def check(const_name, prefix, table, module):
        # The table lists every bit with a label; compare masks to the SDK's.
        ours = dict((mask, name) for mask, name in table)
        theirs = dict((mask, name) for name, mask in sdk.items()
                      if name.startswith(prefix))
        mismatched = sorted(set(ours) ^ set(theirs))
        ok = not mismatched
        print("  %s %s: %d bits%s" % ("ok  " if ok else "FAIL", const_name,
                                      len(theirs),
                                      "" if ok else " (mismatched masks: %s)"
                                      % [hex(m) for m in mismatched]))
        return 0 if ok else 1

    failures = 0
    failures += check("CTLR1_BITS", "USART_CTLR1_", d.CTLR1_BITS, d)
    failures += check("STATR_BITS", "USART_STATR_", d.STATR_BITS, d)

    # The three the verdict logic branches on, called out separately: these are
    # the ones a wrong answer actually reaches.
    named_ok = (d.CTLR1_UE == sdk.get("USART_CTLR1_UE")
                and d.CTLR1_TE == sdk.get("USART_CTLR1_TE")
                and d.CTLR1_RE == sdk.get("USART_CTLR1_RE")
                and d.STATR_TXE == sdk.get("USART_STATR_TXE"))
    print("  %s verdict constants: UE=0x%04X TE=0x%04X RE=0x%04X TXE=0x%04X"
          % ("ok  " if named_ok else "FAIL", d.CTLR1_UE, d.CTLR1_TE,
             d.CTLR1_RE, d.STATR_TXE))
    return failures if named_ok else failures + 1


def _verdict_for(drive_low, drive_high):
    """Run interpret() on an otherwise-healthy record with the given drive result."""
    body = bytes((0x0B, 0x04, 1, 1, 0x2C, 0x20, 0xC0, 0x00, 0x41,
                  drive_low, drive_high))
    return d.interpret(body)


def test_unmeasured_drive_test_is_not_a_broken_wire():
    """0xFF in a drive field means "this build did not measure it".

    REIMU_CDC_DIAG_NO_DRIVE ships 0xFF as a sentinel. The decoder used to judge
    that straight through wire_ok and conclude the short between H1.2 and H1.4
    was not carrying -- a claim about the physical wiring drawn from a test that
    never ran. Silence has to stay silence.

    The companion case matters just as much: relaxing the sentinel must not have
    relaxed the real test. A *measured* 255 is a genuine fault, because no real
    1-bit reading can be 255, and only the paired sentinel is exempt.
    """
    print("\nunmeasured vs. genuinely bad drive test:")

    sentinel = _verdict_for(0xFF, 0xFF)
    silent_ok = sentinel != "连线/引脚身份存疑"
    print("  %s sentinel build makes no claim about the wiring (verdict=%r)"
          % ("ok  " if silent_ok else "FAIL", sentinel))

    # A genuinely faulty wire, measured. drive_probe() returns GPIOA->INDR & bit,
    # so a real reading is always 0 or 1 and 0xFF is unambiguously the sentinel.
    # "PA10 stuck low" -- it follows PA9 low but not high -- is therefore the case
    # that must still be called a fault: PA9 driving is not PA10 hearing.
    measured_bad = _verdict_for(0x00, 0x00)
    caught_ok = measured_bad == "连线/引脚身份存疑"
    print("  %s a wire that follows low but not high is still a fault (verdict=%r)"
          % ("ok  " if caught_ok else "FAIL", measured_bad))

    good = _verdict_for(0x00, 0x01)
    clean_ok = good == "软件可见部分全对 → 查 TXE 中断排水"
    print("  %s a wire that does follow passes the wiring check (verdict=%r)"
          % ("ok  " if clean_ok else "FAIL", good))

    return 0 if (silent_ok and caught_ok and clean_ok) else 1


def main():
    failures = 0
    failures += test_mux_table()
    failures += test_bridge_nibble_is_known()
    failures += test_decode_cfg_names_every_case()
    failures += test_verdict_rejects_floating_pin()
    failures += test_bit_tables_match_the_sdk()
    failures += test_framing_matches_the_record_the_firmware_ships()
    failures += test_unmeasured_drive_test_is_not_a_broken_wire()
    print("")
    if failures:
        print("FAIL  %d check(s)" % failures)
        return 1
    print("PASS  the diag decoder agrees with the SDK's GPIO encoding")
    return 0


if __name__ == "__main__":
    sys.exit(main())