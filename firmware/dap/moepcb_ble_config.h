#ifndef MOEPCB_BLE_CONFIG_H
#define MOEPCB_BLE_CONFIG_H

/*
 * Project-owned BLE configuration boundary.
 *
 * This header deliberately contains no WCH SDK declarations.  The WCH package
 * is not supplied in this repository, so stack-specific clock, heap, IRQ and
 * role fields remain outside this configuration until the package contract is
 * reviewed and recorded in firmware/tools/BLE_SDK_LAYOUT.md.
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
 * No BLE heap size, reserved Flash range, RTC source or IRQ number is defined
 * here.  Those values are SDK/package facts, not safe project defaults.
 */

#endif /* MOEPCB_BLE_CONFIG_H */
