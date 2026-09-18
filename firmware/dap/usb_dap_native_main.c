/* Native USBFS + CMSIS-DAP isolation image.
 * The USB device, descriptors, endpoint buffers, and ISR are kept identical
 * to the known-good CompatibilityHID probe. Only the CMSIS-DAP core is linked.
 */
#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "DAP.h"

__attribute__ ((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

int main(void)
{
    SystemCoreClockUpdate();
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    while (1) {
        /* Keep the native probe USB state machine untouched while validating
         * that the CMSIS-DAP core can coexist in the image. */
    }
}
