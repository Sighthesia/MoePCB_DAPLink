# MoEPCB BLE wireless link

## Current status

The project-owned BLE boundary is now paired with a WCH V1.4 Peripheral
runtime adapter. The local CH32V20x EVT package passes the minimum symbol and
ELF/ABI checks. The Peripheral image links BLE initialization, TMOS servicing,
GATT registration, advertising setup, and the BB/LLE interrupt boundary.
Discovery, connection, NUS RX/TX, duplicate handling and reconnect passed on
hardware on 2026-10-18 (see `docs/BENCH_LOG.md`).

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

The BLE-only runtime calls the reviewed WCH V1.4 adapter. Initialization
failure remains non-blocking: it enters `MOEPCB_BLE_ERROR` and leaves the USB
DAP/LED loop serviceable.

## BLE-only build guards

The following target names exist as BLE-only boundaries:

```text
ble-link-selftest
usb-dap-native-runtime-ble-peripheral
usb-dap-native-runtime-ble-central
```

They first run `check-ble-sdk`. `ble-link-selftest` links the project boundary
against the supplied WCH V1.4 archive and `Link_ble.ld`. The Peripheral target
also links the USB+DAP runtime with the WCH adapter and GATT role binding;
the Central target remains a separate discovery-validation path. The Makefile keeps all
BLE-only flags (`-I$(BLE_SDK_DIR)`,
`-L$(BLE_SDK_DIR)`, `-lwchble`, the package scheduler source, and the BLE linker
script) out of ordinary runtime or VCP targets.

The current self-test linker boundary reserves application Flash below
`0x00040000` and application RAM at `0x20004000`, leaving the WCH V1.4 ROM
regions at `0x00040000` and `0x20000000..0x20003FFF` untouched. This is a
link-time boundary check, not proof that the final runtime heap and clock
configuration are correct.

## Next unblock

1. Supply an audited CH32V208/D8W WCH BLE package locally.
2. Run `check-ble-sdk` with the matching RISC-V toolchain.
3. Record exact headers, symbols, scheduler ownership, memory layout, and
   license facts in `BLE_SDK_LAYOUT.md`.
4. Implement and review the guarded WCH adapter before enabling any BLE image.
5. Inspect the self-test map for `.data` alignment, BLE heap bounds, stack
   bounds, and total Flash/RAM usage before implementing runtime initialization.

Ordinary `usb-dap-native-runtime` and
`usb-dap-native-runtime-vcp` targets remain independent of this boundary;
USART1/PA9/PA10 ownership is unchanged.

## Task 4 boundary (Peripheral GATT UART runtime; hardware acceptance passed 2026-10-18)

Task 4 keeps the profile/transport API project-owned while the BLE-only WCH
runtime binding performs GATT registration, advertising start/stop, and the
radio notify handoff. The Peripheral image links and contains the stable
`MoEPCB-XXXX` identity plus the NUS-compatible service UUID; phone/computer
discovery, connection and NUS RX/TX passed with a host GATT client on
2026-10-18 (`docs/BENCH_LOG.md`).

### UUID decision (brief Step 1)

NUS-compatible 128-bit UUIDs (`6E400001/2/3-B5A3-F393-E0A9-E50E24DCCA9E`,
design section 3.2) are kept from `moepcb_ble_config.h` for host-tool
compatibility. The `FFF0/FFF1` service from `qiogn` was considered and
rejected: it is a telemetry profile, not a UART contract, and reusing it
would mislead host tools about RX-write/TX-notify semantics. If the
supplied WCH package makes NUS impractical, a documented 128-bit custom
UUID plus a design/spec update is required before coding.

### Advertising (brief Step 2, project-owned data only)

- `MoEPCB_BleProfileDeviceName()` derives `MoEPCB-XXXX` from the last two
  unique-ID bytes (uppercase hex, zero-padded when the UID is short).
- `MoEPCB_BleProfileBuildAdvData()` emits Flags + Complete List of
  128-bit Service UUIDs (NUS) + Shortened Local Name (`MoEPCB`): 29 of 31
  legacy-advertising bytes. The full `MoEPCB-XXXX` name does not fit next
  to a 128-bit UUID, so scanners must filter on the service UUID, never
  on the name alone.
- `MoEPCB_BleProfileBuildScanRespData()` carries the Complete Local Name
  in the scan response.
- `MoEPCB_BleProfileGattTable()` describes the intended table (one
  service, RX = Write/Write-Without-Response, TX = Notify, one
  connection) as pure data; registration is SDK-bound.
