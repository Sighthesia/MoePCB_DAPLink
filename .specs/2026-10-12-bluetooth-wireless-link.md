# Spec Contract: Bluetooth UART Wireless MoEPCB Link

- **Created**: 2026-10-12
- **Status**: Blocked on Bluetooth module and link protocol selection
- **Target Files/Modules**: `firmware/dap/`, `firmware/Makefile`, `firmware/tools/`, wireless module hardware/pin configuration

## 1. Core Objective

Add an external Bluetooth UART driver to the CH32V208 MoEPCB firmware so that a
Bluetooth serial endpoint is available and two MoEPCB boards can exchange a
defined wireless protocol without regressing CMSIS-DAP, USB CDC VCP, or LED
animation service.

## 2. Hard Constraints & Negative Rules (Non-negotiables)

- [ ] **C-01**: Do not claim a working Bluetooth driver until the exact module/chip, UART wiring, voltage level, and host role are identified.
- [ ] **C-02**: Preserve the existing CMSIS-DAP/SWD service path and USB CDC VCP behavior.
- [ ] **C-03**: Do not silently share USART1 with USB VCP; the firmware must expose an explicit build-time or runtime ownership policy.
- [ ] **C-04**: Keep wireless framing separate from raw UART transport so module-specific AT/configuration code is isolated from the MoEPCB packet protocol.
- [ ] **C-05**: Do not infer wireless peer compatibility from a generic Bluetooth UART loopback; verify two-board pairing and packet exchange separately.

## 3. Atomized Acceptance Criteria (Checklist)

- [ ] **AC-01**: Exact Bluetooth module/chip and supported operating mode are documented.
- [ ] **AC-02**: UART pins, baud/frame format, reset/enable/status pins, and 3.3 V electrical compatibility are documented.
- [ ] **AC-03**: A module driver provides initialization, data-mode entry, bounded TX/RX service, reset/error recovery, and observable link state.
- [ ] **AC-04**: A framed MoEPCB wireless protocol defines packet type, length, sequence/duplicate behavior, integrity check, and maximum payload.
- [ ] **AC-05**: Two boards can pair/connect and exchange a request plus response over Bluetooth.
- [ ] **AC-06**: Bluetooth serial traffic can be exercised from a host using a documented test tool or command sequence.
- [ ] **AC-07**: Build targets select wireless-enabled and existing non-wireless images without linking conflicting UART ownership code.
- [ ] **AC-08**: Existing firmware checks/builds pass, and wireless-specific host tests cover framing/parser rejection and reconnect behavior.
- [ ] **AC-09**: Hardware verification records RSSI/link status, packet success, malformed-frame handling, and recovery after peer power cycling.

## 4. Edge Cases & Boundary Conditions

- Bluetooth module absent, held in reset, or stuck in AT mode.
- Peer disconnects during a frame or power-cycles while packets are pending.
- UART RX ring overflow, packet length overflow, CRC failure, duplicate sequence, and partial frames.
- USB VCP and Bluetooth both requested when only one physical UART is available.
- Host changes the serial baud rate while the module is in data mode.
- Module reset during a CMSIS-DAP session must not block the main loop or stop LED animation.

## 5. Execution & Verification Log

- [x] Initial repository and UART/VCP architecture survey
- [ ] Confirm module, wiring, topology, and protocol requirements
- [ ] Write module-specific driver and build integration
- [ ] Implement and test MoEPCB wireless framing
- [ ] Build firmware and run host-side parser tests
- [ ] Perform two-board hardware verification
