#include "moepcb_ble_adv.h"

#include <stddef.h>

/*
 * Walk one length-prefixed AD structure.  Returns the offset of the next
 * structure, or `len` when the tail is malformed.  A zero length byte is the
 * normal end marker (and is also what padding looks like), so it ends the walk
 * instead of being skipped: the remaining bytes are not a structure.
 */
static uint8_t adv_next(const uint8_t *data, uint8_t len, uint8_t pos,
                        uint8_t *type, const uint8_t **value, uint8_t *value_len)
{
    uint8_t field_len;

    if (pos >= len)
    {
        return len;
    }
    field_len = data[pos];
    if ((field_len == 0U) || ((uint16_t)pos + 1U + field_len > len))
    {
        return len;
    }
    if (type != NULL)
    {
        *type = data[pos + 1U];
    }
    if (value != NULL)
    {
        *value = &data[pos + 2U];
    }
    if (value_len != NULL)
    {
        *value_len = (uint8_t)(field_len - 1U);
    }
    return (uint8_t)(pos + 1U + field_len);
}

int MoEPCB_BleAdvHasServiceUuid(const uint8_t *data, uint8_t len,
                                const uint8_t uuid[16])
{
    uint8_t pos = 0U;

    if ((data == NULL) || (uuid == NULL))
    {
        return 0;
    }
    while (pos < len)
    {
        uint8_t type = 0U;
        uint8_t value_len = 0U;
        const uint8_t *value = NULL;
        uint8_t next = adv_next(data, len, pos, &type, &value, &value_len);

        if (next == pos)
        {
            break;
        }
        if (((type == MOEPCB_BLE_ADV_TYPE_128BIT_MORE) ||
             (type == MOEPCB_BLE_ADV_TYPE_128BIT_COMPLETE)) &&
            (value != NULL))
        {
            uint8_t offset;
            for (offset = 0U;
                 (uint16_t)offset + 16U <= value_len;
                 offset = (uint8_t)(offset + 16U))
            {
                uint8_t i;
                for (i = 0U; i < 16U; i++)
                {
                    if (value[offset + i] != uuid[i])
                    {
                        break;
                    }
                }
                if (i == 16U)
                {
                    return 1;
                }
            }
        }
        pos = next;
    }
    return 0;
}

uint8_t MoEPCB_BleAdvCopyName(const uint8_t *data, uint8_t len,
                              char *out, uint8_t out_size)
{
    uint8_t pos = 0U;
    uint8_t short_len = 0U;
    uint8_t short_bytes[32];
    uint8_t i;

    if (out == NULL)
    {
        return 0U;
    }
    out[0] = '\0';
    if ((data == NULL) || (out_size == 0U))
    {
        return 0U;
    }

    while (pos < len)
    {
        uint8_t type = 0U;
        uint8_t value_len = 0U;
        const uint8_t *value = NULL;
        uint8_t next = adv_next(data, len, pos, &type, &value, &value_len);

        if (next == pos)
        {
            break;
        }
        if ((value != NULL) &&
            (type == MOEPCB_BLE_ADV_TYPE_NAME_COMPLETE))
        {
            uint8_t copy = value_len;
            if (copy > (uint8_t)(out_size - 1U))
            {
                copy = (uint8_t)(out_size - 1U);
            }
            for (i = 0U; i < copy; i++)
            {
                out[i] = (char)value[i];
            }
            out[copy] = '\0';
            return copy;
        }
        if ((value != NULL) &&
            (type == MOEPCB_BLE_ADV_TYPE_NAME_SHORT) &&
            (short_len == 0U))
        {
            short_len = value_len;
            if (short_len > sizeof(short_bytes))
            {
                short_len = (uint8_t)sizeof(short_bytes);
            }
            for (i = 0U; i < short_len; i++)
            {
                short_bytes[i] = value[i];
            }
        }
        pos = next;
    }

    if (short_len > 0U)
    {
        uint8_t copy = short_len;
        if (copy > (uint8_t)(out_size - 1U))
        {
            copy = (uint8_t)(out_size - 1U);
        }
        for (i = 0U; i < copy; i++)
        {
            out[i] = (char)short_bytes[i];
        }
        out[copy] = '\0';
        return copy;
    }
    return 0U;
}
