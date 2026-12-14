#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_device_id.h"

static uint8_t g_test_mac[6];
void MoEPCB_DeviceIdTestReadMac(uint8_t out[6])
{
    memcpy(out, g_test_mac, sizeof(g_test_mac));
}

int main(void)
{
    uint8_t id[6];
    char suffix[5];
    uint8_t zero[6] = {0};
    uint8_t ff[6] = {0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU};

    memcpy(g_test_mac, (uint8_t[]){0x12,0x34,0x56,0x78,0x9A,0xBC}, 6);
    assert(MoEPCB_DeviceIdRead(id) == 0);
    assert(memcmp(id, g_test_mac, 6) == 0);
    assert(MoEPCB_DeviceIdSuffix(id, suffix) == 0);
    assert(strcmp(suffix, "9ABC") == 0);
    assert(MoEPCB_DeviceIdSuffix(NULL, suffix) == -1);
    assert(MoEPCB_DeviceIdSuffix(id, NULL) == -1);
    assert(MoEPCB_DeviceIdRead(NULL) == -1);
    memcpy(g_test_mac, zero, 6);
    assert(MoEPCB_DeviceIdRead(id) == -1);
    memcpy(g_test_mac, ff, 6);
    assert(MoEPCB_DeviceIdRead(id) == -1);
    puts("moepcb_device_id host tests: PASS");
    return 0;
}