- `MoEPCB_BleProfileInit()` stores the RX consumer and returns
  `MOEPCB_BLE_PROFILE_BLOCKED (-2)`; `MoEPCB_BleProfileOnDisconnect()`
  records disconnects and arms the re-advertising retry gate
  (`MoEPCB_BleProfileAdvRetryArm/Tick/Ready/Remaining`), which consumes
  `MOEPCB_BLE_ADV_RETRY_DELAY_CALLS` as a testable countdown: the future
  SDK binding ticks once per cooperative main-loop pass and restarts
  advertising only when `Ready` is nonzero. The gate never touches the
  radio; boot state is ready so the first advertising start is ungated.
  Covered by `make -C firmware test-moepcb-ble-profile`.

### Transport (brief Step 3, project-owned queues only)

`firmware/dap/moepcb_ble_transport.h/.c` implements the required
`MoEPCB_BleTransportSend / PayloadLimit / Connected /
OnNotifyComplete` interface plus documented seams (`OnConnect`,
`OnDisconnect`, `OnRxWrite(conn_handle, ...)`, `DrainRx`,
payload-limit setter, notify backend, drop/error counters):

- TX segments at the negotiated ATT payload limit (default 20, max 244 =
  MTU 247 minus 3-byte ATT header, zero ignored, oversize clamped); the
  20-byte value is a starting point, never an assumption.
- At most one notify chunk is in flight; a busy backend (the future WCH
  binding maps `blePending` / `MSG_BUFFER_NOT_AVAIL` to nonzero) leaves
  the head chunk queued with no retry loop -- progress resumes on the
  next Send, NotifyComplete, or Connect event.
- `Send` returns `OK (0)` / `BUSY (1, queue full, remainder dropped and
  counted per-chunk)` / `ERR_ARG (-1)` / `BLOCKED (-2, not connected or no
  backend)`; nothing is queued while BLOCKED.
- `OnNotifyComplete(handle, status)`: matching-handle completions retire
  the in-flight chunk and kick the next; `status != 0` additionally
  increments the TX error counter, so a failed notify is retired visibly,
  never silently lost (no automatic requeue of discarded stack state).
- `OnRxWrite(handle, ...)` accepts only the live connection handle and
  returns `-2` otherwise, so stale/foreign writers cannot inject bytes;
  `NULL`/oversize still return `-1`.
- RX writes are copied into a bounded queue (newest dropped and counted
  when full) and delivered to the frame parser via budget-bounded
  `DrainRx`, outside any IRQ/stack-callback context (`DrainRx` is not
  reentrant: the consumer must not call back into it, `OnRxWrite`, or
  `Send`).
- Any `uint16_t` is accepted as a connection handle; no value is treated
  as a reserved/invalid sentinel (WCH sentinels are unverified and not
  guessed) -- only handle identity is enforced.
- Disconnect (matching handle only) resets both queues, the in-flight
  chunk, the handle, and the payload limit; Connect resets the same so
  no stale connection data leaks across links.
- Static cost is `(TX_DEPTH + RX_DEPTH) * ATT_MAX` bytes of BSS in
  BLE-only images; ordinary runtime/VCP targets never compile these
  sources (verified: zero `MOEPCB_BLE`/SDK tokens in their dry-run).

### Smoke target (brief Step 4, hardware acceptance pending)

The Peripheral smoke target is
`usb-dap-native-runtime-ble-peripheral`, which picks up the BLE adapter through
`BLE_ADAPTER_SOURCES` and links with the WCH stack. The nRF Connect sequence
(discovery, service discovery, RX write, TX Notify, disconnect,
re-advertisement) remains the acceptance procedure and has not yet been
executed in this worktree.

## Task 5 boundary (Central peer/discovery scaffolding; separate validation)

Task 5 remains project-owned Central peer-filter and discovery progress
state. The project-owned Central state machine is present; its complete radio
scan/connect/discovery behavior is not part of the first generic Peripheral
discovery acceptance. The link self-test map is not a Central runtime map.

### Peer filter (brief Step 2, project-owned logic only)

`firmware/dap/moepcb_ble_peer.h/.c` implements the scan candidate
test and the single-peer address slot:

