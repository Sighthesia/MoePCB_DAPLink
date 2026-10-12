# Task 1 Report: WCH BLE dependency, license, and memory boundary

- Status: **Gate implemented; package BLOCKED (unsupplied).**
- Date: 2026-10-12
- Branch: `feat/moepcb-ble-wireless`
- Commit: `build(bluetooth): pin WCH BLE dependency boundary` (base)

## Files changed

- Created: `firmware/tools/check_ble_sdk.py` — SDK boundary checker.
  Exactly one argv (SDK dir); required files are non-empty and reported with
  size + SHA-256, while extra package files remain allowed. Symbol validation
  now derives an explicit contract from the supplied headers or a reviewed
  `ble_symbol_contract.txt` manifest; it reports header/manifest and actual
  archive sets and fails on mismatch without hard-coded aliases. Only a
  RISC-V cross-toolchain `nm` or explicitly supplied non-host `BLE_NM` is
  accepted. Every archive member must provide ELF32/RISC-V/rv32 and
  soft-float/ILP32-compatible ABI evidence through cross-toolchain `readelf`
  and `ar`; missing evidence is a failure, not SKIP. An optional but present
  empty `wchble_rom.hex` fails. Output remains deterministic.
- Created: `firmware/tools/BLE_SDK_LAYOUT.md` — dependency record.
  All package facts (revision/URL, license, flags, `bleConfig_t`,
  `MEM_BUF`, clock callback, IRQ names, ROM requirement, Flash/SRAM
  reservation, role link status) recorded as **TBD/BLOCKED**; no values
  guessed, no binaries copied.
- Modified: `firmware/Makefile` — added `BLE_SDK_DIR ?= ../vendor/wchble`
  (top, with non-interference comment) and `.PHONY: check-ble-sdk` +
  `check-ble-sdk` rule after `check-sdk`. No existing target lists
  `check-ble-sdk` or `BLE_SDK_DIR` (grep: only the 6 new lines match).
- Modified: `docs/superpowers/specs/2026-10-12-bluetooth-wireless-link-design.md`
  (§2) — gate-exists / package-still-BLOCKED note.
- Modified: `.specs/2026-10-12-bluetooth-wireless-link.md` — execution
  log entry; AC-01/AC-02 left unchecked.

## Commands and outputs (TDD evidence)

Fixtures in `/tmp/opencode` (not committed): real RISC-V archives built
with `riscv32-esp-elf-gcc/ar` (`rv32imac/ilp32`), good = all 4 symbols,
bad = 2 symbols, empty = zero-length lib.

| # | Command | Result |
|---|---|---|
| 1 | `python3 -m py_compile firmware/tools/check_ble_sdk.py` | OK |
| 2 | checker with zero arguments | exit 1; `expected exactly one SDK directory argument, got 0` |
| 3 | checker with absent directory | exit 1; `FAIL: SDK directory not found: /tmp/does-not-exist-ble-sdk` |
| 4 | complete temporary RISC-V fixture with `CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-` | exit 0; all four required files report size + SHA-256, all four required symbols found, `Machine=RISC-V`, `PASS` |
| 5 | incomplete temporary fixture | exit 1; reports `missing required symbols: LLE_IRQLibHandler, BB_IRQHandler` and the actual two-symbol list; no aliasing |
| 6 | zero-length `libwchble.a` fixture | exit 1; `FAIL: libwchble.a is empty` and `missing/empty files` |
| 7 | two runs for each fixture | byte-identical stdout and identical exit status; deterministic output confirmed |
| 8 | `make -C firmware -n check-ble-sdk` | expands exactly to `python3 tools/check_ble_sdk.py "../vendor/wchble"` |
| 9 | `make -C firmware check-ble-sdk` | expected blocked result: exit 2 because `../vendor/wchble` is not supplied |
| 10 | `make -C firmware check` | exit 2; blocked by missing `riscv-none-embed-gcc` on PATH |
| 11 | `make -C firmware usb-dap-native-runtime` | exit 2; blocked by missing `vendor/ch32v20x/EVT/EXAM/GPIO/GPIO_Toggle/User/system_ch32v20x.c` |
| 12 | `make -C firmware usb-dap-native-runtime-vcp` | exit 2; same missing pinned CH32 SDK source; no BLE SDK error is involved |
| 13 | `git diff --check` and `git diff --cached --check` | OK; no whitespace errors |

Self-review fix during testing: nm archive-member header lines
(`*.o:`) were parsed as symbols; parser now skips lines ending in `:`.
Re-verified: good fixture reports exactly 4 defined symbols.

## Reviewer-fix report (2026-10-12)

The four requested findings are fixed without supplying or downloading a real
WCH SDK. All tests below use temporary/local fixtures only; the package remains
**BLOCKED (unsupplied)**.

