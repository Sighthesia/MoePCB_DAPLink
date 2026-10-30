#!/usr/bin/env python3
"""Fail the build if a linked image grows into the settings page.

config_store.h claims the last 4 KiB page of the 256 KiB application region for
the power-off memory record, and wchisp writes the image from address 0 upward. If an image ever grows past the page's base, flashing a new
firmware would erase the page on every download and -- worse -- the erase would
happen *before* the settings were ever read, so the failure would look like
"power-off memory randomly stopped working" rather than like a size overflow.

This check is the only place that turns that into a build error. Reading it as
"the image must be smaller than 0x3F000 bytes" is correct but incomplete: the
region above the page belongs to the BLE ROM contract in Link_ble.ld, and the
margin is what actually keeps a future change from wandering in.

Usage:
    python3 check_config_page.py <elf> [...]

Resolves the highest address the image actually occupies from the ELF program
headers (the same question wchisp answers when it writes the .bin), not from the
file size: .bss is not in the file but also not in flash, while .data's load
address is.
"""
import subprocess
import struct
import sys

# The page lives at 0x0803F000 in the flash programming alias window, while the
# ELF's load addresses are in the execution window starting at 0. Both name the
# same bytes; the comparison has to happen in one of them, so this file asks the
# ELF's question (execution addresses, 0-based) and converts the page down.
#
# Keeping both numbers explicit rather than deriving one from the other is
# deliberate: the pair is the fact being asserted, and a typo in either should
# be visible here.
CONFIG_PAGE_ALIAS_ADDR = 0x0803F000   # what config_store.h writes
FLASH_ALIAS_BASE = 0x08000000         # ch32v20x.h: FLASH base, alias region
CONFIG_PAGE_ADDR = CONFIG_PAGE_ALIAS_ADDR - FLASH_ALIAS_BASE
CONFIG_PAGE_SIZE = 0x1000


def read_elf_load_end(path):
    """Highest address covered by any PT_LOAD segment, in the ELF's own space."""
    with open(path, "rb") as handle:
        ident = handle.read(16)
        if ident[:4] != b"\x7fELF":
            raise SystemExit(f"{path}: not an ELF file")
        if ident[4] != 1:
            raise SystemExit(f"{path}: not a 32-bit ELF")
        if ident[5] != 1:
            raise SystemExit(f"{path}: not little-endian")

        # ELF32 header: e_phoff is at offset 28, e_phentsize at 42, e_phnum at 44.
        handle.seek(28)
        (e_phoff,) = struct.unpack("<I", handle.read(4))
        handle.seek(42)
        (e_phentsize,) = struct.unpack("<H", handle.read(2))
        (e_phnum,) = struct.unpack("<H", handle.read(2))

        end = 0
        for index in range(e_phnum):
            handle.seek(e_phoff + index * e_phentsize)
            header = handle.read(e_phentsize)
            p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz = struct.unpack_from(
                "<IIIIII", header, 0
            )
            if p_type != 1:  # PT_LOAD
                continue
            # A segment counts against flash only if it has file content to be
            # programmed. Load address is what wchisp writes at, so use p_paddr.
            if p_filesz == 0:
                continue
            end = max(end, p_paddr + p_filesz)
        return end


def read_bin_size(elf_path):
    """Cross-check: the .bin next to the .elf is what actually gets flashed."""
    bin_path = elf_path[:-4] + ".bin" if elf_path.endswith(".elf") else None
    if not bin_path:
        return None
    try:
        import os

        return os.path.getsize(bin_path)
    except OSError:
        return None


def main(argv):
    if not argv:
        print("usage: check_config_page.py <elf> [...]", file=sys.stderr)
        return 2

    failures = 0
    for elf in argv:
        try:
            end = read_elf_load_end(elf)
        except OSError as error:
            print(f"check-config-page: cannot read {elf}: {error}", file=sys.stderr)
            failures += 1
            continue

        bin_size = read_bin_size(elf)
        detail = f"image ends at 0x{end:05X}"
        if bin_size is not None:
            detail += f" ({bin_size} B)"

        if end > CONFIG_PAGE_ADDR:
            print(
                f"FAIL {elf}: {detail}, but the settings page starts at "
                f"0x{CONFIG_PAGE_ADDR:05X} (0x{CONFIG_PAGE_ALIAS_ADDR:08X} in "
                f"the programming window). Move CIRNO_CONFIG_FLASH_ADDR in "
                f"config_store.h or shrink the image.",
                file=sys.stderr,
            )
            failures += 1
        else:
            print(
                f"PASS {elf}: {detail}, "
                f"{(CONFIG_PAGE_ADDR - end) / 1024:.1f} KiB clear of the settings page"
            )

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
