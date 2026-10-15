/*
 * BLE-only Peripheral diagnostic entry point for Cirno's external AT2401C
 * front end. USB is deliberately absent so PA11/PA12 can drive RXEN/TXEN.
 */
#include "ch32v20x.h"
#include "debug.h"

#include "moepcb_ble_wch.h"

int main(void)
{
    SystemCoreClockUpdate();
    Delay_Init();
    (void)MoEPCB_BleWchInit();

    for (;;)
    {
        MoEPCB_BleWchService(16U);
    }
}
