/* usb_hid_dap.h - glue between WCH USBFS device stack and CMSIS-DAP core
 * CH32V20x USBFS device driver based on openwch/ch32v20x EVT CompatibilityHID
 * https://github.com/openwch/ch32v20x
 */
#ifndef __USB_HID_DAP_H_
#define __USB_HID_DAP_H_

#include <stdint.h>

/* called from USB ISR: SET_REPORT control transfer completed */
void DAP_HID_SetReport(const uint8_t *buf, uint16_t len);

/* called from USB ISR: GET_REPORT control request, return response length */
uint16_t DAP_HID_GetReport(uint8_t *buf, uint16_t max_len);

/* main loop service: process pending EP1 OUT report, send response via EP2 IN */
void DAP_HID_Service(void);

#endif
