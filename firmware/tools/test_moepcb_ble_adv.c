/* Host test for the advertising-data parser used by the Central binding. */
#include <stdio.h>
#include <string.h>

#include "moepcb_ble_adv.h"

static int failures;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static const uint8_t uuid[16] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
};

static uint8_t build_adv(uint8_t *out, const char *name, uint8_t name_type,
                         int include_uuid)
{
    uint8_t pos = 0U;
    uint8_t i;

    out[pos++] = 0x02U;
    out[pos++] = 0x01U;
    out[pos++] = 0x06U;
    if (include_uuid)
    {
        out[pos++] = 0x11U;
        out[pos++] = 0x07U;
        for (i = 0U; i < 16U; i++)
        {
            out[pos++] = uuid[i];
        }
    }
    if (name != NULL)
    {
        uint8_t len = (uint8_t)strlen(name);
        out[pos++] = (uint8_t)(len + 1U);
        out[pos++] = name_type;
        for (i = 0U; i < len; i++)
        {
            out[pos++] = (uint8_t)name[i];
        }
    }
    return pos;
}

int main(void)
{
    uint8_t adv[64];
    char name[32];
    uint8_t len;
    uint8_t mismatch[16];

    len = build_adv(adv, "MoEPCB", MOEPCB_BLE_ADV_TYPE_NAME_SHORT, 1);
    CHECK(MoEPCB_BleAdvHasServiceUuid(adv, len, uuid) == 1);
    CHECK(MoEPCB_BleAdvCopyName(adv, len, name, sizeof(name)) == 6U);
    CHECK(strcmp(name, "MoEPCB") == 0);

    memcpy(mismatch, uuid, sizeof(mismatch));
    mismatch[0] ^= 0xFFU;
    CHECK(MoEPCB_BleAdvHasServiceUuid(adv, len, mismatch) == 0);
    CHECK(MoEPCB_BleAdvHasServiceUuid(adv, len, NULL) == 0);
    CHECK(MoEPCB_BleAdvHasServiceUuid(NULL, len, uuid) == 0);

    len = build_adv(adv, "MoEPCB", MOEPCB_BLE_ADV_TYPE_NAME_SHORT, 0);
    CHECK(MoEPCB_BleAdvHasServiceUuid(adv, len, uuid) == 0);
    CHECK(MoEPCB_BleAdvCopyName(adv, len, name, sizeof(name)) == 6U);

    /* Complete name wins over a shortened one, regardless of order. */
    {
        uint8_t pos = 0U;
        adv[pos++] = 0x07U;
        adv[pos++] = MOEPCB_BLE_ADV_TYPE_NAME_SHORT;
        memcpy(&adv[pos], "MoEPCB", 6U);
        pos = (uint8_t)(pos + 6U);
        adv[pos++] = 0x0CU;
        adv[pos++] = MOEPCB_BLE_ADV_TYPE_NAME_COMPLETE;
        memcpy(&adv[pos], "MoEPCB-ABCD", 11U);
        pos = (uint8_t)(pos + 11U);
        CHECK(MoEPCB_BleAdvCopyName(adv, pos, name, sizeof(name)) == 11U);
        CHECK(strcmp(name, "MoEPCB-ABCD") == 0);
    }

    /* Truncation: a field that runs past the buffer must not be read. */
    len = build_adv(adv, "MoEPCB", MOEPCB_BLE_ADV_TYPE_NAME_SHORT, 1);
    CHECK(MoEPCB_BleAdvHasServiceUuid(adv, (uint8_t)(len - 2U), uuid) == 1);
    CHECK(MoEPCB_BleAdvCopyName(adv, (uint8_t)(len - 2U), name,
                                sizeof(name)) == 0U);
    CHECK(name[0] == '\0');

    /* No name at all: output must be empty, never stale. */
    len = build_adv(adv, NULL, 0U, 1);
    strcpy(name, "stale");
    CHECK(MoEPCB_BleAdvCopyName(adv, len, name, sizeof(name)) == 0U);
    CHECK(name[0] == '\0');

    if (failures == 0)
    {
        printf("test_moepcb_ble_adv: PASS\n");
        return 0;
    }
    printf("test_moepcb_ble_adv: %d failure(s)\n", failures);
    return 1;
}