- `MoEPCB_BlePeerMatchScan()` filters on the service UUID first and
  the `MoEPCB-` name second: a missing NUS service UUID always
  rejects, even with a matching name. The name accepts the full
  `MoEPCB-XXXX` device name (prefix) or the exact shortened `MoEPCB`
  advertising name; anything else (`Stranger`, `MoEPCBX`, lowercase,
  empty, NULL) rejects. Scanners must never filter on the name alone.
- `MoEPCB_BlePeerStore()` records the address type and 6 address
  bytes from the scan event; `GetAddr` copies them out, `Clear`
  forgets the peer. One slot only; the single-active-peer rule is
  enforced by the Central machine (below), not by the slot.

### Central state machine (brief Steps 1/3/4, project-owned only)

`firmware/dap/moepcb_ble_central.h/.c` provides the required
`MoEPCB_BleCentralStart / Service / Connected / Send /
SetRxCallback` interface over the state sequence `IDLE`, `SCANNING`,
`CONNECTING`, `CONNECTED` (GATT handles known, MTU exchange and/or
CCCD subscription still pending),
`DISCOVERING_SERVICES`, `DISCOVERING_CHARACTERISTICS`,
`DISCOVERING_DESCRIPTORS`, `READY`, `ERROR`:

- `Start()` enters `SCANNING` and returns `BLOCKED (-2)` while the
  package is unavailable. With a link up it leaves everything
  untouched (also `BLOCKED`), so a stray Start can never disturb a
  live peer or orphan the transport queues; failed-link recovery is
  disconnect-first. The boot scan-retry gate is armed, so `Service`
  alone never auto-starts scanning -- only `Start` does.
- Discovery enters `READY` only after the service, RX, TX and CCCD
  handles are all valid, the MTU exchange stored the negotiated
  payload limit (via `MoEPCB_BleTransportSetPayloadLimit`, never an
  assumed 20), and the CCCD write completed. MTU and CCCD completion
  may arrive in either order. Incomplete reports (zero status, zero
  handle) stall the step without failing; nonzero status moves to
  `ERROR` with the scan retry armed. `Connected()` is true only in
  `READY`: frames must wait for discovery, not just link-up.
- `Send()` delegates to the shared transport only in `READY`
  (`OK`/`BUSY`/`ERR_ARG`/`BLOCKED`, nothing queued while blocked).
- Generation increments on every successful `OnConnected`. Older
  generations leave no frames behind because connect/disconnect
  reset the transport queues; non-live-handle events are ignored and
  counted (`StaleEventCount`). A second `OnConnected` while a link
  is up is rejected without disturbing the first.
- `OnDisconnected` (live handle only) resets transport queues,
  handles, discovery flags and the peer slot, then arms the bounded
  `MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS` gate; `Service` ticks
  it once per call (only with no live link: in `ERROR` with a link
  still up the countdown is frozen and `SCANNING` is never re-entered,
  preserving the handle/state until the disconnect) and re-enters
  `SCANNING` when ready, then drains
  at most `budget` RX chunks to the registered callback.
- RX notifications are accepted only from the live handle while a
  link is up and forwarded to the transport RX queue; TX completions
  forward to the transport completion handler.
- `OnScanResult` binding contract: `has_service_uuid` must be set only
  after matching the configured NUS service UUID in the advertisement
  (never on name match alone); `name` must be a NUL-terminated copied
  buffer (possibly truncated), never a pointer into raw
  length-prefixed advertisement data.

### Transport/config/build deltas

- `moepcb_ble_transport.h/.c`: new `MoEPCB_BleTransportConnectionHandle()`
  accessor (meaningful only while connected) for the Central
  single-peer identity check. No queueing, handle, or limit semantics
  changed; the Task 4 host test still passes unmodified.
- `moepcb_ble_config.h`: new `MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS`
  (default 500, `#error`-guarded). No heap/RTC/IRQ/WCH layout facts.
- `firmware/Makefile`: Central/peer sources and headers appended to
  `BLE_ADAPTER_SOURCES / BLE_ADAPTER_HEADERS` only, so the Central
  target picks them up while ordinary runtime/VCP rules are untouched
  (verified: zero `MOEPCB_BLE`/SDK tokens in their dry-run). New
  `test-moepcb-ble-central` host target builds
  `build/moepcb_ble_central_host_test` (gitignored like the other
  host-test binaries). `usb_dap_native_runtime_main.c` untouched: no
  new runtime wiring while the stack binding is absent.