| Command / fixture | Result |
|---|---|
| `python3 -m py_compile firmware/tools/check_ble_sdk.py` | exit 0 |
| good RISC-V fixture with `CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-` | exit 0; documented/header set equals actual archive set; each member reports `ELF32`, `RISC-V`, `rv32...`, `soft-float ABI`; `PASS` |
| bad-symbol fixture with the same cross-toolchain | exit 1; `documented symbols missing from archive: BB_IRQHandler, LLE_IRQLibHandler`; contract mismatch reported |
| `BLE_NM=nm` on good fixture | exit 1; `host nm is not accepted` |
| present empty `wchble_rom.hex` fixture | exit 1; `wchble_rom.hex is empty` |
| good fixture plus unrelated extra file | exit 0; extra files allowed |
| manifest containing only `BLE_LibInit` against four header declarations | exit 0; subset contract accepted, header/archive extras reported informationally |
| manifest containing an undeclared symbol | exit 1; manifest/header contract mismatch |
| two good-fixture runs | byte-identical stdout; deterministic output |
| `make -C firmware check-ble-sdk` | exit 2; `../vendor/wchble` absent, so package remains correctly blocked |
| `git diff --check` and `python3 -m py_compile firmware/tools/check_ble_sdk.py` | OK |

## Self-review findings (diff)

- `git diff` contains only the 5 intended files; no fixture, binary, or
  third-party content enters the tree.
- Checker has no third-party imports (stdlib only), no network access.
- Design-doc edit is additive prose; `.specs` edit adds one log line and
  checks nothing new.
- Makefile edit preserves tabs, existing `.PHONY`, and all `check-sdk`
  order-only prerequisites byte-for-byte. `BLE_SDK_DIR` appears only in
  the new variable/comment and `check-ble-sdk` recipe; no existing build rule
  depends on the gate.
- The checker now requires the reviewed header/manifest contract to exactly
  match archive-defined global symbols; incomplete, duplicate, or ambiguous
  manifests fail. No aliases are invented.

## Concerns

1. `make check` / runtime builds cannot pass in this environment
   (no `vendor/ch32v20x`, no `riscv-none-embed-` on PATH) — Task 8 must
   re-run them where the SDK exists. The failures observed are
   pre-existing and independent of this change.
2. No verified WCH BLE package exists anywhere here, so AC-01/AC-02 stay
   unchecked and Task 3 remains blocked at integration by design.
3. Host `nm` is no longer accepted. A RISC-V cross-toolchain and mandatory
   per-member ABI evidence are required for PASS.
4. The exact WCH package revision, license, `bleConfig_t`, `MEM_BUF`, clock,
   ROM, Flash/SRAM reservations, and role-link results remain explicitly TBD;
   no BLE target or runtime claim is made until a local audited package is
   supplied.


## Reviewer-fix report round 2 (2026-10-12)

The second re-review findings are fixed. No real WCH SDK or third-party binary
was added; all checks use the existing local RISC-V fixtures and installed
RISC-V binutils.

| Exact command / fixture | Output / result |
|---|---|
| `python3 -m py_compile firmware/tools/check_ble_sdk.py && git diff --check` | exit 0; static checks passed |
| `CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf- python3 firmware/tools/check_ble_sdk.py /tmp/opencode/ble-sdk-fixtures-vwq_4m33/good` | exit 0; complete header contract equals archive symbols; member reports `ELF32`, `RISC-V`, `rv32...`, `soft-float ABI`; `PASS` |
| incomplete manifest containing only `BLE_LibInit` | exit 1; `must exactly match supplied header declarations`; manifest and header sets printed |
| duplicate manifest entry | exit 1; `duplicates symbol BLE_LibInit` |
| wrapper named `riscv32-esp-elf-nm` delegating to host `nm` | exit 1; `wrapper scripts are not accepted` |
| copied host `/usr/bin/nm` renamed `riscv32-esp-elf-nm` | exit 1; `binary lacks its RISC-V toolchain provenance marker riscv32-esp-elf` |
| explicit `BLE_NM`, `BLE_READELF`, `BLE_AR` pointing to installed RISC-V binutils | exit 0; `PASS` |
| present empty `wchble_rom.hex` | exit 1; `wchble_rom.hex is empty` |
| two complete-fixture runs | `DETERMINISTIC_OUTPUT=identical` |
| `make -C firmware check-ble-sdk` | exit 2; `../vendor/wchble` absent, so package remains **BLOCKED** |

Tool provenance now requires native ELF binaries whose names identify a RISC-V
triple, whose binary contains that triple marker, and whose binutils output
advertises the expected RISC-V target/architecture support. Host tools and
shell wrappers are rejected even when copied or placed under nonstandard paths.
The reviewed symbol contract now exactly matches both the supplied headers and
the archive-defined global symbols; incomplete, duplicate, or ambiguous
manifests fail.
