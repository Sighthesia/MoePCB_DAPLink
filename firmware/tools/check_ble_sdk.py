#!/usr/bin/env python3
"""Verify the external WCH BLE SDK package boundary.

The checker intentionally does not download or infer an SDK. It validates a
locally supplied package and keeps BLE integration blocked until the package
has a reviewed symbol contract and cross-toolchain evidence.

Usage:
    python3 tools/check_ble_sdk.py "$(BLE_SDK_DIR)"

The SDK directory must contain the required files below. Extra package files
and extra exported symbols are allowed. A PASS requires a RISC-V
cross-toolchain ``nm`` plus archive member evidence for ELF32, RISC-V, rv32,
and soft-float/ILP32-compatible ABI.
"""

import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile


REQUIRED_FILES = (
    "libwchble.a",
    "wchble.h",
    "wchble_rom.h",
    "ble_task_scheduler.S",
)
OPTIONAL_ROM_HEX = "wchble_rom.hex"
HEADER_FILES = ("wchble.h", "wchble_rom.h")
SYMBOL_MANIFEST = "ble_symbol_contract.txt"
IDENTIFIER_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
TYPE_NAMES = {
    "BOOL", "bStatus_t", "tmosEvents", "tmosTaskID", "tmosTimer",
    "tmosSnvId_t", "tmosSnvLen_t", "uint8_t", "uint16_t", "uint32_t",
    "int", "int8_t", "int16_t", "int32_t", "void",
}


def fail(message):
    print("FAIL: %s" % message)
    return 1


def resolve_tool(name):
    if os.path.sep in name:
        return name if os.path.isfile(name) and os.access(name, os.X_OK) else None
    return shutil.which(name)


RISCV_TRIPLE_RE = re.compile(r"^riscv(?:32|64)?-[A-Za-z0-9][A-Za-z0-9._-]*$")


def toolchain_triple(path, tool_name):
    basename = os.path.basename(path or "")
    suffix = "-" + tool_name
    if not basename.endswith(suffix):
        return None
    triple = basename[: -len(suffix)]
    return triple if RISCV_TRIPLE_RE.fullmatch(triple) else None


def read_tool_bytes(path):
    try:
        with open(path, "rb") as handle:
            return handle.read()
    except OSError as exc:
        raise RuntimeError("cannot inspect tool %s: %s" % (path, exc)) from exc


def run_tool_probe(path, args):
    try:
        return subprocess.run(
            [path] + args,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        raise RuntimeError("tool probe failed: %s" % exc) from exc


def validate_tool(path, tool_name):
    if path is None:
        raise RuntimeError("%s tool is not available" % tool_name)
    if not os.path.isfile(path) or not os.access(path, os.X_OK):
        raise RuntimeError("%s rejected: missing or not executable" % path)
    raw = read_tool_bytes(path)
    if raw.startswith(b"#!"):
        raise RuntimeError("%s rejected: wrapper scripts are not accepted" % path)
    if not raw.startswith(b"\x7fELF"):
        raise RuntimeError("%s rejected: tool must be a native ELF binary" % path)
    triple = toolchain_triple(path, tool_name)
    if triple is None:
        raise RuntimeError(
            "%s rejected: basename must identify a RISC-V toolchain %s" % (path, tool_name)
        )
    if triple.encode("ascii") not in raw:
        raise RuntimeError(
            "%s rejected: binary lacks its RISC-V toolchain provenance marker %s"
            % (path, triple)
        )
    version = run_tool_probe(path, ["--version"])
    if version.returncode != 0 or not re.search(r"GNU %s\b" % tool_name, version.stdout):
        raise RuntimeError("%s rejected: not GNU binutils output" % path)
    help_output = run_tool_probe(path, ["--help"]).stdout.lower()
    if tool_name in ("nm", "ar") and "elf32-littleriscv" not in help_output:
        raise RuntimeError("%s rejected: output does not advertise RISC-V targets" % path)
    if tool_name == "readelf" and "arch-specific" not in help_output:
        raise RuntimeError("%s rejected: output lacks architecture inspection support" % path)
    return path


def cross_compile_prefix():
    prefix = os.environ.get("CROSS_COMPILE")
    if not prefix:
        return None
    basename = os.path.basename(prefix.rstrip(os.path.sep))
    if not basename.endswith("-"):
        raise RuntimeError("CROSS_COMPILE must end in '-' and identify a RISC-V toolchain")
    triple = basename[:-1]
    if not RISCV_TRIPLE_RE.fullmatch(triple):
        raise RuntimeError("CROSS_COMPILE must identify a RISC-V toolchain: %s" % prefix)
    return prefix


def find_nm():
    override = os.environ.get("BLE_NM")
    if override:
        return validate_tool(resolve_tool(override), "nm")
    prefix = cross_compile_prefix()
    if prefix:
        return validate_tool(resolve_tool(prefix + "nm"), "nm")
    raise RuntimeError("set explicit BLE_NM or CROSS_COMPILE for a RISC-V nm tool")


def find_companion(nm_path, tool_name):
    override = os.environ.get("BLE_%s" % tool_name.upper())
    if override:
        return validate_tool(resolve_tool(override), tool_name)
    prefix = cross_compile_prefix()
    if prefix:
        return validate_tool(resolve_tool(prefix + tool_name), tool_name)
    raise RuntimeError(
        "set explicit BLE_%s or CROSS_COMPILE for a RISC-V %s tool"
        % (tool_name.upper(), tool_name)
    )


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def strip_c_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", " ", text)


def header_symbols(sdk_dir):
    """Return ordinary function declarations from the supplied headers."""
    declaration = re.compile(
        r"(?:^|[;{}])\s*(?:extern\s+)?"
        r"(?:[A-Za-z_][A-Za-z0-9_]*\s+)+"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{}]*\)\s*;",
        re.MULTILINE,
    )
    symbols = set()
    for name in HEADER_FILES:
        path = os.path.join(sdk_dir, name)
        with open(path, "r", errors="replace") as handle:
            text = strip_c_comments(handle.read())
        text = re.sub(r"^\s*#.*$", "", text, flags=re.MULTILINE)
        symbols.update(
            match.group(1)
            for match in declaration.finditer(text)
            if match.group(1) not in TYPE_NAMES
        )
    return sorted(symbols)


