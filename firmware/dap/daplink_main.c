/* daplink_main.c - ReimuMoePCB CMSIS-DAP firmware entry
 * CMSIS-DAP core: ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 * USB driver base: openwch/ch32v20x EVT
 * https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "ch32v20x_usbfs_device.h"
#include "usb_hid_dap.h"
#include "DAP.h"

int main(void)
{
    SystemCoreClockUpdate();
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    /* Start USB before touching the SWD GPIO path. USB enumeration must remain
     * available even if board-specific DAP setup is later changed. */
#ifndef REIMU_SKIP_DAP_SETUP
    DAP_Setup();
#endif

    while(1)
    {
        DAP_HID_Service();
    }
}
