#!/usr/bin/env python3
"""Read the power-off memory page straight out of the chip.

Why this exists
---------------
"Settings do not stick" has several very different causes, and they look
identical from the outside -- pressing buttons and power cycling cannot tell
them apart:

  1. the page was never programmed      (address wrong, write never reached it)
  2. the erase or the program was refused (write protection, wrong window)
  3. it was written, but the load path rejects the record (magic/CRC mismatch)
  4. a different address is read than written

Reading the raw page separates them in one round trip, and it does so with none
of this repository's save/load logic in the path: the vendor command copies 24
bytes out of flash and nothing else decides anything.

Usage:
    python3 firmware/tools/config_diag.py            # read the page
    python3 firmware/tools/config_diag.py --write    # force erase+write, then read

Interpretation:
    24 bytes all 0xFF          the page is still erased. Nothing has ever been
                               programmed there, so this is (1) or (2) -- not a
                               CRC or load-path problem.
    magic 45 4F 4D 43          "MOEC": the record is where we expect it. A CRC
                               mismatch means the write was torn or partial.
    magic wrong, not all 0xFF  something else owns this page, or the address
                               points at image data.

The transport is imported from ble_diag_read.py on purpose: that path (65-byte
hidraw write with a leading Report ID, then a 64-byte read) is the one already
verified against this firmware. Re-implementing it here would be a second
chance to get the framing wrong, in a tool whose whole job is to be trusted
about what the flash contains.

Requires hidraw access to the probe; run firmware/tools/enable_dap_access.sh
once if it reports a permission error.
"""

import argparse
import os
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from ble_diag_read import find_hidraw, read_report  # noqa: E402

CONFIG_DIAG_READ = 0x17
CONFIG_DIAG_WRITE = 0x18
CONFIG_DIAG_STATE = 0x1A

# Mirrors PANEL_KEY_ACTION_* in panel_key.h.
ACTION_NAMES = {
    0: "NONE",
    1: "LOCK (short press, menu closed)",
    2: "MENU_MOVE (short press, menu open)",
    3: "MENU_TOGGLE (double press, menu open)",
    4: "MENU_OPEN (hold)",
    5: "MENU_CLOSE (hold while open)",
}

MAGIC = bytes([0x45, 0x4F, 0x4D, 0x43])  # 0x434D4F45 little-endian = "MOEC"
RECORD_LEN = 24

# FLASH_Status, verbatim from ch32v20x_flash.h. The numbering starts at 1 and
# COMPLETE is 4, NOT 0 -- reading this table as 0-based is what made an earlier
# version of this tool report every successful write as a TIMEOUT, and that
# misreading sent a whole debugging round after a fault that did not exist.
FLASH_STATUS = {
    1: "BUSY",
    2: "ERROR_PG (program failed)",
    3: "ERROR_WRP (write protected)",
    4: "COMPLETE",
    5: "TIMEOUT",
}


# The CRC covers only the meaningful bytes of the record -- magic, version,
# size, the CRC field itself, and the six settings -- and stops before the
# compiler-inserted hole that precedes `reserved`. See CIRNO_CONFIG_CRC_SPAN in
# config_store.c: hashing the tail made the checksum depend on stack garbage
# from whichever session wrote the record.
CRC_SPAN = 18


def crc32_with_zeroed_crc(record):
    """The module's CRC: CRC-32 over the first CRC_SPAN bytes, crc field zeroed."""
    buf = bytearray(record[:CRC_SPAN])
    buf[8:12] = b"\x00\x00\x00\x00"
    return zlib.crc32(bytes(buf)) & 0xFFFFFFFF


def show(record, write_status=None):
    if write_status is not None:
        erase, program = write_status
        print(f"force write: erase={erase} [{FLASH_STATUS.get(erase, '?')}]")
        print(f"             program={program} [{FLASH_STATUS.get(program, '?')}]")
        ok = (erase == 4 and program == 4)
        print(f"             => {'write succeeded' if ok else 'write FAILED'}")

    print("page:", " ".join(f"{b:02X}" for b in record))

    if record == b"\xff" * RECORD_LEN:
        print()
        print("=> STILL ERASED. The write path never took effect.")
        print("   That rules out the CRC and the load path: there is nothing")
        print("   there to reject. The fault is in the erase/program step or in")
        print("   the address it is aimed at.")
        if write_status is not None and write_status[0] == 0 and write_status[1] == 0:
            print("   Both statuses say COMPLETE, so the controller accepted the")
            print("   operation but nothing landed -- wrong address window, or the")
            print("   page is being written somewhere other than where it is read.")
        return

    if record[:4] == MAGIC:
        magic = int.from_bytes(record[0:4], "little")
        version = int.from_bytes(record[4:6], "little")
        size = int.from_bytes(record[6:8], "little")
        crc = int.from_bytes(record[8:12], "little")
        computed = crc32_with_zeroed_crc(record)
        print()
        print(f"=> record present: magic=0x{magic:08X} version={version} size={size}")
        print(f"   remember_enabled={record[12]} pattern={record[13]} "
              f"brightness={record[14]} ble={record[15]} "
              f"usb={record[16]} touch_locked={record[17]}")
        print(f"   crc=0x{crc:08X} computed=0x{computed:08X} "
              f"{'OK' if crc == computed else 'MISMATCH'}")
        return

    print()
    print("=> magic mismatch, and not erased. This page holds something else,")
    print("   or the read address is not the write address.")


