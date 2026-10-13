#include "moepcb_ble_peer.h"

#include <stddef.h>

/*
 * Project-owned peer slot only.  No WCH symbols are guessed or referenced:
 * the future scan-callback binding copies the address type/bytes out of
 * the stack event and calls Store(); filtering stays in MatchScan().
 */

static uint8_t g_has_peer;
static uint8_t g_addr_type;
static uint8_t g_addr[MOEPCB_BLE_PEER_ADDR_LEN];

static int name_is_moepcb(const char *name)
{
    static const char kFull[] = "MoEPCB-";
    static const char kShort[] = "MoEPCB";
    size_t i = 0U;

    if (name == 0)
    {
        return 0;
    }
    /* Full "MoEPCB-XXXX" name: prefix match. */
    while (kFull[i] != '\0')
    {
        if (name[i] != kFull[i])
        {
            break;
        }
        i++;
    }
    if (kFull[i] == '\0')
    {
        return 1;
    }
    /* Shortened advertising name: exact match only, so that e.g.
     * "MoEPCB-X" impersonators without the dash still pass only via the
     * full prefix rule above, and "MoEPCBX" never passes. */
    i = 0U;
    while (kShort[i] != '\0')
    {
        if (name[i] != kShort[i])
        {
            return 0;
        }
        i++;
    }
    return name[i] == '\0' ? 1 : 0;
}

int MoEPCB_BlePeerMatchScan(int has_service_uuid, const char *name)
{
    if (!has_service_uuid)
    {
        return 0;
    }
    return name_is_moepcb(name);
}

int MoEPCB_BlePeerStore(uint8_t addr_type, const uint8_t *addr)
{
    uint8_t i;

    if (addr == 0)
    {
        return -1;
    }
    g_addr_type = addr_type;
    for (i = 0U; i < MOEPCB_BLE_PEER_ADDR_LEN; i++)
    {
        g_addr[i] = addr[i];
    }
    g_has_peer = 1U;
    return 0;
}

uint8_t MoEPCB_BlePeerHasPeer(void)
{
    return g_has_peer;
}

uint8_t MoEPCB_BlePeerAddrType(void)
{
    return g_addr_type;
}

int MoEPCB_BlePeerGetAddr(uint8_t *out)
{
    uint8_t i;

    if ((out == 0) || (!g_has_peer))
    {
        return -1;
    }
    for (i = 0U; i < MOEPCB_BLE_PEER_ADDR_LEN; i++)
    {
        out[i] = g_addr[i];
    }
    return 0;
}

void MoEPCB_BlePeerClear(void)
{
    uint8_t i;

    g_has_peer = 0U;
    g_addr_type = 0U;
    for (i = 0U; i < MOEPCB_BLE_PEER_ADDR_LEN; i++)
    {
        g_addr[i] = 0U;
    }
}
