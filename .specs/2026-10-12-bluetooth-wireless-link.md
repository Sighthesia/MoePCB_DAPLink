# Spec Contract: Bluetooth UART Wireless MoEPCB Link

- **Created**: 2026-10-12
- **Status**: Research confirmed; implementation planning
- **Target Files/Modules**: `firmware/dap/`, `firmware/Makefile`, `firmware/Link.ld`, `firmware/tools/`, WCH BLE library package

## 1. Core Objective

Add an on-chip CH32V208 BLE driver to the MoEPCB firmware so that a BLE UART
endpoint is available to a phone/PC and two MoEPCB boards can exchange the same
defined wireless protocol without regressing CMSIS-DAP, USB CDC VCP, or LED
animation service.

## 2. Hard Constraints & Negative Rules (Non-negotiables)

- [ ] **C-01**: Do not claim a working BLE driver until the exact WCH BLE library package, API revision, role configuration, and memory/linker requirements are identified. Public references found: `T0n0T/ch32v20x_usb_mux_uart_ble` and `qiogn/CH32V208RBT6-env-monitor`; their binary/library versions must still be pinned before integration.
- [ ] **C-02**: Preserve the existing CMSIS-DAP/SWD service path and USB CDC VCP behavior.
- [ ] **C-03**: Do not silently share USART1 with USB VCP; the firmware must expose an explicit build-time or runtime ownership policy.
- [ ] **C-04**: Keep BLE transport/GATT callbacks separate from the MoEPCB packet protocol; BLE UART is a GATT service, not a physical UART/AT module.
- [ ] **C-05**: Do not infer wireless peer compatibility from a generic Bluetooth UART loopback; verify two-board pairing and packet exchange separately.

## 3. Atomized Acceptance Criteria (Checklist)

- [ ] **AC-01**: CH32V208WBU6 on-chip BLE, WCH BLE library revision, supported roles, and library license/distribution source are documented. Public reference implementations have been identified, but the library revision and license are not yet pinned.
- [ ] **AC-02**: BLE clock source, RF/antenna PCB requirements, MAC address source, flash/SRAM reservation, and linker placement are documented.
- [ ] **AC-03**: A BLE driver provides stack initialization, peripheral advertising, central scanning/connection where supported, bounded event/service processing, recovery, and observable link state.
- [ ] **AC-04**: A framed MoEPCB wireless protocol defines packet type, length, sequence/duplicate behavior, integrity check, and maximum payload.
- [ ] **AC-05**: Two boards can pair/connect and exchange a request plus response over Bluetooth.
- [ ] **AC-06**: Bluetooth serial traffic can be exercised from a host using a documented test tool or command sequence.
- [ ] **AC-07**: Build targets select wireless-enabled and existing non-wireless images without linking conflicting UART ownership code.
- [x] **AC-08**: Existing firmware checks/builds pass, and wireless-specific host tests cover framing/parser rejection and reconnect behavior. (Task 7 Python host tests pass; C host tests from Tasks 2-6 remain green. No BLE hardware build claimed.)
- [ ] **AC-09**: Hardware verification records RSSI/link status, packet success, malformed-frame handling, and recovery after peer power cycling.

## 4. Edge Cases & Boundary Conditions

- BLE library missing, incompatible with the pinned SDK, or requiring unavailable RF/clock support.
- Peer disconnects during a frame or power-cycles while packets are pending.
- UART RX ring overflow, packet length overflow, CRC failure, duplicate sequence, and partial frames.
- USB VCP and BLE must operate together without sharing USART1; BLE is independent of the VCP UART.
- A central peer is absent, rejects the service, or disconnects while a packet is pending.
- BLE stack callbacks/events must not block CMSIS-DAP, USB service, or LED animation.

## 5. Execution & Verification Log

- [x] Initial repository and UART/VCP architecture survey
- [x] Confirm target is the CH32V208WBU6 integrated BLE controller
- [x] Locate public WCH BLE library and role/API reference implementations
- [ ] Pin the WCH BLE library revision and distribution/license boundary
- [x] Task 1 build gate implemented and validated against local EVT WCH BLE V1.4 (`make check-ble-sdk`, `BLE_SDK_DIR`, `firmware/tools/BLE_SDK_LAYOUT.md`); runtime license/API acceptance remains open
- [x] Task 2 frame codec + consumed-count parser + sequence window, host-tested (Python 18 vectors + C harness)
- [x] Task 3 WCH adapter/event-queue boundary (`MOEPCB_BLE_WCH_INIT_BLOCKED`, fail-closed runtime targets); exact runtime init remains BLOCKED
- [x] Task 4 Peripheral profile/transport scaffolding + `test-moepcb-ble-profile`; radio binding BLOCKED
- [x] Task 5 Central peer/discovery scaffolding + `test-moepcb-ble-central`; radio binding BLOCKED
- [x] Task 6 wireless link (`moepcb_wireless_link`, bounded queues, consumed-drain, request/response/duplicate, `test-moepcb-wireless-link` incl. CENTRAL READY gate, `check-ble-link` callback gate, BLE-only runtime wiring); linkable/radio image BLOCKED
- [x] Task 7 host protocol tests, `moepcb_ble_console.py` (mock default, optional bleak explicit), `test_ble_reconnect.py` (36 tests, 1 skipped real-backend; no hardware PASS claims)
- [x] Task 8 host/static verification only (2026-10-14, BENCH_LOG entry): host tests and mock flows PASS; local WCH package gate and `ble-link-selftest` now PASS; runtime/radio ACs remain open
- [x] BLE linker/self-test boundary: `Link_ble.ld`, scheduler, startup, full WCH symbol pulls, map assertions, and freestanding `memcpy` link successfully; no runtime/radio claim
- [x] Peer-scan co-existence image built (`usb-dap-native-runtime-observe`, +20972 B flash / +84 B RAM vs VCP): Observer role rejected by the stack on hardware (`bleInvalidRange 0x18`, took advertising down with it), so scanning now runs through the Central role (master+slave, `profileRole=12`, vendor `CentPeri` pairing). Acceptance harness `firmware/tools/ble_observe_accept.py` + 42 offline cases (verdict layer and hardware orchestration with a fake probe/radio).
- [x] Peer-scan co-existence accepted on hardware (2026-10-18, 7/7 checks, two runs): the same image advertises, answers NUS, *and* keeps receiving peer advertisements; scan rate 46.0/s idle vs 47.7/s with a link up. Address order confirmed to be stack order (54/59 reversed matches, 0 in order; ad bytes identical to the host's `manufacturer_data` 3/3). `init_done_events` stayed 0, so discovery is opened by the one-shot fallback timer, which is therefore load-bearing. Not measured: SWD path (OpenOCD `cannot read IDR`, pyOCD `No ACK`), the ~1 s observed advertising interval against the 100 ms setting (cause unlocated), MTU still 23. See `docs/BENCH_LOG.md` 2026-10-18 last entry
- [ ] Write BLE runtime driver and role/GATT integration
- [ ] Implement and test MoEPCB wireless framing
- [ ] Build firmware and run host-side parser tests
- [ ] Perform two-board hardware verification
