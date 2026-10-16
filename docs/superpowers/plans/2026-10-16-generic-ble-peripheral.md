# Generic BLE Peripheral Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the CH32V208 firmware build a discoverable generic BLE Peripheral using the WCH V1.4 on-chip BLE stack, while preserving ordinary CMSIS-DAP, USB VCP, and LED images.

**Architecture:** Reuse the existing `feat/moepcb-ble-wireless` implementation boundary. The BLE-only image owns WCH stack initialization, TMOS servicing, GATT registration, advertising, and BB/LLE interrupt bridges. Project-owned profile/transport/frame code remains separate from stack callbacks, and Cirno external PA control is restricted to a USB-free diagnostic image because PA11/PA12 overlap USB D-/D+.

**Tech Stack:** CH32V208 D8W, RISC-V GCC `rv32imac/ilp32`, WCH CH32V20x BLE V1.4 `libwchble.a`, TMOS, GATT/NUS-compatible 128-bit UUIDs, existing C host tests, Make.

## Global Constraints

- Use the fixed CH32V SDK revision `baef0054588f4826548429ff4e7a9257d752ef2f`.
- BLE targets use the local WCH package at `vendor/ch32v20x/EVT/EXAM/BLE/LIB` unless an explicit package path is supplied.
- Ordinary targets must not read the BLE package or link `Link_ble.ld`.
- Do not claim radio discovery until a phone or computer scan record exists.
- External PA control is BLE-only on Cirno because PA11/PA12 are also USB D-/D+.

### Task 1: Integrate Existing BLE Implementation

**Files:**
- Merge: `feat/moepcb-ble-wireless` into `cirno`
- Review: `firmware/Makefile`, `firmware/Link_ble.ld`, `firmware/dap/moepcb_ble_wch_runtime.c`, `firmware/dap/usb_dap_native_runtime_main.c`
- Preserve: untracked user firmware directory `固件/`

**Interfaces:**
- Produces BLE targets `ble-link-selftest`, `usb-dap-native-runtime-ble-peripheral`, `ble-peripheral-pa-test`, and `ble-pa-gpio-test`.

- [ ] Merge the descendant feature branch without overwriting the untracked `固件/` directory.
- [ ] Confirm the feature branch contains the WCH package gate, BLE linker boundary, Peripheral GATT profile, and host tests.
- [ ] Commit the integration with `feat(bluetooth): integrate generic peripheral implementation`.

### Task 2: Correct SDK Path and Low-Level IRQ Boundary

**Files:**
- Modify: `firmware/Makefile`
- Modify: `firmware/dap/moepcb_ble_irq.c`
- Modify: `firmware/tools/BLE_SDK_LAYOUT.md`

**Interfaces:**
- `BLE_SDK_DIR` defaults to the repository-local WCH V1.4 package.
- `BB_IRQHandler()` forwards to `BB_IRQLibHandler()`.
- `LLE_IRQHandler()` forwards to `LLE_IRQLibHandler()`.

- [ ] Set the default BLE SDK path to `../vendor/ch32v20x/EVT/EXAM/BLE/LIB` while retaining command-line override support.
- [ ] Add the strong LLE interrupt bridge beside the existing BB bridge, using the exact WCH header symbol.
- [ ] Run `make -C firmware check-ble-sdk BLE_SDK_DIR=../vendor/ch32v20x/EVT/EXAM/BLE/LIB`.
- [ ] Commit with `fix(bluetooth): bind local WCH BLE package and LLE IRQ`.

### Task 3: Build and Static Verification

**Files:**
- Verify: `firmware/dap/moepcb_ble_wch_runtime.c`, `firmware/dap/moepcb_ble_profile.c`, `firmware/dap/moepcb_ble_transport.c`, `firmware/dap/moepcb_ble_central.c`
- Verify: `firmware/tools/test_*.c`, `firmware/tools/test_*.py`

- [ ] Run `make -C firmware check`.
- [ ] Run `make -C firmware check-ble-link`.
- [ ] Run `make -C firmware test-moepcb-link test-moepcb-ble-profile test-moepcb-ble-central test-moepcb-wireless-link`.
- [ ] Build `ble-link-selftest` with the local WCH package and inspect its map/ELF symbols for BLE memory bounds and both IRQ bridges.
- [ ] Build the ordinary runtime and VCP runtime targets and verify their dry-run/source lists do not include BLE files.
- [ ] Commit verification-only documentation or fixes with a conventional message.

### Task 4: Build Discoverable Peripheral and PA Diagnostic Images

**Files:**
- Verify: `firmware/dap/usb_dap_native_runtime_main.c`
- Verify: `firmware/dap/moepcb_ble_wch_runtime.c`
- Verify: `firmware/dap/moepcb_ble_profile.c`

- [ ] Build `usb-dap-native-runtime-ble-peripheral` and verify the image contains the advertised name/service UUID and both strong BLE IRQ symbols.
- [ ] Build `ble-peripheral-pa-test` and verify USB source files are absent from its link inputs.
- [ ] Build `ble-pa-gpio-test` as the physical PA11/PA12 control-line positive control.
- [ ] Record image hashes and the current hardware-verification boundary in `docs/BENCH_LOG.md` without claiming discovery.
- [ ] Commit with `build(bluetooth): produce discoverable peripheral images`.

### Task 5: Hardware Discovery Acceptance

**Files:**
- Update: `docs/BENCH_LOG.md`
- Update: `firmware/tools/BLE_WIRELESS.md`

- [ ] Flash the BLE Peripheral image only after verifying the board can enter ISP and the image hash is recorded.
- [ ] Scan for at least 30 seconds with a computer or phone using a standard BLE scanner.
- [ ] Record the advertised `MoEPCB-XXXX` name and/or NUS-compatible service UUID, or record the precise blocker.
- [ ] Do not mark AC-09 complete without scan evidence.
- [ ] Commit the evidence with `test(bluetooth): record peripheral discovery result`.
