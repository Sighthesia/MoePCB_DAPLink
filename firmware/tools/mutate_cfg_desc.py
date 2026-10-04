#!/usr/bin/env python3
"""Mutation test for check_cfg_desc.py -- throws away.

Builds deliberately broken copies of a probe ELF and asserts the validator
rejects each one. A checker that has only ever been seen to say PASS has not
been shown to work: it may be printing PASS because it looks at nothing.

Not part of the firmware build; run by hand when check_cfg_desc.py is changed.
    python3 firmware/tools/mutate_cfg_desc.py <elf>
"""

import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CHECKER = os.path.join(HERE, "check_cfg_desc.py")

# Offsets are read off the descriptor by hand. The layout of MyCfgDescr in a
# REIMU_DAP_V2 + REIMU_CDC_VCP build, so these can be re-derived after any
# descriptor change instead of guessed again:
#
#   +0x00  09 02 82 00 04 01 03 80 23   configuration header
#   +0x09  09 04 00 00 02 03 00 00 00   interface 0, HID
#   +0x12  09 21 11 01 00 01 22 22 00   HID descriptor
#   +0x1B  07 05 01 03 40 00 01         EP1 OUT
#   +0x22  07 05 82 03 40 00 01         EP2 IN
#   +0x29  09 04 01 00 02 FF 00 00 04   interface 1, vendor bulk
#   +0x32  07 05 03 02 40 00 00         EP3 OUT
#   +0x39  07 05 84 02 40 00 00         EP4 IN
#   +0x40  08 0B 02 02 02 02 01 00      IAD, interfaces 2..3
#   +0x48  09 04 02 00 01 02 02 01 05   interface 2, CDC control
#   +0x51  05 24 00 10 01               header functional
#   +0x56  05 24 01 00 03               call management, data iface 3
#   +0x5B  04 24 02 02                  ACM
#   +0x5F  05 24 06 02 03               union, control 2 subordinate 3
#   +0x64  07 05 87 03 40 00 0A         EP7 IN interrupt  <- bEndpointAddress at +0x66
#   +0x6B  09 04 03 00 02 0A 00 00 00   interface 3, CDC data
#   +0x74  07 05 05 02 40 00 00         EP5 OUT bulk
#   +0x7B  07 05 86 02 40 00 00         EP6 IN bulk       (total 0x82)
#
# The byte each mutation touches:
#   +0x02  wTotalLength low byte
#   +0x04  bNumInterfaces
#   +0x41  IAD bDescriptorType
#   +0x58  call management bDescriptorSubtype
#   +0x5A  call management bDataInterface
#   +0x66  EP7 bEndpointAddress
#   +0x77  EP5 bmAttributes (bulk -> interrupt)
MUTATIONS = (
    ("wTotalLength off by one", 0x02, b"\x81", "wTotalLength"),
    ("bNumInterfaces too high", 0x04, b"\x05", "bNumInterfaces"),
    ("IAD type corrupted", 0x41, b"\x24", "IAD"),
    ("unknown CDC functional subtype", 0x58, b"\x07", "subtype"),
    ("call management points nowhere", 0x5A, b"\x07", "call management"),
    ("notification EP collides with EP1", 0x66, b"\x81", "claimed twice"),
    ("CDC bulk OUT turned interrupt", 0x77, b"\x03", "not bulk"),
)


def file_offset_of_section_symbol(path, name):
    """Byte offset of a symbol's first byte inside the ELF file."""
    from elftools.elf.elffile import ELFFile
    from elftools.elf.sections import SymbolTableSection
    with open(path, "rb") as handle:
        elf = ELFFile(handle)
        symtab = elf.get_section_by_name(".symtab")
        for sym in symtab.iter_symbols():
            if sym.name == name and sym["st_size"] > 0:
                sec = elf.get_section(sym["st_shndx"])
                return (sym["st_value"] - sec["sh_addr"]) + sec["sh_offset"]
        raise SystemExit("%s not found in %s" % (name, path))


def run_checker(path):
    proc = subprocess.run([sys.executable, CHECKER, "--quiet", path],
                          capture_output=True, text=True)
    return proc.returncode, proc.stdout + proc.stderr


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: mutate_cfg_desc.py <elf>")
    source = sys.argv[1]

    code, out = run_checker(source)
    if code != 0:
        print("FAIL  the unmutated image does not pass, so the mutations below "
              "prove nothing:")
        print(out)
        return 1
    print("PASS  unmutated image passes (exit 0)")

    base = file_offset_of_section_symbol(source, "MyCfgDescr")
    failures = 0
    with tempfile.TemporaryDirectory(dir="/tmp/opencode") as tmp:
        for name, offset, replacement, expect in MUTATIONS:
            path = os.path.join(tmp, "mut.elf")
            with open(source, "rb") as src, open(path, "wb") as dst:
                data = bytearray(src.read())
                at = base + offset
                if bytes(data[at:at + len(replacement)]) == replacement:
                    print("FAIL  mutation %r would change nothing: the byte at "
                          "+0x%X already is %s" % (name, offset,
                                                   replacement.hex()))
                    failures += 1
                    continue
                data[at:at + len(replacement)] = replacement
                dst.write(data)

            code, out = run_checker(path)
            if code == 0:
                print("FAIL  %-38s -> validator still says PASS" % name)
                failures += 1
            elif expect not in out:
                print("FAIL  %-38s -> rejected, but the report does not mention "
                      "%r" % (name, expect))
                failures += 1
            else:
                print("PASS  %-38s -> exit 1, mentions %r"
                      % (name, expect))

    print("")
    if failures:
        print("%d mutation(s) not caught" % failures)
        return 1
    print("all %d mutations caught" % len(MUTATIONS))
    return 0


if __name__ == "__main__":
    sys.exit(main())