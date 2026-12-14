#include "moepcb_device_id.h"

#include <stddef.h>

#ifdef MOEPCB_DEVICE_ID_HOST_TEST
void MoEPCB_DeviceIdTestReadMac(uint8_t out[6]);
#endif

int MoEPCB_DeviceIdRead(uint8_t out[6])
{
    uint8_t i;
    uint8_t nonzero = 0U;
    uint8_t not_ff = 0U;

    if (out == NULL)
    {
        return -1;
    }
#ifdef MOEPCB_DEVICE_ID_HOST_TEST
    MoEPCB_DeviceIdTestReadMac(out);
#else
    /* Matches openwch/ch32v20x ch32v20x_flash.c:FLASH_GetMACAddress(). */
    const volatile uint32_t *uid = (const volatile uint32_t *)0x1FFFF7E8UL;
    uint32_t low = uid[0];
    uint32_t high = uid[1];
    out[0] = (uint8_t)low;
    out[1] = (uint8_t)(low >> 8U);
    out[2] = (uint8_t)(low >> 16U);
    out[3] = (uint8_t)(low >> 24U);
    out[4] = (uint8_t)high;
    out[5] = (uint8_t)(high >> 8U);
#endif
    for (i = 0U; i < 6U; ++i)
    {
        nonzero |= out[i];
        not_ff |= (uint8_t)~out[i];
    }
    return (nonzero != 0U && not_ff != 0U) ? 0 : -1;
}

int MoEPCB_DeviceIdSuffix(const uint8_t id[6], char out[5])
{
    static const char digits[] = "0123456789ABCDEF";
    uint8_t i;

    if (id == NULL || out == NULL)
    {
        return -1;
    }
    /* Match the existing BLE name's four hex digits: last two MAC bytes. */
    for (i = 0U; i < 2U; ++i)
    {
        uint8_t value = id[4U + i];
        out[i * 2U] = digits[value >> 4U];
        out[i * 2U + 1U] = digits[value & 0x0FU];
    }
    out[4] = '\0';
    return 0;
}