def manifest_symbols(path):
    symbols = []
    seen = set()
    with open(path, "r", errors="replace") as handle:
        for line_number, raw_line in enumerate(handle, 1):
            line = raw_line.split("#", 1)[0].strip()
            if not line:
                continue
            if line.lower().startswith("required:"):
                line = line.split(":", 1)[1].strip()
            if not IDENTIFIER_RE.fullmatch(line):
                raise ValueError(
                    "%s:%d must contain one C symbol name per line"
                    % (path, line_number)
                )
            if line in seen:
                raise ValueError("%s:%d duplicates symbol %s" % (path, line_number, line))
            seen.add(line)
            symbols.append(line)
    return sorted(symbols)


def contract_path(sdk_dir):
    override = os.environ.get("BLE_SYMBOL_CONTRACT")
    return override if override else os.path.join(sdk_dir, SYMBOL_MANIFEST)


def reviewed_symbol_contract(sdk_dir):
    manifest_path = contract_path(sdk_dir)
    header_documented = header_symbols(sdk_dir)
    if os.path.isfile(manifest_path):
        symbols = manifest_symbols(manifest_path)
        if not symbols:
            raise ValueError("%s is empty; cannot establish a symbol contract" % SYMBOL_MANIFEST)
        return symbols, "manifest:%s" % manifest_path
    symbols = header_documented
    if not symbols:
        raise ValueError(
            "supplied headers document no function symbols and %s is absent; "
            "cannot establish an explicit reviewed symbol contract" % SYMBOL_MANIFEST
        )
    return symbols, "headers:%s" % ",".join(HEADER_FILES)


