#!/usr/bin/env python3
"""check_ble_sdk.py - verify the external WCH BLE SDK package boundary.

Why this exists
---------------
The CH32V208 BLE controller needs WCH's precompiled BLE stack, which the
pinned `vendor/ch32v20x` revision baef0054588f4826548429ff4e7a9257d752ef2f
does not contain. Until a package is supplied locally and audited, no BLE
firmware target may claim to link or run. This checker is the build gate:
`make check-ble-sdk` runs it, and only new BLE targets may depend on it --
ordinary targets (`all`, `usb-dap-native-runtime`,
`usb-dap-native-runtime-vcp`, `check`) never read `BLE_SDK_DIR`.

Usage:
    python3 tools/check_ble_sdk.py "$(BLE_SDK_DIR)"

Takes exactly one argument: the SDK directory. Exit status 0 when every
check passes, 1 otherwise. Output is deterministic: required files are
checked in a fixed order and symbol lists are printed sorted.

What it verifies
----------------
1. The directory exists and contains exactly these non-empty files:
       libwchble.a
       wchble.h
       wchble_rom.h
       ble_task_scheduler.S
   Each is reported with size and SHA-256. Missing or empty files fail.
2. `libwchble.a` is inspected with the configured cross-toolchain `nm`
   (`<CROSS_COMPILE>nm`, else `riscv32-esp-elf-nm`, `riscv-none-embed-nm`,
   `riscv32-unknown-elf-nm`, falling back to host `nm`; override with
   `BLE_NM`). These defined symbols are required:
       BLE_LibInit, TMOS_SystemProcess, LLE_IRQLibHandler, BB_IRQHandler
   If any is missing the checker fails and prints the actual defined
   symbol list instead of guessing aliases. It also reports whether each
   name is declared in the supplied headers, so a header that documents
   different entry points shows up as an explicit discrepancy, not a
   silent substitution.
3. Best effort: `readelf -h` on the archive must show a RISC-V machine
   type (rv32imac/ilp32 firmware ABI). If no readelf is found this step
   is reported SKIP, not PASS.
4. `wchble_rom.hex`, when present, is reported with size and SHA-256;
   when absent it is reported as not supplied (it is optional).

Reference: docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md
section 2 and section 6, firmware/tools/BLE_SDK_LAYOUT.md.
Public GitHub repositories (e.g. openwch/E_Card) are reference material
only: their binaries must never be downloaded or committed, and a package
counts as pinned only after this checker passes on a locally supplied copy.
"""

import hashlib
import os
import re
import shutil
import subprocess
import sys

# Required package members, in the fixed (deterministic) check order.
REQUIRED_FILES = (
    "libwchble.a",
    "wchble.h",
    "wchble_rom.h",
    "ble_task_scheduler.S",
)

# Optional package member.
OPTIONAL_ROM_HEX = "wchble_rom.hex"

# Symbols the BLE link tasks assume. These are the names the build gate
# requires; if the supplied headers document different ones, the checker
# fails with the actual list rather than aliasing.
REQUIRED_SYMBOLS = (
    "BLE_LibInit",
    "TMOS_SystemProcess",
    "LLE_IRQLibHandler",
    "BB_IRQHandler",
)

HEADER_FILES = ("wchble.h", "wchble_rom.h")


def fail(message):
    print("FAIL: %s" % message)
    return 1


def find_nm():
    override = os.environ.get("BLE_NM")
    if override:
        return override if shutil.which(override) else None
    prefix = os.environ.get("CROSS_COMPILE")
    candidates = []
    if prefix:
        candidates.append(prefix + "nm")
    candidates += (
        "riscv32-esp-elf-nm",
        "riscv-none-embed-nm",
        "riscv32-unknown-elf-nm",
        "nm",
    )
    for name in candidates:
        if shutil.which(name):
            return name
    return None


def find_readelf(nm_path):
    if nm_path and nm_path.endswith("-nm"):
        candidate = nm_path[: -len("-nm")] + "-readelf"
        if shutil.which(candidate):
            return candidate
    for name in ("riscv32-esp-elf-readelf", "riscv-none-embed-readelf", "readelf"):
        if shutil.which(name):
            return name
    return None


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def header_declares(sdk_dir, symbol):
    pattern = re.compile(r"\b%s\b" % re.escape(symbol))
    found_in = []
    for name in HEADER_FILES:
        path = os.path.join(sdk_dir, name)
        try:
            with open(path, "r", errors="replace") as handle:
                if pattern.search(handle.read()):
                    found_in.append(name)
        except OSError:
            pass
    return found_in


