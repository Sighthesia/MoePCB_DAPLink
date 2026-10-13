# MoEPCB BLE wireless link

## Current status

Task 3 adds the project-owned BLE configuration and scheduling boundary, but
the WCH BLE package is still **BLOCKED / not supplied**.  This repository does
not contain `../vendor/wchble`, a verified `bleConfig_t` contract, the required
memory reservations, or the package-owned scheduler assembly.  No WCH API calls
are guessed and no linkable BLE firmware image is claimed.

The package gate is:

```bash
make -C firmware check-ble-sdk BLE_SDK_DIR=/path/to/wchble
```

The expected package layout and evidence requirements are documented in
`firmware/tools/BLE_SDK_LAYOUT.md`.

## Task 3 boundary

`firmware/dap/moepcb_ble_config.h` is the single project-owned configuration
point for role selection, connection count, bounded event queue sizing, service
budget, retry backoff, and the approved NUS UUID strings.  It intentionally does
not define a BLE heap size, RTC/32 kHz source, HSE calibration fields, IRQ
numbers, or WCH structure layout.

`firmware/dap/moepcb_ble_wch.h/.c` provides:

- the required lifecycle/state/error/generation interface;
- a fixed-size, bounded event record and single-producer/single-consumer queue;
- queue overflow accounting with newest-event drop behavior;
- a cooperative service budget so callbacks run outside interrupt context;
- non-blocking initialization failure with bounded retry attempts.

Until the SDK is reviewed, `MoEPCB_BleWchInit()` returns
`MOEPCB_BLE_WCH_INIT_BLOCKED`, enters `MOEPCB_BLE_ERROR`, and does not stall the
USB DAP/LED loop.

## BLE-only build guards

The following target names exist as fail-closed boundaries:

```text
ble-link-selftest
usb-dap-native-runtime-ble-peripheral
usb-dap-native-runtime-ble-central
```

They first run `check-ble-sdk`. They then require the uncreated
`firmware/Link_ble.ld` boundary and report BLOCKED because Task 1 did not
confirm the WCH memory map or exact initialization API. The dormant Makefile
rules record the intended BLE-only flags (`-I$(BLE_SDK_DIR)`,
`-L$(BLE_SDK_DIR)`, `-lwchble`, the package scheduler source, and the BLE linker
script) without exposing them to ordinary runtime or VCP targets.

Do not create `Link_ble.ld`, copy a scheduler, or add WCH initialization calls
until the supplied package documents the required Flash/SRAM reservations,
stack/heap bounds, clock source, MAC primitive, CRC/IRQ symbols, and ABI.

## Next unblock

1. Supply an audited CH32V208/D8W WCH BLE package locally.
2. Run `check-ble-sdk` with the matching RISC-V toolchain.
3. Record exact headers, symbols, scheduler ownership, memory layout, and
   license facts in `BLE_SDK_LAYOUT.md`.
4. Implement and review the guarded WCH adapter before enabling any BLE image.
5. Create `Link_ble.ld` only after the measured map is confirmed, then inspect
   the self-test map for `.data` alignment, BLE heap bounds, stack bounds, and
   total Flash/RAM usage.

Ordinary `usb-dap-native-runtime` and
`usb-dap-native-runtime-vcp` targets remain independent of this boundary;
USART1/PA9/PA10 ownership is unchanged.
