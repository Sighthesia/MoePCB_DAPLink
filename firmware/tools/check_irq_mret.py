#!/usr/bin/env python3
"""Check that every interrupt vector installed in a CH32V20x image can exit the
trap with `mret`.

Why this check exists
---------------------
The WCH BLE library ships its vector bridges in C:

    void BB_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
    void BB_IRQHandler(void) { BB_IRQLibHandler(); }

The toolchain this repo builds with (riscv32-esp-elf-gcc) does not implement the
`interrupt` attribute and only warns ("'interrupt' attribute directive ignored").
Compiled as ordinary C the bridge becomes a bare tail call - `j BB_IRQLibHandler`
- with no register save and, because the library handler is an ordinary C
function, no `mret`. The library handler ends in `ret`, so the trap is exited
through the interrupted code's own `ra`, with the stack shifted by the trap
frame and `mstatus.MIE` left cleared. The board dies on the first baseband
interrupt and the failure surfaces later as an illegal instruction whose PC is
whatever the shifted `ret` read.

A handler installed in the vector table must therefore end its own body in
`mret`. The safe shapes are the library's own LLE_IRQHandler and this repo's
USBFS_IRQHandler (save the GPRs, call the library handler, restore, `mret`).
A body that never returns - it spins (`j .`) or resets the chip - is accepted,
because there is nothing to return to.

Usage:
    check_irq_mret.py <image.elf> [<image.elf> ...] [--objdump PROG] [--readelf PROG]
                      [-v] [--allow SYMBOL ...]

Exit status is 0 when every installed handler can exit its trap.
"""

import argparse
import os
import re
import subprocess
import sys

# QingKe V4 vector table layout for these parts: the startup places .vector at a
# 1024-byte aligned base (symbol `_vector_base`) and entry n sits at
# base + 4*n, where n is the value of the *_IRQn enumerator (0..15 are the
# system exceptions, 16.. the peripheral interrupts). Measured against the built
# images: USBFS (59) -> USBFS_IRQHandler, BB (63) -> BB_IRQHandler,
# LLE (64) -> LLE_IRQHandler.
VECTOR_BASE_SYMBOL = "_vector_base"
VECTOR_BASE_ALIGN = 1024

TAIL_JUMP_DEPTH = 4
UNKNOWN_SIZE_LIMIT = 0x200


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          text=True, check=True).stdout


def parse_sections(objdump, elf):
    """Return {name: (vma, size, file_offset)} for the sections."""
    out = {}
    for line in run([objdump, "-h", elf]).splitlines():
        parts = line.split()
        if len(parts) < 7 or not parts[0].isdigit():
            continue
        try:
            size, vma, _lma, off = (int(p, 16) for p in parts[2:6])
        except ValueError:
            continue
        out.setdefault(parts[1], (vma, size, off))
    return out


def parse_symbols(readelf, elf):
    """Return (syms, by_addr): syms sorted by address, by_addr preferring the
    largest (and non-weak) symbol at each address."""
    syms = []
    for line in run([readelf, "-sW", elf]).splitlines():
        parts = line.split()
        # Num: Value Size Type Bind Vis Ndx Name
        if len(parts) < 8 or not parts[0].endswith(":"):
            continue
        try:
            addr = int(parts[1], 16)
            size = int(parts[2])
        except ValueError:
            continue
        typ, bind, ndx = parts[3], parts[4], parts[6]
        name = " ".join(parts[7:])
        if ndx == "UND" or not name or typ not in ("FUNC", "NOTYPE", "OBJECT"):
            continue
        syms.append((addr, size, name, bind == "WEAK"))
    syms.sort(key=lambda s: (s[0], s[1]))

    by_addr = {}
    for addr, size, name, weak in syms:
        cur = by_addr.get(addr)
        # prefer a sized, strong symbol: the weak startup default shares one
        # address with ~50 aliases and must not win over a real handler.
        rank = (size > 0, not weak, size)
        if cur is None or rank > cur[0]:
            by_addr[addr] = (rank, (addr, size, name, weak))
    by_addr = {a: v[1] for a, v in by_addr.items()}
    return syms, by_addr


def read_words(elf, vma, size, off):
    with open(elf, "rb") as fh:
        fh.seek(off)
        raw = fh.read(size)
    return [int.from_bytes(raw[i:i + 4], "little") for i in range(0, len(raw) - 3, 4)]


def disassemble(objdump, elf, start, stop):
    out = run([objdump, "-d", "--start-address=%d" % start,
               "--stop-address=%d" % stop, elf])
    insns = []
    # 4 hex digits for a compressed instruction, 8 for a full one.
    for line in out.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\s+[0-9a-f]{4}(?:[0-9a-f]{4})?\s+(.*)$", line)
        if m:
            insns.append((int(m.group(1), 16), m.group(2).strip()))
    return insns


def body_range(syms, by_addr, addr):
    """Disassembly range for the function entered at addr."""
    sym = by_addr.get(addr)
    size = sym[1] if sym else 0
    if size:
        return addr, addr + size
    following = [s[0] for s in syms if s[0] > addr]
    size = (min(following) - addr) if following else UNKNOWN_SIZE_LIMIT
    return addr, addr + min(size, UNKNOWN_SIZE_LIMIT)


