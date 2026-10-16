# Spec Contract: Generic BLE Peripheral Discovery

- **Created**: 2026-10-16
- **Status**: In Progress
- **Target Files/Modules**: `firmware/Makefile`, `firmware/Link_ble.ld`, `firmware/dap/moepcb_ble_*`, `firmware/dap/usb_dap_native_runtime_main.c`, `firmware/tools/BLE_*`, `docs/BENCH_LOG.md`

## 1. Core Objective

Build a CH32V208 on-chip BLE Peripheral image that can be discovered by standard phone and computer BLE scanners, while keeping the existing CMSIS-DAP, USB CDC, and LED runtime paths separate and buildable.

## 2. Hard Constraints & Negative Rules (Non-negotiables)

- [x] **C-01**: Use the WCH CH32V20x BLE V1.4 package and its documented API; do not invent stack symbols or memory placement.
- [ ] **C-02**: Ordinary CMSIS-DAP and USB VCP images must not depend on the BLE package or BLE linker script.
- [ ] **C-03**: BLE callbacks and radio IRQ handlers must not call blocking USB, DAP, ADC, or LED service functions.
- [ ] **C-04**: Preserve the existing USB/DAP/LED runtime targets and their current source ownership.
- [ ] **C-05**: Do not claim BLE hardware discovery or connection success without a scan/connection record; a successful build is not radio acceptance.
- [x] **C-06**: Cirno external PA/LNA control on PA11/PA12 conflicts with USB D-/D+; external PA control must remain in a BLE-only image unless hardware routing is changed.

## 3. Atomized Acceptance Criteria (Checklist)

- [x] **AC-01**: The BLE SDK checker passes against the local WCH V1.4 package using the configured RISC-V toolchain.
- [x] **AC-02**: A BLE Peripheral target links with the WCH library, BLE scheduler, application linker boundary, and WCH BB/LLE interrupt bridges.
- [x] **AC-03**: The Peripheral target initializes BLE memory, MAC address, clock/timer, CRC, BLE IRQs, GATT services, and advertising without blocking the main loop.
- [x] **AC-04**: Advertising contains a discoverable project identity and a stable device name derived from the CH32V208 unique ID.
- [x] **AC-05**: The GATT database exposes a discoverable UART-like service with RX write/write-without-response and TX notify characteristics.
- [x] **AC-06**: Host-side profile, transport, frame, central-state, and wireless-link tests pass.
- [x] **AC-07**: Existing `make check`, ordinary runtime, and VCP runtime build paths remain independent of BLE sources.
- [x] **AC-08**: A BLE-only external-PA diagnostic image builds without USB sources and binds `BLE_PAControlInit`/`BLE_RegInit` only in that image.
- [ ] **AC-09**: Hardware scan evidence from a phone or computer records the advertised name and/or service UUID; current 45-second host scan found neither and remains a failed/unresolved radio acceptance.

## 4. Edge Cases & Boundary Conditions

- Missing or incompatible BLE package must fail the BLE target clearly and must not break ordinary targets.
- BLE stack initialization failure must return to the cooperative service path rather than hang the USB/DAP loop.
- Disconnect must reset transport state and schedule bounded re-advertising.
- MTU changes must update the ATT payload limit; the implementation must not assume a fixed 20-byte payload.
- Stale connection handles and duplicate connection events must not inject data into the active transport.
- USB and external PA GPIO ownership must never be enabled together on the Cirno hardware.

## 5. Execution & Verification Log

- [x] Requirements anchored
- [x] Existing BLE implementation integrated
- [x] IRQ/SDK/build boundary corrected
- [x] Host tests completed
- [x] Host tests and ordinary build checks pass
- [x] BLE-only image build verified
- [x] Hardware flash, verify, reset, USB enumeration, and negative BLE scan result recorded
- [ ] Hardware BLE discovery evidence recorded