Covered by `make -C firmware test-moepcb-ble-central` (strict
`-std=c99 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined`):
filter matrix, store/get/clear, boot gate, Start/BLOCKED, scan filter
+ late-scan ignore, first-link generation, second-connection reject,
stale/out-of-order discovery ignore, discovery walk with incomplete
stalls, MTU/CCCD ordering to READY, TX + completion flow, RX notify
via budgeted Service drain, Start-while-READY no-op, disconnect
reset + bounded rescan, cross-link queue reset, discovery/CCCD
failure ERROR + recovery, ERROR-with-link Start guard.

## Task 6 boundary (wireless link over BLE UART; radio BLOCKED)

Task 6 adds project-owned frame routing between the Task 2 codec and the
Task 4/5 transport. Runtime WCH APIs are still not declared or called by the
link module. The BLE SDK gate and generic link self-test pass; the two role
runtime targets remain blocked by the adapter guard.

### Link module (project-owned queues + request/response only)

`firmware/dap/moepcb_wireless_link.h/.c` provides the brief's required
`MoEPCB_WirelessLinkInit / Service / Send / Stats` interface:

- Frame types are project-owned: `PING (0x01, idempotent request)`,
  `PONG (0x02)`, `COMMAND (0x10, non-idempotent request)`,
  `COMMAND_RESPONSE (0x11)`, `EVENT (0x20, one-way)`, `ERROR (0x7F)`.
  Flag bits: `RESPONSE_REQUESTED (0x01)`, `ERROR (0x02)`,
  `DUPLICATE (0x04)`; `0x80` stays the Task 2 connection-reset flag.
- RX/TX queues hold complete frames in static storage sized by the new
  `MOEPCB_LINK_TX/RX_QUEUE_DEPTH` config knobs (default 4 each); a full
  queue drops the newest frame and increments `tx/rx_dropped`.
- Transport RX fragments drain through `MoEPCB_LinkParserFeedConsumed()`
  with `data + consumed` until the fragment is exhausted, so back-to-back
  frames in one ATT chunk all dispatch; only CRC-valid complete frames
  reach the dispatcher. Unknown types get an `ERROR/UNKNOWN_TYPE` reply
  reusing the request sequence and never reach the command handler.
- Stop-and-wait requests: `RESPONSE_REQUESTED` on PING/COMMAND records
  one pending request (`MOEPCB_LINK_MAX_RETRIES`, default 3;
  `MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS` in Service passes, default 1000).
  Retransmission requeues the identical bytes, keeping the original
  sequence; exhaustion counts `tx_timeouts`. A second outstanding
  request returns BUSY.
- Duplicates: idempotent (PING) duplicates replay the cached response
  verbatim; non-idempotent (COMMAND) duplicates get an
  `ERROR/DUPLICATE` reply without rerunning the handler; stale
  sequences and stray responses are dropped and counted.
- The head TX frame streams across Service passes using the free-slot
  allowance (`depth - pending` chunks times the payload limit), so a
  202-byte frame at the default 20-byte limit is never truncated on the
  air even though it needs more chunks than the transport queue holds.
- Disconnect edges (polled from the transport) flush link queues, reset
  the parser/sequence window, and drop the pending request; the next
  link-up arms the `0x80` flag on the first outgoing frame. CENTRAL
  builds additionally require `MoEPCB_BleCentralConnected()` (READY)
  before any send, not mere transport link-up.
- The link is the single transport RX consumer in link builds: the
  Central RX callback stays detached so `CentralService`'s drain is a
  no-op and frames are never split between two consumers.

### Runtime integration (BLE-only `#ifdef MOEPCB_BLE_RUNTIME` blocks)

`usb_dap_native_runtime_main.c` gains only guarded wiring:
`MoEPCB_WirelessLinkInit()` after the clock/`BleWchInit`, then per-loop
`BleWchService` -> `BleCentralService` (CENTRAL role) or
`BleProfileAdvRetryTick` (otherwise) -> `WirelessLinkService`, all with
`MOEPCB_BLE_SERVICE_BUDGET`. `Touch_Input_Service`,
`LED_Animation_Service`, `DAP_Vendor_Fill_Service`, and
`UART_Bridge_Service` keep their existing non-BLE paths untouched, and
ordinary/VCP dry-runs show zero BLE tokens.

`moepcb_ble_transport.c` needed no change: the link consumes only the
existing `DrainRx / Send / PayloadLimit / Connected /
TxPendingCount` surface, which already provides the required
budget-bounded, non-reentrant semantics.

### Callback discipline (brief Step 5)

