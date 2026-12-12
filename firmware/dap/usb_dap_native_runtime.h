/* usb_dap_native_runtime.h - CMSIS-DAP runtime adapter over the native USBFS probe
 *
 * Reuses firmware/dap/usb_hid_probe_device.c (WCH CompatibilityHID USBFS driver,
 * https://github.com/openwch/ch32v20x) and usb_hid_probe_desc.c unchanged for the
 * USB transport. The adapter only supplies strong definitions of the weak hooks
 * declared in usb_hid_probe_device.h, turning HID reports into CMSIS-DAP commands.
 * CMSIS-DAP core from ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 */
#ifndef __USB_DAP_NATIVE_RUNTIME_H_
#define __USB_DAP_NATIVE_RUNTIME_H_

#include <stdint.h>

/* Process queued DAP requests and flush pending responses. Call from main loop.
 * Never performs USB register access from an interrupt context. */
void DAP_Native_Runtime_Service(void);

/* Number of EP1 OUT reports dropped because the request queue was full.
 * Useful for host-side diagnostics when debugging an image on hardware. */
uint32_t DAP_Native_Runtime_GetDroppedRequests(void);

/* 响应队列满导致的丢弃。改 DAP_PACKET_COUNT 时的判据：
 * 两个计数器只要有一个非零，就说明声明的流水线深度超过了实际能力。 */
uint32_t DAP_Native_Runtime_GetDroppedResponses(void);

/* Feed the strip what the probe is doing, from whichever transport the command
 * arrived on. Shared with the CMSIS-DAP v2 bulk transport
 * (firmware/dap/usb_dap_v2.c) so the two paths cannot drift apart. */
void DAP_Activity_Note(const uint8_t *request, uint16_t length);

#endif
