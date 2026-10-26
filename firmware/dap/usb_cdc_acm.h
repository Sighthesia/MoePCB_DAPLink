/* usb_cdc_acm.h - USB CDC-ACM (virtual serial port) class layer
 *
 * Reference: WCH's own composite example, shipped inside the same SDK revision
 * this firmware is pinned to --
 *   openwch/ch32v20x @ baef0054588f4826548429ff4e7a9257d752ef2f
 *   EVT/EXAM/USB/USBFS/DEVICE/SimulateCDC-HID/User/USB_Device/ch32v20x_usbfs_device.c
 * That file is the only in-tree precedent for CDC on this USBFS block, so the
 * endpoint layout, the SET_LINE_CODING/GET_LINE_CODING/SET_CONTROL_LINE_STATE
 * handling and the SERIAL_STATE notification all follow it rather than being
 * reinvented. CherryDAP was read for the *feature* list (its UART bridge) but
 * NOT for the transport: CherryDAP's DAP/Source/UART.c opens with
 *   #ifdef DAP_FW_V1
 *   #error "UART Communication Port not supported in DAP V1!"
 * meaning its UART rides inside CMSIS-DAP packets (commands 0x20..0x23) and
 * never appears as a serial port to the operating system. This file is the
 * other thing: a real /dev/ttyACMx that any terminal can open.
 *
 * Interface and endpoint budget on the CH32V208 USBFS block (EP0..EP7, 8 total):
 *
 *   EP0        control                     the whole device
 *   EP1 OUT    interface 0  HID    v1      CMSIS-DAP command
 *   EP2 IN     interface 0  HID    v1      CMSIS-DAP reply
 *   EP3 OUT    interface 1  vendor v2      CMSIS-DAP command
 *   EP4 IN     interface 1  vendor v2      CMSIS-DAP reply
 *   EP5 OUT    interface 3  CDC    data    host -> bridge
 *   EP6 IN     interface 3  CDC    data    bridge -> host
 *   EP7 IN     interface 2  CDC    ctl     SERIAL_STATE notification
 *
 * EP5/EP6/EP7 are the last three the hardware has, so this interface cannot be
 * added to an image that already uses all eight. Today nothing does: only
 * REIMU_DAP_V2 exists above and it stops at EP4.
 *
 * A REIMU_MIDI_MODE image takes EP3/EP4 away from the v2 transport for a
 * USB-MIDI function instead, which moves both CDC interfaces up by two
 * (2/3 -> 4/5). The endpoint assignments are unchanged; see usb_midi.h.
 *
 * Everything here is gated on REIMU_CDC_VCP so that images built without it
 * keep byte-identical descriptors and an unchanged interrupt handler, the same
 * contract REIMU_DAP_V2 follows.
 */
#ifdef REIMU_CDC_VCP

#ifndef REIMU_USB_CDC_ACM_H
#define REIMU_USB_CDC_ACM_H

/* Small scalar types let the shared framing policy also be host-tested without
 * pulling the target-only WCH device headers into the test executable. */
#include <stddef.h>
#ifdef USB_CDC_LINE_CODING_HOST_TEST
#include <stdint.h>
typedef struct __attribute__((packed))
{
    uint32_t dwDTERate;
    uint8_t  bCharFormat;
    uint8_t  bParityType;
    uint8_t  bDataBits;
} CDC_LINE_CODING;
#else
#include "ch32v20x.h"
#include "ch32v20x_usb.h"

/* Interface numbers. These are load-bearing: the class-request handler keys
 * off wIndex, because HID (interface 0) and CDC (interface 2) share the same
 * bRequest opcode space on endpoint 0 and only the recipient tells them apart.
 * They must stay equal to bInterfaceNumber in MyCfgDescr.
 *
 * A MIDI image inserts the two Audio class interfaces in front of the serial
 * pair, so the numbers move by two there; the vendor image keeps 2/3. The
 * descriptor in usb_hid_probe_desc.c has the same #ifdef, and nothing else may
 * hard-code either pair. */
/* These two have to match bInterfaceNumber in MyCfgDescr, one by one: the CDC
 * class requests are routed on wIndex (see USB_CDC_OnSetupClass), and
 * SERIAL_STATE notifications are addressed to DEF_USB_CDC_IF_CONTROL.
 * usb_hid_probe_desc.c cannot #include this header (it only has the descriptor
 * header), so its copy of the numbers is a literal -- firmware/tools/
 * check_cfg_desc.py checks the descriptor, not the header, and a mismatch shows
 * up as an unopened port rather than as a build error. */
#ifdef REIMU_MIDI_MODE
#define DEF_USB_CDC_IF_CONTROL   0x03U
#define DEF_USB_CDC_IF_DATA      0x04U
#else
#define DEF_USB_CDC_IF_CONTROL   0x02U
#define DEF_USB_CDC_IF_DATA      0x03U
#endif

/* CDC-ACM class-specific control requests, PSTN1200 section 6.3 / table 13.
 * The SDK's ch32v20x_usb.h already defines CDC_SET_LINE_CODING (0x20),
 * CDC_GET_LINE_CODING (0x21), CDC_SEND_BREAK (0x23) and the V24 modem-line
 * request, spelled CDC_SET_LINE_CTLSTE (0x22). Reuse those rather than
 * shadowing them -- redefining them here produced a warning in every file that
 * includes both headers, and a second copy of an opcode table is one more place
 * for the two to disagree. */