The fragment entry and command/response handlers run in the cooperative
main loop (inside `WirelessLinkService`), never in IRQ/stack context,
and are still non-blocking by contract: no delay loops, strip sends,
USB endpoint uploads, DAP core calls, or ADC conversions. The new
`make -C firmware check-ble-link` target greps the six BLE-context
sources for those call sites (open-paren patterns, so design comments
may name the functions) and fails the build if any appear. Static
BSS cost of the link is about 2 KB (queues + response cache + pending
slot); Task 8 must confirm it against the reviewed BLE memory map.

Covered by `make -C firmware test-moepcb-wireless-link` (same strict
host flags; also passes with `-DMOEPCB_BLE_ROLE=1/2`, where the
CENTRAL run additionally asserts sends stay BLOCKED until READY):
offline BLOCKED, connect-edge `0x80` flag, TX-full newest-drop,
multi-frame chunk drain, fragmented reassembly, unknown-type error
without handler execution, idempotent cached replay, non-idempotent
duplicate nack without rerun, stale drop, CRC accounting, same-seq
retry, reply matching, retry exhaustion, large-frame streaming, and
disconnect flush + re-flag.

## Task 7 host diagnostics

### Hardware prerequisites (recorded, not yet verified)

* Integrated CH32V208 2.4 GHz radio; follow the WCH CH32V208 data sheet and
  reference design for the RF/antenna layout.  Board-level items that still
  need measurement during bring-up: antenna keep-out/no-copper region under the
  radiator, 50 ohm RF trace geometry, matching-network footprint values, and
  placement of the high-frequency crystal next to the MCU.  Do not copy these
  from `qiogn` or any other repository without checking the board's own
  netlist and antenna variant.
* The local WCH V1.4 package gate and `ble-link-selftest` pass; the runtime
  adapter, scheduler initialization, and linkable Peripheral/Central images
  remain blocked.
* Flash inputs (once the package is supplied and reviewed):
  `firmware/build/cirno_usb_dap_native_runtime_ble_peripheral.bin` or
  `firmware/build/cirno_usb_dap_native_runtime_ble_central.bin`, via
  `wchisp flash <image>` after forcing the chip into `4348:55e0`.
* Two-board role assignment:
  * Board A: `MOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL` (advertiser, NUS server).
  * Board B: `MOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_CENTRAL` (scanner, NUS client).
  Never short the two boards' SWD lines; run one probe at a time.
