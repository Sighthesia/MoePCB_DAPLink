#ifndef MOEPCB_BLE_CONFIG_H
#define MOEPCB_BLE_CONFIG_H

/*
 * Project-owned BLE configuration boundary.
 *
 * This header deliberately contains no WCH SDK declarations. The WCH V1.4
 * package is supplied outside Git; stack-specific runtime binding lives in
 * moepcb_ble_wch_runtime.c and remains isolated from project-owned settings.
 */

#include <stdint.h>

#define MOEPCB_BLE_ROLE_OFF       0U
#define MOEPCB_BLE_ROLE_PERIPHERAL 1U
#define MOEPCB_BLE_ROLE_CENTRAL    2U

#ifndef MOEPCB_BLE_ROLE
#define MOEPCB_BLE_ROLE MOEPCB_BLE_ROLE_OFF
#endif

#if (MOEPCB_BLE_ROLE > MOEPCB_BLE_ROLE_CENTRAL)
#error "MOEPCB_BLE_ROLE must be OFF, PERIPHERAL or CENTRAL"
#endif

#ifndef MOEPCB_BLE_MAX_CONNECTIONS
#define MOEPCB_BLE_MAX_CONNECTIONS 1U
#endif

#ifndef MOEPCB_BLE_EVENT_QUEUE_DEPTH
#define MOEPCB_BLE_EVENT_QUEUE_DEPTH 8U
#endif

#ifndef MOEPCB_BLE_EVENT_PAYLOAD_MAX
#define MOEPCB_BLE_EVENT_PAYLOAD_MAX 32U
#endif

#ifndef MOEPCB_BLE_SERVICE_BUDGET
#define MOEPCB_BLE_SERVICE_BUDGET 2U
#endif

/* Number of cooperative service calls between bounded SDK init retries. */
#ifndef MOEPCB_BLE_INIT_RETRY_BACKOFF_CALLS
#define MOEPCB_BLE_INIT_RETRY_BACKOFF_CALLS 1000U
#endif

#if (MOEPCB_BLE_EVENT_QUEUE_DEPTH < 2U)
#error "MOEPCB_BLE_EVENT_QUEUE_DEPTH must be at least 2"
#endif

#if (MOEPCB_BLE_EVENT_PAYLOAD_MAX == 0U)
#error "MOEPCB_BLE_EVENT_PAYLOAD_MAX must be non-zero"
#endif

#if (MOEPCB_BLE_INIT_RETRY_BACKOFF_CALLS == 0U)
#error "MOEPCB_BLE_INIT_RETRY_BACKOFF_CALLS must be non-zero"
#endif

/* NUS-compatible UUID strings from the approved wireless-link design. */
#define MOEPCB_BLE_NUS_SERVICE_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define MOEPCB_BLE_NUS_RX_UUID      "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define MOEPCB_BLE_NUS_TX_UUID      "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
#define MOEPCB_BLE_DEVICE_NAME_PREFIX "MoEPCB-"

/*
 * Peripheral GATT UART transport bounds (Task 4, project-owned only).
 * The ATT payload limit starts at the default-20 value and is narrowed by
 * the future MTU-exchange handler; it is never assumed fixed at 20.  The
 * max is MTU 247 minus the 3-byte ATT header.  FFF0/FFF1 telemetry UUIDs
 * are deliberately not defined here: they are not a UART contract.
 */
#ifndef MOEPCB_BLE_ATT_DEFAULT_PAYLOAD
#define MOEPCB_BLE_ATT_DEFAULT_PAYLOAD 20U
#endif

#ifndef MOEPCB_BLE_ATT_MAX_PAYLOAD
#define MOEPCB_BLE_ATT_MAX_PAYLOAD 244U
#endif

#ifndef MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH
#define MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH 4U
#endif

#ifndef MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH
#define MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH 4U
#endif

/*
 * Cooperative main-loop calls between Peripheral re-advertising attempts
 * after a disconnect.  The retry itself is SDK-bound; this only bounds it.
 */
