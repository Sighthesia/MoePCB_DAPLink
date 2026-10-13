#include "moepcb_ble_profile.h"

/*
 * Project-owned Peripheral profile data only.  No WCH symbols are guessed
 * or referenced here: GATT registration and advertising control belong in
 * the guarded SDK section once a supplied package passes check-ble-sdk and
 * its exact API contract is recorded in firmware/tools/BLE_SDK_LAYOUT.md.
 */

static moepcb_ble_rx_cb_t g_rx_callback;
static uint32_t g_disconnect_count;

static const moepcb_ble_gatt_table_t g_gatt_table = {
    MOEPCB_BLE_NUS_SERVICE_UUID,
    MOEPCB_BLE_NUS_RX_UUID,
    MOEPCB_BLE_NUS_TX_UUID,
    (uint8_t)(MOEPCB_BLE_CHAR_PROP_WRITE | MOEPCB_BLE_CHAR_PROP_WRITE_WITHOUT_RESPONSE),
    MOEPCB_BLE_CHAR_PROP_NOTIFY,
    MOEPCB_BLE_MAX_CONNECTIONS,
};

/*
 * NUS service UUID 6E400001-B5A3-F393-E0A9-E50E24DCCA9E in little-endian
 * advertising byte order: the first three groups are byte-reversed,
 * the last two groups are emitted as written.
 */
static const uint8_t g_nus_service_uuid_le[16] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
};

/* Shortened name that fits the advertising PDU next to a 128-bit UUID. */
static const char g_adv_short_name[] = "MoEPCB";

static const uint8_t g_adv_flags[] = { 0x02U, 0x01U, 0x06U };

static uint8_t hex_digit(uint8_t nibble)
{
    if (nibble < 10U)
    {
        return (uint8_t)('0' + nibble);
    }
    return (uint8_t)('A' + (nibble - 10U));
}

int MoEPCB_BleProfileInit(moepcb_ble_rx_cb_t rx_cb)
{
    if (rx_cb == 0)
    {
        return -1;
    }
    g_rx_callback = rx_cb;

    /*
     * BLOCKED: GATT table registration and advertising start need the
     * reviewed WCH headers.  Returning keeps USB DAP/LED serviceable and
     * lets the caller distinguish "no consumer" (-1) from "no stack" (-2).
     */
    return MOEPCB_BLE_PROFILE_BLOCKED;
}

const moepcb_ble_gatt_table_t *MoEPCB_BleProfileGattTable(void)
{
    return &g_gatt_table;
}

int MoEPCB_BleProfileDeviceName(const uint8_t *uid, uint8_t uid_len,
                                char *out, uint8_t out_size)
{
    uint8_t index = 0U;
    uint8_t hi_byte = 0U;
    uint8_t lo_byte = 0U;
    const char *prefix = MOEPCB_BLE_DEVICE_NAME_PREFIX;

    if ((out == 0) || (out_size < MOEPCB_BLE_DEVICE_NAME_LEN))
    {
        return -1;
    }
    while (prefix[index] != '\0')
    {
        out[index] = prefix[index];
        index++;
    }
    if ((uid != 0) && (uid_len >= 2U))
    {
        hi_byte = uid[(uint8_t)(uid_len - 2U)];
        lo_byte = uid[(uint8_t)(uid_len - 1U)];
    }
    else if ((uid != 0) && (uid_len == 1U))
    {
        lo_byte = uid[0];
    }
    out[7] = (char)hex_digit((uint8_t)(hi_byte >> 4U));
    out[8] = (char)hex_digit((uint8_t)(hi_byte & 0x0FU));
    out[9] = (char)hex_digit((uint8_t)(lo_byte >> 4U));
    out[10] = (char)hex_digit((uint8_t)(lo_byte & 0x0FU));
    out[11] = '\0';
    return 0;
}

int MoEPCB_BleProfileBuildAdvData(uint8_t *out, uint8_t out_size,
                                  uint8_t *written)
{
    /* Flags(3) + Complete 128-bit UUID list(18) + Shortened name(2+6). */
    const uint8_t needed = 29U;
    uint8_t pos = 0U;
    uint8_t i;

    if ((out == 0) || (written == 0) || (out_size < needed))
    {
        return -1;
    }
    for (i = 0U; i < (uint8_t)sizeof(g_adv_flags); i++)
    {
        out[pos] = g_adv_flags[i];
        pos++;
    }
    out[pos] = 17U;
    pos++;
    out[pos] = 0x07U;
    pos++;
    for (i = 0U; i < 16U; i++)
    {
        out[pos] = g_nus_service_uuid_le[i];
        pos++;
    }
    out[pos] = 7U;
    pos++;
    out[pos] = 0x08U;
    pos++;
    for (i = 0U; g_adv_short_name[i] != '\0'; i++)
    {
        out[pos] = (uint8_t)g_adv_short_name[i];
        pos++;
    }
    *written = pos;
    return 0;
}

int MoEPCB_BleProfileBuildScanRespData(const char *device_name,
                                       uint8_t *out, uint8_t out_size,
                                       uint8_t *written)
{
    uint8_t name_len = 0U;
    uint8_t needed;
    uint8_t i;

    if ((device_name == 0) || (out == 0) || (written == 0))
    {
        return -1;
    }
    while (device_name[name_len] != '\0')
    {
        name_len++;
        /* Complete-name AD field must still fit a 31-byte scan response. */
        if (name_len > (uint8_t)(MOEPCB_BLE_ADV_MAX_BYTES - 2U))
        {
            return -1;
        }
    }
    needed = (uint8_t)(name_len + 2U);
    if ((needed > MOEPCB_BLE_ADV_MAX_BYTES) || (out_size < needed))
    {
        return -1;
    }
    out[0] = (uint8_t)(name_len + 1U);
    out[1] = 0x09U;
    for (i = 0U; i < name_len; i++)
    {
        out[(uint8_t)(i + 2U)] = (uint8_t)device_name[i];
    }
    *written = needed;
    return 0;
}

void MoEPCB_BleProfileOnDisconnect(void)
{
    g_disconnect_count++;
}

uint32_t MoEPCB_BleProfileDisconnectCount(void)
{
    return g_disconnect_count;
}
