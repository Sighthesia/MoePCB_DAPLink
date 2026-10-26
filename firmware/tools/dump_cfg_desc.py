#!/usr/bin/env python3
"""dump_cfg_desc.py - print a built image's configuration descriptor(s) as bytes.

Deliberately independent of check_cfg_desc.py: this one shares no code with the
validator, so a bug in the validator cannot hide a wrong table here, and a wrong
table cannot be explained away by the code that was supposed to judge it. It
does one thing -- locate the array in the ELF, print its declared length and
every byte with its offset -- and leaves interpretation to whoever reads it.

Usage:
    dump_cfg_desc.py firmware/build/cirno_usb_dap_native_runtime_dual.elf
    dump_cfg_desc.py --raw --symbol MyCfgDescrMidi <elf>

Exit status 0 when the symbols were found, 1 otherwise (including "found none",
which is a real failure: every image with a USB device carries one).
"""

import argparse
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection

# In the order a dual image would present them. A single-personality image has
# exactly MyCfgDescr.
CANDIDATES = ("MyCfgDescr", "MyCfgDescrDapV2", "MyCfgDescrMidi")


def read_symbols(path):
    """{name: bytes} for every configuration array the ELF defines.

    st_size, not "to the end of the section": the arrays are declared with an
    explicit length so the host reads exactly that many bytes and no more.
    """
    out = {}
    with open(path, "rb") as handle:
        elf = ELFFile(handle)
        symtab = elf.get_section_by_name(".symtab")
        if not isinstance(symtab, SymbolTableSection):
            raise SystemExit("%s has no .symtab; is it stripped?" % path)
        for sym in symtab.iter_symbols():
            if sym.name not in CANDIDATES or sym["st_size"] == 0:
                continue
            if sym["st_shndx"] == "SHN_UNDEF":
                continue
            sec = elf.get_section(sym["st_shndx"])
            if sec is None or not hasattr(sec, "data"):
                continue
            start = sym["st_value"] - sec["sh_addr"]
            out[sym.name] = sec.data()[start:start + sym["st_size"]]
    return out


def describe(name, blob):
    """Print the configuration header's own claims, then every byte."""
    print("== %s ==" % name)
    if len(blob) < 9:
        print("  array is %d bytes, too short to be a configuration" % len(blob))
        return
    total = blob[2] | (blob[3] << 8)
    print("  declared length (st_size) : %d" % len(blob))
    print("  wTotalLength              : %d (0x%04X)" % (total, total))
    print("  bNumInterfaces            : %d" % blob[4])
    if total != len(blob):
        print("  !! wTotalLength and the declared length disagree")
    print("  bytes:")
    for off in range(0, len(blob), 16):
        chunk = blob[off:off + 16]
        hexes = " ".join("%02X" % b for b in chunk)
        print("    %3d 0x%03X  %-47s" % (off, off, hexes))
    print("")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    ap.add_argument("--symbol", default=None,
                    help="dump only this symbol")
    ap.add_argument("--raw", action="store_true",
                    help="print the bytes as one comma-separated list")
    args = ap.parse_args()

    syms = read_symbols(args.elf)
    names = [n for n in CANDIDATES if n in syms]
    if args.symbol:
        names = [args.symbol] if args.symbol in syms else []
    if not names:
        print("error: no configuration descriptor found in %s (looked for %s)"
              % (args.elf, ", ".join(CANDIDATES)), file=sys.stderr)
        return 1

    print("%s" % args.elf)
    print("found %d: %s\n" % (len(names), ", ".join(names)))
    for name in names:
        if args.raw:
            print("%s = %s" % (name, ", ".join("0x%02X" % b for b in syms[name])))
        else:
            describe(name, syms[name])
    return 0


if __name__ == "__main__":
    sys.exit(main())