#ifndef MOEPCB_BLE_ADV_RETRY_DELAY_CALLS
#define MOEPCB_BLE_ADV_RETRY_DELAY_CALLS 500U
#endif

/*
 * Cooperative main-loop calls before the Central re-enters SCANNING after
 * a disconnect or a discovery/radio failure.  Boot state is armed (not
 * ready): the gate only bounds Service-driven re-entry, while
 * MoEPCB_BleCentralStart enters SCANNING directly and is never gated.
 */
#ifndef MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS
#define MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS 500U
#endif

#if (MOEPCB_BLE_ATT_DEFAULT_PAYLOAD == 0U)
#error "MOEPCB_BLE_ATT_DEFAULT_PAYLOAD must be non-zero"
#endif

#if (MOEPCB_BLE_ATT_MAX_PAYLOAD < MOEPCB_BLE_ATT_DEFAULT_PAYLOAD)
#error "MOEPCB_BLE_ATT_MAX_PAYLOAD must cover the default payload"
#endif

#if (MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH == 0U)
#error "MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH must be non-zero"
#endif

#if (MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH == 0U)
#error "MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH must be non-zero"
#endif

#if (MOEPCB_BLE_ADV_RETRY_DELAY_CALLS == 0U)
#error "MOEPCB_BLE_ADV_RETRY_DELAY_CALLS must be non-zero"
#endif

#if (MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS == 0U)
#error "MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS must be non-zero"
#endif

/*
 * MoEPCB wireless link bounds (Task 6, project-owned only).  The link layer
 * queues complete protocol frames (never heap allocations); a full queue
 * drops the newest frame and increments an exposed statistic.  Retry and
 * timeout behavior is stop-and-wait with a single outstanding request:
 * TIMEOUT_CALLS counts cooperative WirelessLinkService passes before a
 * retransmission (which keeps the original sequence), MAX_RETRIES bounds
 * those retransmissions before the request times out.
 */
#ifndef MOEPCB_LINK_TX_QUEUE_DEPTH
#define MOEPCB_LINK_TX_QUEUE_DEPTH 4U
#endif

#ifndef MOEPCB_LINK_RX_QUEUE_DEPTH
#define MOEPCB_LINK_RX_QUEUE_DEPTH 4U
#endif

#ifndef MOEPCB_LINK_MAX_RETRIES
#define MOEPCB_LINK_MAX_RETRIES 3U
#endif

#ifndef MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS
#define MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS 1000U
#endif

/* Wall-clock timeout used when a time source is installed (the runtime sets
 * LED_Animation_Millis).  The call-count knob above is only the fallback for
 * host tests and images without a clock: on hardware the main loop runs far
 * faster than 1 kHz, so "1000 passes" measured as a few milliseconds and
 * every BLE response arrived after its request had already timed out. */
#ifndef MOEPCB_LINK_RESPONSE_TIMEOUT_MS
#define MOEPCB_LINK_RESPONSE_TIMEOUT_MS 1500U
#endif

#if (MOEPCB_LINK_TX_QUEUE_DEPTH == 0U)
#error "MOEPCB_LINK_TX_QUEUE_DEPTH must be non-zero"
#endif

#if (MOEPCB_LINK_RX_QUEUE_DEPTH == 0U)
#error "MOEPCB_LINK_RX_QUEUE_DEPTH must be non-zero"
#endif

#if (MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS == 0U)
#error "MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS must be non-zero"
#endif

#if (MOEPCB_LINK_RESPONSE_TIMEOUT_MS == 0U)
#error "MOEPCB_LINK_RESPONSE_TIMEOUT_MS must be non-zero"
#endif

/*
 * No BLE heap size, reserved Flash range, RTC source or IRQ number is defined
 * here.  Those values are SDK/package facts, not safe project defaults.
 */

#endif /* MOEPCB_BLE_CONFIG_H */