* Expected service/characteristic UUIDs (lower-case equivalent accepted):
  * Service: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
  * RX (host/central writes): `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
  * TX (peripheral notifies): `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`
* BLE device name: `MoEPCB-XXXX` from the last two UID bytes in scan responses;
  advertising data carries the shortened `MoEPCB` name, therefore scanners must
  filter on the **service UUID first**, never on the name alone.
* ATT MTU starts at 23 (default 20-byte payload) and may be negotiated up to
  247 (244-byte payload).  The MoEPCB frame limit is 202 bytes, so a link can
  carry one complete frame per ATT chunk at the maximum payload and a
  multi-chunk stream at the default payload.
* `USB VCP` (USART1, PA9/PA10, physical) and `BLE UART` (GATT NUS over the
  on-chip radio) are independent.  BLE builds do not bring in USART1;
  `usb-dap-native-runtime` and `usb-dap-native-runtime-vcp` stay unchanged.

### Host build and test commands

    make -C firmware check
    make -C firmware check-ble-sdk BLE_SDK_DIR=/path/to/wchble
    make -C firmware test-moepcb-ble-profile
    make -C firmware test-moepcb-ble-central
    make -C firmware test-moepcb-wireless-link
    python3 -m unittest discover -s firmware/tools -p 'test_*.py' -v
    python3 firmware/tools/moepcb_ble_console.py --help
    python3 firmware/tools/ble_observe_accept.py --backend mock   # no hardware

Optional dependency: `bleak` (for the optional real backend).  It is never
installed implicitly.  With `--backend auto`, a missing adapter yields a
runtime error, never a silent pass.  CI should use `--backend mock` or
`MOEPCB_BLE_MOCK=1`.

### Host tooling usage (mock mode, no hardware)

    # scan (built-in mock advertisements include two MoEPCB peers)
    python3 firmware/tools/moepcb_ble_console.py --backend mock --scan

    # select by service UUID, then by highest RSSI, send a ping frame
    python3 firmware/tools/moepcb_ble_console.py --backend mock --best \
        --send-type 0x01 --no-subscribe

    # decode a frame and print CRC / sequence verdict
    python3 firmware/tools/moepcb_ble_console.py --decode-hex 4d500110010502004142729c

The console never hard-codes a device address: it scans by service UUID,
optionally refines by the `MoEPCB-` prefix, prints the chosen address and
RSSI, and the user may still override with `--connect ADDRESS`.

### nRF Connect procedure (hardware step, not yet executed)

1. Flash the Peripheral image on board A and reset.
2. On the phone, scan with the service UUID filter above, observe
   `MoEPCB-XXXX`, RSSI, and interval.
3. Connect; discover the service and the RX/TX characteristics.
4. Write a valid MoEPCB frame to RX; expect a Notify frame on TX.
5. Inject malformed frames (bad CRC, oversized length, wrong version) and
   confirm the device ignores them and keeps advertising.
6. Disconnect; confirm re-advertising within the configured retry delay.
7. Repeat from board B running the Central image; verify two-board
   request/response over a real link.

### Distinction between USB VCP and BLE UART

* USB VCP is a physical USART1 bridge on PA9/PA10 (H1.2/H1.4) and is the
  subject of `firmware/tools/VCP_SERIAL.md`.
* BLE UART is a GATT service over the on-chip radio; it does not use
  USART1, does not create a `/dev/ttyACM*` node, and is independent of the
  VCP baud-rate switch.  Do not conflate a VCP loopback pass with a BLE link
  pass.

### Real-backend policy

* `MOEPCB_BLE_REAL=1` enables the optional real-backend test.
* A missing bleak install or a missing/unusable adapter is reported as a
  skipped hardware test, never as a pass.
* No hardware claims are recorded in `docs/BENCH_LOG.md` from this task.

## Task 8 host/static verification (2026-10-14, no radio)

Host/static evidence only; brief Steps 2/3/4 (Peripheral, Central,
coexistence hardware) and the Step 1 cross-toolchain baseline were not
runnable here and are left open. Full command/output record is in
`docs/BENCH_LOG.md` ("2026-10-14 Task 8" entry).

Proven and re-verified in this environment:

* `test-moepcb-link`, `test-moepcb-ble-profile`,
  `test-moepcb-ble-central`, `test-moepcb-wireless-link` all PASS
  (wireless-link touch-rebuilt; same strict host flags).
* `python3 -m unittest discover -s firmware/tools -p 'test_*.py'`:
  46 tests, OK (1 skip = optional real-backend test).
* `moepcb_ble_console.py` mock flows: `--scan` (2 mock peers),
  `--best --send-type 0x01 --no-subscribe` (connect/write/disconnect),
  `--decode-hex` (COMMAND frame verdict NEW).
* Real-backend honesty: `--backend auto|bleak --scan` with no adapter
  prints "No matching advertisements found" and exits 1 (no silent pass).
* `check-ble-link` PASS; `check-ble-sdk` and all three BLE targets
  fail closed (exit 2, no image); no guessed WCH symbols in project
  sources; ordinary/VCP dry-runs carry zero BLE tokens.

## 2026-10-18 link acceptance (supersedes the "Still BLOCKED" radio items)

The merged `usb-dap-native-runtime-vcp` image now passes on hardware: GATT
discovery, PING/PONG (5 B and 100 B / 6 ATT chunks), duplicate replay, unknown
COMMAND rejection, disconnect/reconnect, and advertising recovery. Full
command/output record is in `docs/BENCH_LOG.md` ("2026-10-18 NUS 连接与收发上机验收").

Three link bugs had to be fixed first, each enough to make NUS look "not
connected":

* the connection-reset flag was stamped after encoding, invalidating the CRC
  of the first response frame;
* the transport marked a chunk in flight *after* the synchronous WCH notify
  completion, so completion re-entered `kick_tx` and duplicated/stuck it;
* a chunk rejected as busy by the stack had no retry, so the tail of a
  multi-chunk response was never sent.

Counters are available over USB with `ble_diag_read.py --link` (vendor 0x15,
see `BLE_DIAG.md`). Still open: `MTU` stays 23 (no exchange) and frames larger
than 100 B are untested; the Central/discovery image is still the `BLOCKED`
placeholder; a soft reset (`--fault-clear`) was observed leaving the board
advertising in state but silent on air until a power cycle (not retested after
these fixes).

## Task 9 peer-scan co-existence experiment (Central-role image, hardware PASS)

The interactive LED effect wants the board to know when a peer MoEPCB board is
near. That needs one image to be a Peripheral (advertise, serve NUS, hold one
link) *and* to receive peer advertisements with address and RSSI at the same
time.

The Observer role was tried first and **fails on hardware**: `GAPRole_ObserverInit()`
returns `bleInvalidRange` (0x18), and the Peripheral start that followed returned
`INVALIDPARAMETER` (0x02), so the board stopped advertising entirely. Cause
(read from `role.o` in `libwchble.a`): one `gapRole_TaskID` byte is shared by the
Peripheral, Broadcaster and Observer roles. The image therefore uses the
**Central** role for scanning: it has its own `gapCentralTaskID` slot, and
`GAPRole_RegisterCentralTaskID()` promotes a Peripheral+Central image to
master+slave (`gapRole_profileRole = 12`), which `GAP_DeviceInit()` has a case
for. That is the pairing vendor `EVT/EXAM/BLE/CentPeri` uses. Details and the
load-bearing init order are in `docs/BENCH_LOG.md` (2026-10-18, last two
entries) and in the header comment of `moepcb_ble_peerscan.h`.

New target, byte-for-byte the VCP/runtime image plus the Central-role scan:

    make -C firmware usb-dap-native-runtime-observe
    wchisp flash firmware/build/cirno_usb_dap_native_runtime_observe.bin

Files: `firmware/dap/moepcb_ble_peerscan.c/.h` (role binding + counters, own
TMOS task, no blocking work) and the readout in `DAP_vendor.c` (vendor
`0x80/0x16`, decoded by `ble_diag_read.py --observe`, see `BLE_DIAG.md`).
The runtime only calls `MoEPCB_BlePeerScanRoleInit()` / `MoEPCB_BlePeerScanStart()`
under `-DMOEPCB_BLE_PEERSCAN`, so the shipped runtime image keeps its role set.

Cost, measured from the two `.elf` files (`-Os`): +20972 bytes flash
(186140 -> 207112) and +84 bytes RAM (data+bss 22584 -> 22668) against
`usb-dap-native-runtime-vcp`. Flash headroom stays ~54 KB of 256 KB.
Most of the growth is the LL scan path that `--gc-sections` now pulls in;
`central.o` / `gap_central.o` were already linked in the Peripheral image.

Acceptance (BOOT0 re-plug into `4348:55e0`; **run on hardware, 7/7 PASS** —
see the result block at the end of this section). One command drives the whole
chain and prints the number it judged for each claim:

    python3 firmware/tools/ble_observe_accept.py            # hardware
    python3 firmware/tools/ble_observe_accept.py --json
    python3 firmware/tools/ble_observe_accept.py --backend mock   # verdict layer only

It reads 0x12/0x15/0x16 over USB around a host scan, a NUS PING/PONG exchange,
and a second scan snapshot taken *while the link is up*, then judges:

| check | claim | fails when |
|---|---|---|
| `role_started` | the Peripheral bring-up still completes | no 0x12 reply, or stage != `0x14 STARTED` |
| `peerscan_accepted` | the stack accepted the scanning role | `init_status` != SUCCESS, or `device_start_status`/`queue_status`/`disc_start_status` != 0 (`0xFFFFFFFF` = step never reached) |
| `advertising` | the host scan sees `MoEPCB-XXXX` with RSSI | no matching advertisement |
| `peerscan_rx` | peer advertisements are received | `device_info_events` did not climb over the idle window |
| `nus_link` | NUS is not regressed | no PONG, or a PONG whose payload differs from the PING |
| `scan_during_link` | scanning survives a connection | `device_info_events` stood still while connected |
| `link_counters` | the link carried the exchange | rx/tx never moved, or any rx/tx/transport drop is non-zero |

Every row prints the raw numbers behind it, so a PASS can be re-read with
`ble_diag_read.py --observe` / `--link` on the same board rather than
re-running it. A missing reply is a `FAIL`, never a silent pass; a check whose
evidence window does not exist (no snapshot while connected) is `SKIP` and the
run still exits non-zero if anything failed. The report ends with the scanner's
last peer (`last_rssi` / `last_addr_bytes` / `last_adv_data`), which is what the
byte-order cross-check in `BLE_DIAG.md` needs, so that comparison takes no
second command. The verdict layer is pure and
`firmware/tools/test_ble_observe_accept.py` drives both it and the hardware
runner (fake probe + fake radio, 42 cases), so a defect that would print PASS
is caught without a board.

Behind the one command, the manual steps remain:

1. Flash the observe image; `ble_diag_read.py` must still reach `0x14 STARTED`
   and `ble_diag_read.py --observe` must show `init_status SUCCESS` — a
   rejected role is the first thing to rule out, and the Observer attempt shows
   it can take advertising down with it.
2. Advertising not starved: scan from the host (`moepcb_ble_console.py
   --backend bleak --scan`, or a phone) and see `MoEPCB-XXXX` with RSSI.
3. NUS not regressed: run the 2026-10-18 acceptance table against this image
   and compare `ble_diag_read.py --link` counters.
4. Peer advertisements arrive: `--observe` `device_info_events` must climb, with
   a plausible `last_rssi`/`last_addr_bytes`; compare the address against a known
   peer to settle the byte order noted in `BLE_DIAG.md`.
5. Coexistence under traffic: during an active NUS connection, confirm
   `device_info_events` still climbs (scanning is not stopped by the link).

**Result (2026-10-18, hardware): 7/7 PASS, run twice.** Coexistence holds —
the Central-role scan runs next to advertising *and* next to a live NUS link.
Measured on the board, `ble_diag_read.py --observe`, `device_info_events`
(= 0x16 word 5):

| window | device-info rate | discovery-done rate |
|---|---|---|
| idle, 20 s | 46.0/s | 0.99/s |
| NUS link up, PING answered, 20 s | 47.7/s | 1.04/s |

The scan rate does not drop when a link exists, and a later control run made that
stronger: with a host-side scanner counting every ambient advertiser in the same
window, the firmware/host ratio was **1.11 idle vs 1.16 during a write loop**
(the 1.20 seen under a no-response flood is inside the same scatter). Earlier
draft notes claimed a "5 Hz 60-byte PING stream" pushed `device_info_events` to
63.5/s — **that measurement is withdrawn**, for two independent reasons: the
script never reached 5 Hz (MTU is still 23, so a 60-byte payload is a 70-byte
frame with a ~3.3 s median acknowledged write ⇒ about 0.29 writes/s on the wire),
and `device_info_events` counts *every* `GAP_DEVICE_INFO_EVENT` in the room, so
its absolute value shifts with ambient traffic (44–48/s in one session, 29–32/s
in another; the intra-session spread alone is 1.07x). Compare it **only within
one window**, against a host-side baseline.

`init_done_events` stayed **0** for every window, so the fallback timer, not the
device-init-done event, is what opens discovery on this library — see
`moepcb_ble_peerscan.h`.

Byte order is settled: `last_addr_bytes` is stack order, i.e. the reverse of what
a host scanner prints. 54/59 distinct peer addresses matched across a shared
20 s window when compared reversed and **0** when compared in order; the first
8 advertisement bytes matched the host's `manufacturer_data` byte for byte 3/3.

## 2026-12-12 Central binding + board-to-board conversation (hardware PASS)

`usb-dap-native-runtime-ble-central` is no longer a BLOCKED placeholder. It links:

- `moepcb_ble_central_runtime.c/.h` — WCH Central role + GATT client binding:
  scan start/re-arm, NUS-UUID + `MoEPCB` name filter, `GAPRole_CentralEstablishLink`
  from `GAP_DEVICE_DISCOVERY_EVENT`, MTU exchange, service/characteristic/CCCD
  discovery, CCCD write, NUS RX notifications and NUS TX writes.
- `moepcb_peer_link.c/.h` — the conversation: HELLO with response, 2 s heartbeat
  EVENT, head-touch (or DAP 0x1F) WINK COMMAND, and `LED_Activity_Event()` on the
  receiving side.

The project state machine (`moepcb_ble_central.c`) is unchanged; the binding only
calls its `OnScanResult / OnConnected / OnServicesDiscovered / ...` seams, so the
host tests still cover the decision logic.

The peripheral image links the same conversation layer. A phone that connects to
the peripheral answers neither HELLO nor heartbeat; after three unanswered HELLO
attempts the board stops addressing that link instead of streaming frames at it.

Readout:

    python3 firmware/tools/ble_diag_read.py --central   # 0x1D
    python3 firmware/tools/ble_diag_read.py --peer      # 0x1E
    python3 firmware/tools/ble_diag_read.py --wink      # 0x1F

Measured two-board result and the three defects fixed during bring-up (early
establish, missing WINK opcode, call-count timeout) are in `docs/BENCH_LOG.md`
2026-12-12 and `docs/CURRENT_STATE.md` §7.5.