def nm_defined_symbols(nm_path, lib_path):
    try:
        proc = subprocess.run(
            [nm_path, "-g", "--defined-only", lib_path],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=60,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        raise RuntimeError("nm failed to run: %s" % exc) from exc
    if proc.returncode != 0:
        print(proc.stdout.strip())
        raise RuntimeError("nm could not read libwchble.a (not a valid archive?)")
    return sorted(
        {
            line.split()[-1]
            for line in proc.stdout.splitlines()
            if line.split() and not line.rstrip().endswith(":")
        }
    )


def verify_archive_abi(nm_path, lib_path):
    readelf_path = find_companion(nm_path, "readelf")
    ar_path = find_companion(nm_path, "ar")
    if readelf_path is None:
        raise RuntimeError("no RISC-V readelf found; architecture/ABI evidence is mandatory")
    if ar_path is None:
        raise RuntimeError("no RISC-V ar found; archive members cannot be inspected")
    print("INFO: readelf=%s" % readelf_path)
    print("INFO: ar=%s" % ar_path)

    archive = subprocess.run(
        [ar_path, "t", lib_path],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=60,
        check=False,
    )
    if archive.returncode != 0:
        print(archive.stdout.strip())
        raise RuntimeError("ar could not list libwchble.a")
    members = [
        line.strip()
        for line in archive.stdout.splitlines()
        if line.strip() and not line.strip().startswith(("/", "__.SYMDEF"))
    ]
    if not members:
        raise RuntimeError("libwchble.a contains no inspectable archive members")

    with tempfile.TemporaryDirectory(prefix="check-ble-sdk-") as temp_dir:
        for index, member in enumerate(members):
            extracted = os.path.join(temp_dir, "member-%04d.o" % index)
            with open(extracted, "wb") as output:
                proc = subprocess.run(
                    [ar_path, "p", lib_path, member],
                    stdout=output,
                    stderr=subprocess.PIPE,
                    timeout=60,
                    check=False,
                )
            if proc.returncode != 0:
                raise RuntimeError("ar failed to extract archive member %s" % member)

            header = subprocess.run(
                [readelf_path, "-h", extracted],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=60,
                check=False,
            )
            attrs = subprocess.run(
                [readelf_path, "-A", extracted],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=60,
                check=False,
            )
            if header.returncode != 0:
                print(header.stdout.strip())
                raise RuntimeError("archive member %s is not an ELF object" % member)

            class_match = re.search(r"Class:\s+ELF(\d+)", header.stdout)
            machine_match = re.search(r"Machine:\s*(.+)", header.stdout)
            flags_match = re.search(r"Flags:\s*(.+)", header.stdout)
            arch_match = re.search(r'Tag_RISCV_arch:\s*"([^"]+)"', attrs.stdout)
            elf_class = class_match.group(1) if class_match else "?"
            machine = machine_match.group(1).strip() if machine_match else "?"
            flags = flags_match.group(1).strip() if flags_match else "?"
            arch = arch_match.group(1) if arch_match else "?"
            soft_float = "soft-float ABI" in flags
            print(
                "INFO: member=%s Class=ELF%s Machine=%s Arch=%s Flags=%s ABI=%s"
                % (
                    member,
                    elf_class,
                    machine,
                    arch,
                    flags,
                    "ILP32-compatible soft-float" if soft_float else "?",
                )
            )
            if elf_class != "32":
                raise RuntimeError("archive member %s is not ELF32" % member)
            if "RISC-V" not in machine:
                raise RuntimeError("archive member %s is not RISC-V" % member)
            if arch == "?":
                # The EVT V1.4 archive omits Tag_RISCV_arch from its older
                # ELF attributes. ELF32 plus Machine=RISC-V is still direct
                # rv32 evidence; keep the stricter tag check when available.
                print("NOTE: member=%s has no Tag_RISCV_arch; ELF32 RISC-V implies rv32" % member)
            elif not arch.lower().startswith("rv32"):
                raise RuntimeError("archive member %s lacks rv32 architecture evidence" % member)
            if not soft_float:
                raise RuntimeError(
                    "archive member %s lacks ILP32-compatible soft-float ABI evidence" % member
                )
    print("OK: architecture/ABI evidence verified for %d archive members" % len(members))


def main(argv):
    if len(argv) != 2:
        print("usage: check_ble_sdk.py <ble-sdk-dir>")
        return fail("expected exactly one SDK directory argument, got %d" % (len(argv) - 1))
    sdk_dir = argv[1]
    if not os.path.isdir(sdk_dir):
        return fail("SDK directory not found: %s" % sdk_dir)

    failures = []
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

    rom_path = os.path.join(sdk_dir, OPTIONAL_ROM_HEX)
    if os.path.isfile(rom_path):
        rom_size = os.path.getsize(rom_path)
        if rom_size == 0:
            print("FAIL: %s is empty" % OPTIONAL_ROM_HEX)
            failures.append(OPTIONAL_ROM_HEX)
        else:
            print(
                "OK: %s size=%d sha256=%s (optional, supplied)"
                % (OPTIONAL_ROM_HEX, rom_size, sha256_of(rom_path))
            )
    else:
        print("NOTE: %s not supplied (optional)" % OPTIONAL_ROM_HEX)

    if failures:
        return fail("missing/empty files: %s" % ", ".join(failures))

    try:
        nm_path = find_nm()
    except RuntimeError as exc:
        return fail(str(exc))
    print("INFO: nm=%s" % nm_path)
    lib_path = os.path.join(sdk_dir, "libwchble.a")
    try:
        defined = nm_defined_symbols(nm_path, lib_path)
        documented, contract_source = reviewed_symbol_contract(sdk_dir)
        header_documented = header_symbols(sdk_dir)
    except (OSError, ValueError, RuntimeError) as exc:
        return fail(str(exc))

    print("INFO: symbol contract source=%s" % contract_source)
    print(
        "INFO: header-declared symbols (%d): %s"
        % (len(header_documented), ", ".join(header_documented) or "<none>")
    )
    print(
        "INFO: documented contract symbols (%d): %s"
        % (len(documented), ", ".join(documented))
    )
    print(
        "INFO: actual defined global symbols (%d): %s"
        % (len(defined), ", ".join(defined) or "<none>")
    )
    missing = sorted(set(documented) - set(defined))
    if missing:
        print("FAIL: documented symbols missing from archive: %s" % ", ".join(missing))
        return fail("required symbol contract is not present in libwchble.a")
    print("OK: required symbol contract is present in libwchble.a")

    try:
        verify_archive_abi(nm_path, lib_path)
    except (OSError, subprocess.SubprocessError, RuntimeError) as exc:
        return fail(str(exc))

    print("PASS: BLE SDK package boundary verified: %s" % sdk_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
