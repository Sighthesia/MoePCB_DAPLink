#!/usr/bin/env python3
"""Ask the probe which firmware build it is running.

Why this exists
---------------
More than once a fix appeared not to work because the image on the board was
older than the source being edited -- and nothing about the board's behaviour
said so. Every symptom looked like "the fix is wrong", which sent the debugging
at the source instead of at the flashing step.

CMSIS-DAP already has the answer: ID_DAP_Info(4) returns the firmware version
string, and firmware/Makefile bakes the git commit into it. So this asks.

Usage:
    python3 firmware/tools/fw_version.py
    python3 firmware/tools/fw_version.py --expect HEAD   # compare against the
                                                        # current checkout

Exit status is 0 when a version was read, 1 when it could not be. With
--expect, it is also 1 when the board's build differs from the requested one --
that is what makes it usable as a gate before a bench run.
"""

import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from ble_diag_read import find_hidraw, read_report  # noqa: E402

DAP_ID_DAP_FW_VER = 4


def read_version(path, timeout=1.0):
    """ID_DAP_Info(4): request [0x00, 4], reply [0x00, len, ascii...]."""
    # read_report() hardcodes subcommand 0x12, so the DAP_Info request needs its
    # own write. Same framing: 65-byte write with a leading Report ID.
    fd = os.open(path, os.O_RDWR)
    try:
        import select

        packet = bytes([0x00, DAP_ID_DAP_FW_VER]).ljust(64, b"\x00")
        os.write(fd, b"\x00" + packet)
        ready, _, _ = select.select([fd], [], [], timeout)
        if not ready:
            return None
        reply = os.read(fd, 64)
    finally:
        os.close(fd)

    if len(reply) < 2:
        return None
    length = reply[1]
    text = reply[2:2 + length]
    return text.decode("ascii", "replace")


def current_checkout():
    repo = os.path.dirname(os.path.dirname(HERE))
    try:
        out = subprocess.run(
            ["git", "-C", repo, "rev-parse", "--short=7", "HEAD"],
            capture_output=True, text=True, check=True,
        )
    except (OSError, subprocess.CalledProcessError):
        return None
    return out.stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--expect", metavar="COMMIT",
                        help="'HEAD' or a commit prefix the board must be running")
    args = parser.parse_args()

    path = find_hidraw()
    if path is None:
        sys.exit("probe not found: no hidraw node with USB id 1a86:8019.\n"
                 "Is the board plugged in and enumerated?")

    version = read_version(path)
    if version is None:
        sys.exit("no reply to ID_DAP_Info(4)")

    expected = None
    if args.expect:
        expected = current_checkout() if args.expect == "HEAD" else args.expect
        if expected is None:
            sys.exit("could not resolve the expected commit (not a git checkout?)")

    print(f"board is running: {version}")
    if expected is not None:
        print(f"checkout is:      {expected}")
        if version.startswith(expected):
            print("=> match")
        else:
            print("=> MISMATCH: the board is running a different build.")
            print("   Flash before trusting any bench result:")
            print("     wchisp flash firmware/build/cirno_usb_dap_native_runtime_vcp.bin")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
