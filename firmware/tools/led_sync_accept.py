#!/usr/bin/env python3
"""Compare the drawn pixels of two MoEPCB boards over CMSIS-DAP HID.

Vendor command 0x20 returns the 18 bytes the renderer last wrote (six RGB
triples) and is deliberately excluded from DAP_Activity_Note(), so sampling it
does not replace the animation with the activity pulse. This is the passive
read the frame-sync acceptance needs; 0x1B must not be used for the comparison.

The two reads cannot be exactly simultaneous. The tool samples A, then B, then
A again; if A did not change, B's sample belongs to the same 10 ms frame and the
pair is comparable. Pairs where A moved are counted as skipped, not failed.

    python3 firmware/tools/led_sync_accept.py \
        --peripheral /dev/hidraw8 --central /dev/hidraw7 --rounds 600

Exit code 0 when the stable-pair match rate is at least --min-match (default
0.95) and the longest run of mismatches is at most --max-run (default 1).
"""

import argparse
import os
import sys

from ble_diag_read import read_report

CMD_PIXELS = 0x20
PIXEL_BYTES = 18
REPORT_SIZE = 64


def sample(path, timeout):
    reply = read_report(path, timeout, CMD_PIXELS)
    if reply is None:
        return None
    if len(reply) < 1 + PIXEL_BYTES or reply[0] != 0x80:
        return None
    return bytes(reply[1:1 + PIXEL_BYTES])


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--peripheral", required=True,
                        help="hidraw node of the peripheral (VCP image)")
    parser.add_argument("--central", required=True,
                        help="hidraw node of the central image")
    parser.add_argument("--rounds", type=int, default=600,
                        help="attempted A/B pairs (default 600, about 10 s)")
    parser.add_argument("--min-match", type=float, default=0.95,
                        help="minimum stable-pair match rate (default 0.95)")
    parser.add_argument("--max-run", type=int, default=1,
                        help="maximum consecutive mismatches (default 1)")
    parser.add_argument("--timeout", type=float, default=0.5)
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()

    for path in (args.peripheral, args.central):
        if not os.path.exists(path):
            sys.exit(f"{path}: not found")

    stable = 0
    matched = 0
    moved = 0
    failed = 0
    run = 0
    max_run = 0
    first_mismatch = None

    for index in range(args.rounds):
        a1 = sample(args.peripheral, args.timeout)
        b = sample(args.central, args.timeout)
        a2 = sample(args.peripheral, args.timeout)
        if (a1 is None) or (b is None) or (a2 is None):
            failed += 1
            continue
        if a1 != a2:
            moved += 1
            continue
        stable += 1
        if a1 == b:
            matched += 1
            run = 0
        else:
            run += 1
            if run > max_run:
                max_run = run
            if first_mismatch is None:
                first_mismatch = (index, a1.hex(), b.hex())
        if (not args.quiet) and ((index + 1) % 100 == 0):
            print(f"  {index + 1}/{args.rounds}: stable={stable} "
                  f"matched={matched} moved={moved} failed={failed}")
            sys.stdout.flush()

    if stable == 0:
        sys.exit("no stable pairs: are both boards running a 0x20-capable image?")

    rate = matched / stable
    print(f"pairs        {args.rounds} attempted, {stable} stable, "
          f"{moved} skipped (frame moved), {failed} read failures")
    print(f"match        {matched}/{stable} = {rate:.3f}")
    print(f"max run      {max_run} consecutive mismatch(es)")
    if first_mismatch is not None:
        idx, a, b = first_mismatch
        print(f"first miss   pair {idx}: peripheral={a} central={b}")

    if (rate < args.min_match) or (max_run > args.max_run):
        sys.exit(1)


if __name__ == "__main__":
    main()