def show_state(path, timeout):
    """Save counters plus the live in-RAM settings (vendor subcommand 0x1A).

    This is what separates "the write path is never reached" from "it is reached
    and fails": the raw page cannot tell them apart, and neither can pressing
    buttons.
    """
    response = read_report(path, timeout, CONFIG_DIAG_STATE)
    if response is None or len(response) < 25:
        print("no state reply (image predates subcommand 0x1A?)")
        return
    body = response[1:]
    entered = int.from_bytes(body[0:4], "little")
    written = int.from_bytes(body[4:8], "little")
    succeeded = int.from_bytes(body[8:12], "little")
    last_status = body[12]
    remember = body[13]
    pattern = body[14]
    brightness = body[15]
    usb = body[16]
    locked = body[17]
    ble = body[18]
    loaded = body[19]
    live_lock = body[20]
    menu_open = body[21]
    key_down = body[22]
    last_action = body[23]

    print(f"Save() entered:    {entered}")
    print(f"  ...actually wrote: {written}")
    print(f"  ...succeeded:      {succeeded}")
    print(f"  last flash status: {last_status} "
          f"[{FLASH_STATUS.get(last_status, '?')}]")
    print()
    print(f"live settings in RAM (record loaded at boot: {loaded}):")
    print(f"  remember_enabled={remember} pattern={pattern} "
          f"brightness={brightness}")
    print(f"  ble={ble} usb={usb} touch_locked(record)={locked}")
    print(f"  live touch lock={live_lock}  menu open={menu_open}")
    print(f"  key held={key_down}  last gesture={last_action} "
          f"[{ACTION_NAMES.get(last_action, '?')}]")
    print()
    if entered == 0:
        print("=> Save() has NEVER been called. The problem is upstream of the")
        print("   flash: no gesture reached the save path.")
    elif written == 0:
        print("=> Save() ran but always took the 'already identical' branch.")
        print("   Either the settings never changed, or the comparison looks at")
        print("   bytes that always differ.")
    elif succeeded == 0:
        print("=> Save() wrote and failed every time. See the flash status above.")
    else:
        print("=> Save() has written successfully at least once.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true",
                        help="force an erase+write first, reporting the flash statuses")
    parser.add_argument("--state", action="store_true",
                        help="save counters and the live in-RAM settings")
    parser.add_argument("--timeout", type=float, default=1.0)
    args = parser.parse_args()

    path = find_hidraw()
    if path is None:
        sys.exit("probe not found: no hidraw node with USB id 1a86:8019.\n"
                 "Is the board plugged in and enumerated?")

    if args.state:
        show_state(path, args.timeout)
        return

    if args.write:
        response = read_report(path, args.timeout, CONFIG_DIAG_WRITE)
        command = CONFIG_DIAG_WRITE
        if response is None:
            sys.exit("no reply to the force-write command")
        # [0x80, erase, program, 24 bytes]
        if invalid(response):
            invalid_reply(command)
            return
        erase, program = response[1], response[2]
        show(response[3:3 + RECORD_LEN], write_status=(erase, program))
        return

    response = read_report(path, args.timeout, CONFIG_DIAG_READ)
    if response is None:
        sys.exit("no reply to the read command")
    if invalid(response):
        invalid_reply(CONFIG_DIAG_READ)
        return
    show(response[1:1 + RECORD_LEN])


def invalid(response):
    """True when the board answered ID_DAP_Invalid.

    The reply is [0x80, 0xFF]: the command echo plus one byte. Anything shorter
    than a record is either that or a framing problem, and both mean "do not
    interpret these bytes as a page"."""
    return len(response) < 1 + RECORD_LEN


def invalid_reply(command):
    """The firmware answered ID_DAP_Invalid: this subcommand is not in it.

    Worth its own message rather than letting the byte 'ff' fall through to the
    page interpreter, which would report a magic mismatch and send the reader
    looking at flash addresses when the actual answer is "the image on the board
    predates this command"."""
    sys.exit(
        f"the board answered ID_DAP_Invalid to subcommand 0x{command:02X}.\n"
        "That command is not in the firmware currently running -- this is an\n"
        "older image. Flash the current build first:\n"
        "    (hold the panel key while plugging in, then)\n"
        "    wchisp flash firmware/build/cirno_usb_dap_native_runtime_vcp.bin"
    )


if __name__ == "__main__":
    main()