#define CDC_SET_CONTROL_LINE_STATE   CDC_SET_LINE_CTLSTE

/* Functional descriptor subtypes, PSTN1200 table 13. */
#define CDC_HEADER_FUNC   0x00U
#define CDC_CALL_MGMT     0x01U
#define CDC_ACM_FUNC      0x02U
#define CDC_UNION_FUNC    0x06U

/* bmControlLineState bits of SET_CONTROL_LINE_STATE's wValue. */
#define CDC_CONTROL_DTR   0x0001U
#define CDC_CONTROL_RTS   0x0002U

/* SERIAL_STATE notification, PSTN1200 table 13: bNotificationType 0x20 with two
 * data bytes, the modem/line status registers of a 16550. */
#define CDC_SERIAL_STATE_NOTIFY  0x20U
#define CDC_NOTIFY_PACKET_SIZE   10U

/* The SET_LINE_CODING payload is exactly seven bytes on the wire; the eighth
 * byte the SDK stores (Uart.Com_Cfg[7]) is its own RX timeout, not host data,
 * and is deliberately absent here. */
typedef struct __attribute__((packed))
{
    uint32_t dwDTERate;   /* little endian, bits per second */
    uint8_t  bCharFormat; /* 0 = 1 stop bit, 1 = 1.5, 2 = 2 */
    uint8_t  bParityType; /* 0 none, 1 odd, 2 even, 3 mark, 4 space */
    uint8_t  bDataBits;   /* 5, 6, 7, 8, 16 */
} CDC_LINE_CODING;
#endif

/* The UART bridge supports only nonzero baud, 8 data bits, parity none/odd/even,
 * and the three stop formats represented by CDC. Keep this policy shared by
 * the control request path and the hardware bridge. */
static inline uint8_t USB_CDC_LineCodingSupported(const CDC_LINE_CODING *cfg)
{
    return (uint8_t)(cfg != NULL
        && cfg->dwDTERate != 0UL
        && cfg->bDataBits == 8U
        && cfg->bCharFormat <= 2U
        && cfg->bParityType <= 2U);
}

static inline uint8_t USB_CDC_LineCodingGenerationStable(uint32_t before,
                                                          uint32_t after)
{
    return (uint8_t)((before == after) && ((before & 1U) == 0U));
}

#define CDC_LINE_CODING_SIZE  7U

/* Returned by USB_CDC_OnSetupClass() for a request this device will not honour
 * on the given interface. The driver turns it into a STALL. */
#define CDC_SETUP_STALL  0xFFFFU

/* ---- application (bridge) side ------------------------------------------- */

/* Called from the main loop. Moves queued bytes onto EP6 and publishes any
 * pending modem-state change on EP7. Safe to call when the host has not
 * configured the device yet: it then does nothing. */
extern void USB_CDC_Service(void);

/* bridge -> host. Never blocks: appends what fits into the TX ring and returns
 * how many bytes it took, so a caller with a large burst can push the
 * remainder on the next pass instead of spinning here. */
extern uint16_t USB_CDC_PushTx(const uint8_t *buf, uint16_t len);

/* host -> bridge. Copies out of the RX ring; returns how many bytes were
 * available. Zero means the host has sent nothing yet. */
extern uint16_t USB_CDC_RxTake(uint8_t *buf, uint16_t max_len);

/* True once every queued byte has been handed to the host. Used to decide
 * whether a line coding change can safely reconfigure the UART. */
extern uint8_t USB_CDC_IsTxDrained(void);

extern uint8_t USB_CDC_GetDtr(void);
extern uint8_t USB_CDC_GetRts(void);

/* SET_LINE_CODING as the host last asked for it. The class layer deliberately
 * knows nothing about serial hardware: the bridge polls these and decides what
 * to do with a coding change, which keeps the dependency one way. */
extern void    USB_CDC_GetLineCoding(CDC_LINE_CODING *cfg);

/* Returns a consistent coding snapshot and its publication generation.
 * The generation remains unchanged across USB bus resets; a reset clears DTR/
 * RTS and transport queues, but does not discard an accepted UART coding. */
extern uint8_t USB_CDC_GetLineCodingSnapshot(CDC_LINE_CODING *cfg,
                                              uint32_t *generation);

/* Host bytes refused because the CDC receive ring could not drain fast enough.
 * Diagnostics only. */
extern uint32_t USB_CDC_GetDroppedBytes(void);

/* ---- hooks, called by usb_hid_probe_device.c ----------------------------- */

/* SETUP stage. Fills *reply (at most max_len bytes) for an IN request and
 * returns how many bytes were staged, or CDC_SETUP_STALL. For a no-data request
 * returns 0. */
extern uint16_t USB_CDC_OnSetupClass(uint8_t *reply, uint16_t max_len);

/* OUT data stage: the seven payload bytes of SET_LINE_CODING have landed in
 * USBFS_EP0_Buf. */
extern void USB_CDC_OnSetupOutData(void);

/* ENDPOINT OUT interrupt: one host packet arrived on EP5. */
extern void USB_CDC_OnEp5Out(const uint8_t *buf, uint16_t len);

/* Bus reset. Published as a scalar only; the service loop clears the rings. */
extern void USB_CDC_OnBusReset(void);

#endif /* REIMU_USB_CDC_ACM_H */
#endif /* REIMU_CDC_VCP */