def classify(objdump, elf, syms, by_addr, addr, depth=0, seen=None):
    """Classify the code entered at `addr`:
    'mret'   - leaves the trap properly
    'spin'   - never returns (spins in place)
    anything else - the trap is exited through ordinary control flow (broken).
    """
    if seen is None:
        seen = set()
    if addr in seen or depth > TAIL_JUMP_DEPTH:
        return ("chain", "tail-jump chain did not resolve")
    seen.add(addr)

    start, stop = body_range(syms, by_addr, addr)
    insns = disassemble(objdump, elf, start, stop)
    if not insns:
        return ("unknown", "no instructions decoded at %#x" % addr)

    text = [i[1] for i in insns]
    if any(i.startswith("mret") for i in text):
        return ("mret", "")
    if any(i.startswith("ret") for i in text):
        return ("ret", "body contains ret")

    last_addr, last = insns[-1]
    m = re.match(r"j\s+([0-9a-f]+)(?:\s*<.*>)?\s*$", last)
    if m:
        target = int(m.group(1), 16)
        # A jump that stays inside this body is a deliberate spin (or a loop
        # that never exits); a jump anywhere else is a tail call into other
        # code, which must still resolve to an mret.
        if start <= target < stop:
            return ("spin", "spins at %s" % last)
        verdict, note = classify(objdump, elf, syms, by_addr, target, depth + 1, seen)
        return (verdict, note or ("tail-jumped to %#x" % target))
    return ("fallthrough", "ends at '%s' without mret" % last)


def classify_kind(verdict, note):
    return ("PASS (%s)%s" % (verdict, (": " + note) if note else "") if verdict in ("mret", "spin")
            else "FAIL (%s)%s" % (verdict, (": " + note) if note else ""))


def check_image(elf, objdump, readelf, verbose, allow):
    sections = parse_sections(objdump, elf)
    if ".vector" not in sections:
        print("%s: no .vector section" % os.path.basename(elf))
        return False
    vma, size, off = sections[".vector"]
    syms, by_addr = parse_symbols(readelf, elf)

    base = None
    for addr, _sz, name, _weak in syms:
        if name == VECTOR_BASE_SYMBOL:
            base = addr
            break
    if base is None:
        base = (vma + VECTOR_BASE_ALIGN - 1) & ~(VECTOR_BASE_ALIGN - 1)

    groups = {}
    for idx, word in enumerate(read_words(elf, vma, size, off)):
        addr = vma + 4 * idx
        if word == 0 or addr < base or (addr - base) % 4:
            continue
        n = (addr - base) // 4
        # The *_IRQn enumerators are the vector indices: 2/3/5/8/9/12/14 are the
        # system exceptions, 16.. the peripheral interrupts (ch32v20x.h).
        kind = ("exception %d" % n) if n < 16 else ("IRQ %d" % n)
        groups.setdefault(word, []).append((n, kind))

    print("%s (vector base %#x)" % (os.path.basename(elf), base))
    bad = []
    for target in sorted(groups):
        entries = groups[target]
        kinds = ", ".join(k for _n, k in entries[:4])
        if len(entries) > 4:
            kinds += ", +%d more" % (len(entries) - 4)
        sym = by_addr.get(target)
        name = sym[2] if sym else "(no symbol)"
        weak = sym[3] if sym else False

        if weak:
            # The startup's one shared weak default covers every IRQ the image
            # does not implement; a spin there is the intended policy.
            print("  %-28s -> %#-10x %-22s weak default (not implemented)" % (kinds, target, name))
            continue

        verdict, note = classify(objdump, elf, syms, by_addr, target)
        ok = verdict in ("mret", "spin")
        if not ok and name in allow:
            print("  %-28s -> %#-10x %-22s ALLOWED by --allow (not a trap-return bug "
                  "handled here)" % (kinds, target, name))
            continue
        if not ok:
            bad.append((kinds, target, name, verdict, note))
        if verbose or not ok:
            print("  %-28s -> %#-10x %-22s %s" % (kinds, target, name, classify_kind(verdict, note)))

    if bad:
        print("FAIL: %s: %d handler(s) entered from the vector table never mret:" %
              (os.path.basename(elf), len(bad)))
        for kinds, target, name, verdict, note in bad:
            print("  %-28s %#-10x %-22s (%s: %s)" % (kinds, target, name, verdict, note))
        return False
    print("PASS: every installed handler can exit its trap")
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf", nargs="+")
    ap.add_argument("--objdump", default="objdump")
    ap.add_argument("--readelf", default="readelf")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="also list handlers that passed")
    ap.add_argument("--allow", action="append", default=[],
                    metavar="SYMBOL",
                    help="do not fail on this handler (repeatable); pass it only "
                         "for a handler the image provably cannot enter, and say "
                         "why at the call site")
    args = ap.parse_args()

    allow = set(args.allow)
    ok = True
    for elf in args.elf:
        ok = check_image(elf, args.objdump, args.readelf, args.verbose, allow) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
