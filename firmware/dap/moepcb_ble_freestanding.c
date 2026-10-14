#include <stddef.h>

/* WCH's prebuilt BLE archive calls memcpy, while BLE links intentionally use
 * -nostdlib. Keep this tiny implementation in the BLE-only source boundary;
 * ordinary DAP/VCP images continue to use their existing runtime setup. */
void *memcpy(void *destination, const void *source, size_t length)
{
    unsigned char *dst = (unsigned char *)destination;
    const unsigned char *src = (const unsigned char *)source;
    size_t index;

    for (index = 0U; index < length; index++)
    {
        dst[index] = src[index];
    }
    return destination;
}

void *memset(void *destination, int value, size_t length)
{
    unsigned char *dst = (unsigned char *)destination;
    size_t index;

    for (index = 0U; index < length; index++)
    {
        dst[index] = (unsigned char)value;
    }
    return destination;
}
