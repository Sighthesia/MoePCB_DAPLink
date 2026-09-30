/* usb_dap_v2.h - CMSIS-DAP v2 (bulk) transport for the native USBFS probe
 *
 * Second interface of the composite device built by
 * firmware/dap/usb_hid_probe_desc.c. Interface 0 (EP1 OUT / EP2 IN, HID) is
 * the CMSIS-DAP v1 path and is not touched by this file; interface 1
 * (EP3 OUT / EP4 IN) carries the bare CMSIS-DAP command and reply that v2
 * standard hosts speak. See usb_dap_v2.c for why there is no framing header.
 */
#ifndef __USB_DAP_V2_H_
#define __USB_DAP_V2_H_

#include <stdint.h>

#ifdef __cplusplus
 extern "C" {
#endif

/* ISR hooks. Weak no-op defaults live in usb_hid_probe_device.c so that the
 * targets which do not build this file (usb-hid-probe, usb-dap-native, ...)
 * keep working unchanged; this module supplies the strong definitions.
 *
 * OnEp3Out is handed one raw EP3 packet, which is one whole DAP command. It may
 * only copy and set flags: it runs inside USBFS_IRQHandler. */
extern void USB_DAP_V2_OnEp3Out(const uint8_t *buf, uint16_t len);

/* OnBusReset runs from the USB reset branch of the driver. Only small scalar
 * state may be touched; the buffers are wiped by USB_DAP_V2_Service(). */
extern void USB_DAP_V2_OnBusReset(void);

/* Main-loop service: runs the pending command and puts the reply on EP4.
 * Never called from an interrupt. */
extern void USB_DAP_V2_Service(void);

/* v2 packets discarded because the command slot was already busy, because the
 * packet was empty or longer than DAP_PACKET_SIZE, or because the bus was reset
 * mid-command. Useful for host-side diagnostics when debugging on hardware. */
extern uint32_t USB_DAP_V2_GetDroppedPackets(void);

#ifdef __cplusplus
 }
#endif

#endif /* __USB_DAP_V2_H_ */
