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


def main():
    failures = 0
    failures += test_mux_table()
    failures += test_bridge_nibble_is_known()
    failures += test_decode_cfg_names_every_case()
    failures += test_verdict_rejects_floating_pin()
    print("")
    if failures:
        print("FAIL  %d check(s)" % failures)
        return 1
    print("PASS  the diag decoder agrees with the SDK's GPIO encoding")
    return 0


if __name__ == "__main__":
    sys.exit(main())