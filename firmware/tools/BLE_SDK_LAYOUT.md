# WCH BLE SDK Package Layout (CH32V208)

Status: **BLOCKED — no verified SDK package supplied.** This document
records the dependency boundary and what the checker enforces. Every
field marked `TBD` must be filled from a locally supplied, audited
package that passes `make check-ble-sdk`. Nothing below may be guessed
from public repositories.

Reference: `openwch/E_Card` is reference material only. Do not download
or commit third-party binaries; a package counts as pinned only after
`firmware/tools/check_ble_sdk.py` passes on a local copy.

## Gate

```bash
python3 firmware/tools/check_ble_sdk.py "$BLE_SDK_DIR"
# or
make -C firmware check-ble-sdk          # default BLE_SDK_DIR=../vendor/wchble
make -C firmware check-ble-sdk BLE_SDK_DIR=/path/to/package
```

Required members (fixed names, non-empty, size + SHA-256 reported; extra package files are allowed):

| File | Purpose | State |
|---|---|---|
| `libwchble.a` | Precompiled WCH BLE stack static library | TBD — not supplied |
| `wchble.h` | Stack API / config declarations | TBD — not supplied |
| `wchble_rom.h` | ROM-symbol declarations | TBD — not supplied |
| `ble_task_scheduler.S` | TMOS scheduler glue assembled into the image | TBD — not supplied |
| `wchble_rom.hex` (optional) | ROM image, only if the library requires one | TBD — not supplied |

Binary contents are never copied into this document; only sizes and
hashes are recorded, by the checker output.

## Facts to pin once a package passes the checker

- Package revision / source URL: TBD
- License statement and redistribution terms: TBD (must allow the way
  the firmware links and ships the library; record the exact text)
- Compiler flags the library was built with: TBD (firmware builds
  `-march=rv32imac -mabi=ilp32`; the archive must match — the checker
  requires a RISC-V machine type via readelf)
- Symbol contract: function declarations in `wchble.h` / `wchble_rom.h`,
  or a reviewed `ble_symbol_contract.txt` manifest; the selected contract
  source must exactly match the archive-defined global symbol set. Incomplete,
  duplicate, or ambiguous manifests fail; no hard-coded aliases are accepted.
- Tool provenance: `BLE_NM`, `BLE_READELF`, and `BLE_AR` or `CROSS_COMPILE`
  must identify native RISC-V binutils binaries; wrappers, host tools, and
  copied host binaries are rejected before archive validation.
- Archive ABI evidence: every member must be ELF32 RISC-V, rv32, and
  soft-float/ILP32-compatible; the checker uses RISC-V `nm`, `readelf`, and `ar`.
- `bleConfig_t` fields used by init: TBD (record field names and the
  values the firmware passes)
- Required `MEM_BUF` size: TBD bytes (do not size the heap by guessing)
- Clock callback / RF clock requirements: TBD
- IRQ vector names the library handles: `BB_IRQHandler`,
  `LLE_IRQLibHandler` (confirm against the supplied headers; do not
  wire vectors until the package proves the names)
- ROM image requirement (`wchble_rom.hex` needed or not): TBD; if present,
  it must be non-empty
- Flash reservation: TBD bytes at TBD placement (no `Link.ld` change
  until the package states it; fixed-address requirements must also
  adjust startup and flash range, not the linker script alone)
- SRAM reservation: TBD bytes at TBD placement (same rule; the
  32 KB budget leaves no room for guessed regions)
- Roles linking successfully: Peripheral TBD / Central TBD / both TBD
  (each claimed only after its target links and its map file is
  reviewed)

## Non-goals of this gate

- The checker does not approve a license; a human reads the license
  text and records the verdict here.
- Passing the checker does not mean BLE runs; it means the package is
  complete enough for Task 3 (adapter) integration to begin.
- Ordinary targets (`usb-dap-native-runtime`,
  `usb-dap-native-runtime-vcp`, `check`) never read `BLE_SDK_DIR` and
  must build with the package absent.
