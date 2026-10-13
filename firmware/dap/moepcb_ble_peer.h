#ifndef MOEPCB_BLE_PEER_H
#define MOEPCB_BLE_PEER_H

/*
 * Project-owned BLE Central peer filter/record boundary.
 *
 * A MoEPCB peer is recognised by filtering on the advertised service UUID
 * first and the device name second: the candidate must carry the NUS
 * service UUID (pinned in moepcb_ble_config.h) and a name that is either
 * the full "MoEPCB-XXXX" device name or the shortened "MoEPCB" name used
 * in the legacy advertising PDU next to the 128-bit UUID (the full name
 * does not fit there and lives in the scan response; see
 * moepcb_ble_profile.h).  Scanners must never filter on the name alone.
 *
 * On a match the caller stores the address type and address bytes from
 * the scan event through MoEPCB_BlePeerStore().  Only one active peer is
 * supported in the first image; the single-peer slot is enforced by the
 * Central state machine (a second connection is rejected without
 * disturbing the first), not here.
 *
 * No WCH symbols are referenced; host-compilable (stdint only).
 */

#include <stdint.h>

#define MOEPCB_BLE_PEER_ADDR_LEN 6U

/*
 * Project-owned candidate test, pure logic for the future scan-callback
 * binding.  has_service_uuid is nonzero when the advertisement carries
 * the NUS service UUID; name is the advertised (shortened or complete)
 * local name or NULL when absent.
 * Returns 1 when the candidate is a MoEPCB peer, 0 otherwise.  A missing
 * service UUID always rejects, even with a matching name.
 */
int MoEPCB_BlePeerMatchScan(int has_service_uuid, const char *name);

/*
 * Store the peer address from the scan event.  addr must point to
 * MOEPCB_BLE_PEER_ADDR_LEN bytes.  Returns 0 on success, -1 when addr
 * is NULL.
 */
int MoEPCB_BlePeerStore(uint8_t addr_type, const uint8_t *addr);

/* Slot state.  HasPeer reports whether a peer address is stored. */
uint8_t MoEPCB_BlePeerHasPeer(void);
uint8_t MoEPCB_BlePeerAddrType(void);

/*
 * Copy the stored address into out (MOEPCB_BLE_PEER_ADDR_LEN bytes).
 * Returns 0 on success, -1 when out is NULL or no peer is stored
 * (nothing is written).
 */
int MoEPCB_BlePeerGetAddr(uint8_t *out);

/* Forget the stored peer (scan restart, disconnect, Central start). */
void MoEPCB_BlePeerClear(void);

#endif /* MOEPCB_BLE_PEER_H */
