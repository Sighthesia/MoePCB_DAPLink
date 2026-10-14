# Task 6 Report: MoEPCB wireless link review fixes (round 1)

- Status: **Complete**
- Date: 2026-10-14
- Branch: `feat/moepcb-ble-wireless`
- Base implementation reviewed: `f47eb36 feat(bluetooth): route MoEPCB frames over BLE`

## Review findings fixed

1. **BLE production source list** — added `firmware/dap/moepcb_link_protocol.c` to `BLE_ADAPTER_SOURCES` in `firmware/Makefile` so BLE production builds include the frame codec instead of relying on host tests to mask the dependency.
2. **Connection-reset flag on first actually enqueued frame** — removed premature flag consumption from `MoEPCB_WirelessLinkSend`; `tx_enqueue_raw_ex()` now stamps `MOEPCB_LINK_FLAG_CONNECTION_RESET` onto the queued slot only when the queue accepts it and clears the pending flag. The flag therefore survives blocked enqueues and applies to responses too (they enqueue through the same path). `handle_connection_edge()` runs from `Send`, so a send before the first `Service()` still arms the flag. The caller-owned buffer is also updated so pending/cached templates stay identical.
3. **Response type enforcement** — dispatch now matches the pending request's expected response (`PING -> PONG`, `COMMAND -> COMMAND_RESPONSE`). Mismatched success replies and `ERROR` frames do not clear the pending request and are counted as stray responses. Timeout exhaustion invalidates queued retransmissions.
4. **Retry enqueue failure handling** — retry re-enqueue is attempted before decrementing `g_pending_retries` or adjusting `g_pending_deadline`; on `TX queue full` the retry credit and pending state are retained and the deadline reschedules to the next Service pass.
5. **Stale retransmission bytes** — retransmission entries carry `is_retry` and a pending generation. TX streaming discards them when the generation differs from (or the pending request is no longer active relative to) the active pending request, so queued retransmission bytes cannot be sent after a matching response.
6. **Bounded enqueue/cache policy** — successful enqueue remains the bound for queueing. If the link TX queue is full the frame is dropped as `BUSY` and no retry/cache mutation occurs. Idempotent response caching now happens after successful encode, independent of queue pressure, so the cached template survives transient transport saturation and duplicate requests replay/re-attempt enqueue through `tx_enqueue_raw`.

## Files changed

- `firmware/Makefile`
- `firmware/dap/moepcb_wireless_link.c`

No wire-format fields or constants changed; no WCH/radio dependencies added.

## Commands and outputs

| Command | Result |
|---|---|
| `make -C firmware test-moepcb-link` | exit 0; Python **18 tests OK**, `py_compile` exit 0, C host harness prints `moepcb_link_protocol C host tests: PASS` |
| `make -C firmware test-moepcb-ble-profile` | exit 0; `moepcb_ble_profile/transport host boundary tests: PASS` |
| `make -C firmware test-moepcb-ble-central` | exit 0; `moepcb_ble_central/peer host boundary tests: PASS` |
| `make -C firmware test-moepcb-wireless-link` | exit 0; `moepcb_wireless_link host tests: PASS` |
| `make -C firmware check-ble-link` | exit 0; `check-ble-link: no forbidden BLE-callback calls` |
| `git diff --check` | exit 0; no whitespace errors |

Regression note: Tasks 2, 3, 4, and 5 surfaces are covered by the four host test targets above (frame protocol, profile/transport, central/peer, and wireless link) and all passed after the changes.
