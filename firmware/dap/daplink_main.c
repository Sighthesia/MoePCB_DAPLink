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
    DAP_Setup();

    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    while(1)
    {
        DAP_HID_Service();
    }
}