def main(argv):
    if len(argv) != 2:
        print("usage: check_ble_sdk.py <ble-sdk-dir>")
        return fail("expected exactly one SDK directory argument, got %d" % (len(argv) - 1))
    sdk_dir = argv[1]
    if not os.path.isdir(sdk_dir):
        return fail("SDK directory not found: %s" % sdk_dir)

    failures = []

    # Step 1: required files, fixed order.
    for name in REQUIRED_FILES:
        path = os.path.join(sdk_dir, name)
        if not os.path.isfile(path):
            print("FAIL: %s missing" % name)
            failures.append(name)
            continue
        size = os.path.getsize(path)
        if size == 0:
            print("FAIL: %s is empty" % name)
            failures.append(name)
            continue
        print("OK: %s size=%d sha256=%s" % (name, size, sha256_of(path)))

    # Optional ROM image: reported, never required.
    rom_path = os.path.join(sdk_dir, OPTIONAL_ROM_HEX)
    if os.path.isfile(rom_path):
        print(
            "OK: %s size=%d sha256=%s (optional, supplied)"
            % (OPTIONAL_ROM_HEX, os.path.getsize(rom_path), sha256_of(rom_path))
        )
    else:
        print("NOTE: %s not supplied (optional)" % OPTIONAL_ROM_HEX)

    if failures:
        return fail("missing/empty files: %s" % ", ".join(failures))

    # Step 2: symbol inspection of the static library.
    nm_path = find_nm()
    if nm_path is None:
        return fail(
            "no nm tool found (tried CROSS_COMPILE/BLE_NM, "
            "riscv32-esp-elf-nm, riscv-none-embed-nm, "
            "riscv32-unknown-elf-nm, nm)"
        )
    print("INFO: nm=%s" % nm_path)
    lib_path = os.path.join(sdk_dir, "libwchble.a")
    try:
        proc = subprocess.run(
            [nm_path, "-g", "--defined-only", lib_path],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=60,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        return fail("nm failed to run: %s" % exc)
    if proc.returncode != 0:
        print(proc.stdout.strip())
        return fail("nm could not read libwchble.a (not a valid archive?)")
    defined = sorted(
        {
            line.split()[-1]
            for line in proc.stdout.splitlines()
            if line.split() and not line.rstrip().endswith(":")
        }
    )
    missing = [sym for sym in REQUIRED_SYMBOLS if sym not in defined]
    for sym in REQUIRED_SYMBOLS:
        declared = header_declares(sdk_dir, sym)
        if declared:
            print("INFO: %s declared in %s" % (sym, ", ".join(declared)))
        else:
            print("INFO: %s not named in supplied headers" % sym)
    if missing:
        print("FAIL: missing required symbols: %s" % ", ".join(missing))
        print("INFO: actual defined global symbols (%d):" % len(defined))
        for sym in defined:
            print("    %s" % sym)
        return fail(
            "libwchble.a does not export the required entry points; "
            "not guessing aliases"
        )
    print(
        "OK: required symbols present (%d defined total): %s"
        % (len(defined), ", ".join(REQUIRED_SYMBOLS))
    )

    # Step 3: architecture sanity, best effort.
    readelf_path = find_readelf(nm_path)
    if readelf_path is None:
        print("SKIP: no readelf found; ABI/arch check not performed")
    else:
        try:
            proc = subprocess.run(
                [readelf_path, "-h", lib_path],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=60,
            )
        except (OSError, subprocess.SubprocessError) as exc:
            return fail("readelf failed to run: %s" % exc)
        machines = sorted(set(re.findall(r"Machine:\s*(.+)", proc.stdout)))
        print("INFO: readelf=%s Machine=%s" % (readelf_path, "; ".join(machines) or "?"))
        if not any("RISC-V" in entry for entry in machines):
            print(proc.stdout.strip())
            return fail("libwchble.a is not a RISC-V archive (need rv32imac/ilp32)")

    print("PASS: BLE SDK package boundary verified: %s" % sdk_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
