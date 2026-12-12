#ifndef MOEPCB_BLE_ADV_H
#define MOEPCB_BLE_ADV_H

/*
 * Length-prefixed BLE advertising-data parser (pure logic, stdint only).
 *
 * The WCH GAP layer hands the advertisement and the scan response to the
 * application as one buffer of AD structures:
 *
 *   len | type | value[len-1] | len | type | value[len-1] | ...
 *
 * The Central role needs two answers from that buffer: does it carry the
 * MoEPCB NUS service UUID, and what local name does it carry.  Both live in
 * `firmware/dap/moepcb_ble_adv.c` so the host tests can drive the exact code
 * the radio binding runs; the binding itself only converts WCH event fields
 * into these arguments.
 */

#include <stdint.h>

#define MOEPCB_BLE_ADV_TYPE_16BIT_MORE     0x02U
#define MOEPCB_BLE_ADV_TYPE_16BIT_COMPLETE 0x03U
#define MOEPCB_BLE_ADV_TYPE_128BIT_MORE    0x06U
#define MOEPCB_BLE_ADV_TYPE_128BIT_COMPLETE 0x07U
#define MOEPCB_BLE_ADV_TYPE_NAME_SHORT     0x08U
#define MOEPCB_BLE_ADV_TYPE_NAME_COMPLETE  0x09U

/*
 * Return 1 when any 128-bit service-UUID AD field contains `uuid`
 * (16 bytes, advertised byte order), 0 otherwise.  Truncated fields stop the
 * walk: a malformed tail never matches and never reads past `len`.
 */
int MoEPCB_BleAdvHasServiceUuid(const uint8_t *data, uint8_t len,
                                const uint8_t uuid[16]);

/*
 * Copy the local name into `out` as a NUL-terminated string.  A complete name
 * (0x09) wins over a shortened one (0x08), regardless of order.  Returns the
 * copied length (0 when no name is present).  The copy is truncated to
 * `out_size - 1`; `out[0]` is set to NUL when nothing is found.
 */
uint8_t MoEPCB_BleAdvCopyName(const uint8_t *data, uint8_t len,
                              char *out, uint8_t out_size);

#endif /* MOEPCB_BLE_ADV_H */
