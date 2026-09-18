#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"

__attribute__ ((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

int main(void)
{
    SystemCoreClockUpdate();
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    while (1) {
        /* USB control and endpoint requests are handled by the ISR. */
    }
}
