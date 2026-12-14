#ifndef MOEPCB_DEVICE_ID_H
#define MOEPCB_DEVICE_ID_H

#include <stdint.h>

/* Read the factory-programmed six-byte identity used as the BLE MAC address.
 * The value is returned in the same byte order as FLASH_GetMACAddress(). */
int MoEPCB_DeviceIdRead(uint8_t out[6]);

/* Format the shared short identity suffix used by USB and BLE, four hex chars. */
int MoEPCB_DeviceIdSuffix(const uint8_t id[6], char out[5]);

#endif
