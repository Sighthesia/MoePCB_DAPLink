/********************************** (C) COPYRIGHT *******************************
 * File Name          : usb_desc.c
 * Author             : WCH
 * Version            : V1.0.0
 * Date               : 2022/08/20
 * Description        : usb device descriptor,configuration descriptor,
 *                      string descriptors and other descriptors.
*********************************************************************************
* Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
* Attention: This software (modified or not) and binary are used for 
* microcontroller manufactured by Nanjing Qinheng Microelectronics.
*******************************************************************************/

#include "usb_hid_probe_desc.h"

#if defined(REIMU_CDC_VCP) && !defined(REIMU_DAP_V2)
#error "REIMU_CDC_VCP sits on top of REIMU_DAP_V2: the serial interface is numbered after the v2 bulk interface, so both must be defined together"
#endif

/* REIMU_MIDI_MODE means "the CMSIS-DAP v2 interface is not in this build": a
 * USB-MIDI function owns EP3/EP4 instead (usb_midi.h). It is defined on top of
 * REIMU_DAP_V2, because that macro is what wires the endpoint pair in the
 * driver, so the two cannot be told apart by REIMU_DAP_V2 alone.
 *   - it replaces the v2 interface descriptor, so nothing may point at string
 *     index 4's "CMSIS-DAP v2" name (that slot is reused for "Cirno MIDI");
 *   - everything below is written for the image shape that also carries the
 *     serial port, so the pair is required rather than optional.
 * Getting either wrong is a host-side "descriptor error", which is why both are
 * compile errors here. */
#if defined(REIMU_MIDI_MODE) && !defined(REIMU_DAP_V2)
#error "REIMU_MIDI_MODE replaces the CMSIS-DAP v2 bulk interface: it needs REIMU_DAP_V2 for the EP3/EP4 wiring and must be built with it"
#endif
#if defined(REIMU_MIDI_MODE) && !defined(REIMU_CDC_VCP)
#error "REIMU_MIDI_MODE is only defined for the MIDI image, which is the VCP image with EP3/EP4 repurposed; build it with REIMU_CDC_VCP"
#endif

/* Device Descriptor */
const uint8_t  MyDevDescr[] =
{
    0x12,                                               // bLength
    0x01,                                               // bDescriptorType (Device)
    0x10, 0x01,                                         // bcdUSB 1.10
    0x00,                                               // bDeviceClass (Use class information in the Interface Descriptors)
    0x00,                                               // bDeviceSubClass
    0x00,                                               // bDeviceProtocol
    DEF_USBD_UEP0_SIZE,                                 // bMaxPacketSize0
    (uint8_t)DEF_USB_VID, (uint8_t)(DEF_USB_VID >> 8),  // idVendor 0x1A86
    (uint8_t)DEF_USB_PID, (uint8_t)(DEF_USB_PID >> 8),  // idProduct 0xFE07
    0x00, DEF_IC_PRG_VER,                               // bcdDevice 1.00
    0x01,                                               // iManufacturer (String Index)
    0x02,                                               // iProduct (String Index)
    0x00,                                               // iSerialNumber: none on purpose.
                                                        // Every unit shares VID:PID
                                                        // 1a86:8019, so a fixed serial
                                                        // would collide as soon as two
                                                        // probes are attached. Select by
                                                        // cmsis_dap_vid_pid instead.
                                                        // MySerNumInfo stays defined for
                                                        // the other images' linker
                                                        // layout but is never referenced.
    0x01,                                               // bNumConfigurations 1
};

/* Configuration Descriptor.
 *
 * The array has an explicit length, not an inferred one: with `[]` the object
 * would have no size of its own and sizeof() would be whatever GCC's per-symbol
 * section alignment appended, so the compile-time total assertion below would
 * be pinned to a layout accident instead of to the byte count the host reads.
 * A declared length makes sizeof() exactly wTotalLength, and the linker copies
 * the whole object -- tail padding included -- into .text, so nothing beyond
 * wTotalLength is ever a copy of the next symbol's bytes. The length is per
 * branch, because the four images carry four different configurations. */
#if defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
#  if defined(REIMU_MIDI_MODE)
#    define MY_CFG_DESCR_LEN  195U
#  else
#    define MY_CFG_DESCR_LEN  130U
#  endif
#elif defined(REIMU_DAP_V2)
#  define MY_CFG_DESCR_LEN  64U
#else
#  define MY_CFG_DESCR_LEN  41U
#endif

/* The explicit length is `sizeof`, not decoration: the initializer below must
 * end exactly at MY_CFG_DESCR_LEN, or GCC zero-fills the remainder in silence
 * (an over-long array) or rejects the initializer outright (an over-short one).
 * The zero-fill case is the dangerous one -- it still links and still
 * enumerates -- so firmware/tools/check_cfg_desc.py also refuses a non-zero tail
 * after wTotalLength. */
const uint8_t  MyCfgDescr[MY_CFG_DESCR_LEN] =
{
    /* Configuration Descriptor */
    0x09,                           // bLength
    0x02,                           // bDescriptorType
#if defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
#if defined(REIMU_MIDI_MODE)
    /* 41 HID + 88 USB-MIDI (itemised where the MIDI branch starts) + 66 CDC
     * (IAD included) = 195. */
    0xC3, 0x00,                     // wTotalLength 195
    0x05,                           // bNumInterfaces 0=HID 1=AC 2=MS 3=CDC ctl 4=CDC data
#else
    0x82, 0x00,                     // wTotalLength 130: 41 HID + 23 v2 bulk + 66 CDC
    0x04,                           // bNumInterfaces 0=HID 1=v2 2=CDC ctl 3=CDC data
#endif
#elif defined(REIMU_DAP_V2)
    0x40, 0x00,                     // wTotalLength 64: 41 HID + 23 v2 bulk
    0x02,                           // bNumInterfaces
#else
    0x29, 0x00,                     // wTotalLength 41
    0x01,                           // bNumInterfaces
#endif
    0x01,                           // bConfigurationValue
    0x03,                           // iConfiguration (String Index)
    0x80,                           // bmAttributes Remote Wakeup
    0x23,                           // bMaxPower 70mA

    /* Interface Descriptor */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x00,                           // bInterfaceNumber 0
    0x00,                           // bAlternateSetting
    0x02,                           // bNumEndpoints 2
    0x03,                           // bInterfaceClass
    0x00,                           // bInterfaceSubClass
    0x00,                           // bInterfaceProtocol
    0x00,                           // iInterface (String Index)

    /* HID Descriptor */
    0x09,                           // bLength
    0x21,                           // bDescriptorType
    0x11, 0x01,                     // bcdHID
    0x00,                           // bCountryCode
    0x01,                           // bNumDescriptors
    0x22,                           // bDescriptorType
    DEF_USBD_REPORT_DESC_LEN & 0xFF, DEF_USBD_REPORT_DESC_LEN >> 8, // wDescriptorLength

    /* Endpoint Descriptor */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x01,                           // bEndpointAddress: OUT Endpoint 1
    0x03,                           // bmAttributes
    0x40, 0x00,                     // wMaxPacketSize
    0x01,                           // bInterval: 1mS

    /* Endpoint Descriptor */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x82,                           // bEndpointAddress: IN Endpoint 2
    0x03,                           // bmAttributes
    0x40, 0x00,                     // wMaxPacketSize
    0x01,                           // bInterval: 1mS

/* The two bulk transports are mutually exclusive by hardware: CMSIS-DAP v2 and
 * USB-MIDI both want EP3 OUT / EP4 IN, and the block has no third pair.
 * REIMU_MIDI_MODE therefore replaces the vendor interface rather than adding to
 * it. */
#ifdef REIMU_DAP_V2
#if !defined(REIMU_MIDI_MODE)
    /* Interface Descriptor 1: CMSIS-DAP v2, the bulk transport. Class 0xFF
     * vendor-specific, matching DAPLink's own descriptor, so a host
     * recognises the interface by the bulk endpoints rather than by a class
     * code. Reached through string index 4, "CMSIS-DAP v2".
     * 23 bytes on top of the 41 above, hence wTotalLength 0x40. */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x01,                           // bInterfaceNumber 1
    0x00,                           // bAlternateSetting
    0x02,                           // bNumEndpoints 2
    0xFF,                           // bInterfaceClass: vendor specific
    0x00,                           // bInterfaceSubClass
    0x00,                           // bInterfaceProtocol
    0x04,                           // iInterface: "CMSIS-DAP v2"

    /* Endpoint Descriptor: OUT 3, bulk, 64 bytes, no polling interval */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x03,                           // bEndpointAddress: OUT Endpoint 3
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk

    /* Endpoint Descriptor: IN 4, bulk, 64 bytes */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x84,                           // bEndpointAddress: IN Endpoint 4
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk
#else /* REIMU_MIDI_MODE */
    /* ---- USB-MIDI: interfaces 1 (Audio Control) and 2 (MIDIStreaming) ----
     *
     * Same endpoints, different class. EP3 OUT carries host -> device and
     * EP4 IN device -> host; this firmware only listens, but the topology is
     * declared in both directions because a MIDI function with a jack and no
     * pipe behind it is not what a host binds.
     *
     * This block deliberately mirrors what the Linux kernel's gadget MIDI
     * function emits (drivers/usb/gadget/function/f_midi.c, f_midi_bind()),
     * which is the smallest USB-MIDI function known to bind on a stock host:
     * one AC header with no terminals, one MS header, four jacks -- an
     * EXTERNAL/EMBEDDED pair per direction -- and one CS_ENDPOINT block per
     * pipe. Two earlier versions of this block were structurally invalid in
     * ways that enumerate cleanly and then simply never create a MIDI port, so
     * "looks complete" is not a criterion here; "is what a working driver
     * emits" is:
     *
     *   - an Element descriptor (subtype 0x04) sized 10 bytes. Table 6-5 makes
     *     bLength 10 + 2*p + n (p = bNrInputPins, n = bElCapsSize), i.e. 13 for
     *     one pin and one capability byte, so the 10-byte version had every
     *     field after bNrInputPins shifted by three. Removed rather than fixed:
     *     Linux does not emit one, and this chip filters and maps nothing, so
     *     the element carried no information.
     *   - four Audio Control terminals, one of which used 0x0203 as its
     *     wTerminalType. 0x0203 is a *microphone* input terminal; a terminal of
     *     that type may only appear as an INPUT_TERMINAL, and it was written
     *     into an OUTPUT_TERMINAL. Removed rather than retyped: MIDI 1.0 lets a
     *     MIDIStreaming interface stand on its own in the AC header's
     *     baInterfaceNr[] collection, which is all a MIDI-only host needs, and
     *     terminal types invented for "completeness" are exactly what a class
     *     driver rejects.
     *
     * Field definitions: USB Device Class Definition for MIDI Devices 1.0,
     * section 6.2 (class-specific Audio Control and MIDIStreaming
     * descriptors). https://usb.org/sites/default/files/midi10.pdf
     *
     * Byte budget on top of the 41 HID bytes above (the configuration header
     * carries the total, 195):
     *   9  Audio Control interface
     *   9  AC Interface Header (wTotalLength 0x09 = 9, header only)
     *   9  MIDIStreaming interface
     *   7  MS Interface Header (wTotalLength 0x25 = 37)
     *   6  MIDI IN Jack, EXTERNAL  (bJackID 1)
     *   9  MIDI OUT Jack, EMBEDDED (bJackID 2, source 1)
     *   6  MIDI IN Jack, EMBEDDED  (bJackID 3)
     *   9  MIDI OUT Jack, EXTERNAL (bJackID 4, source 3)
     *   7  Endpoint OUT 3
     *   5  CS Endpoint   (associated jack 3, EMBEDDED MIDI IN)
     *   7  Endpoint IN 4
     *   5  CS Endpoint   (associated jack 2, EMBEDDED MIDI OUT)
     *
     * 9 + 9 = 18 (Audio Control side) and
     * 9 + 7 + 6 + 9 + 6 + 9 + 7 + 5 + 7 + 5 = 63 (MIDIStreaming side), so this
     * block is 88 bytes and 41 + 88 + 66 = 195 in total. The serial block
     * below (IAD + 58 bytes of CDC descriptors) moves from interfaces 2/3 to
     * 3/4 to make room for it.
     */

    /* Interface 1: Audio Control. No endpoints: it exists to carry the header
     * that names interface 2 as its MIDIStreaming collection, which is how a
     * host walks this into the audio subsystem at all. */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x01,                           // bInterfaceNumber 1
    0x00,                           // bAlternateSetting: AC has no alternates
    0x00,                           // bNumEndpoints: descriptors only
    0x01,                           // bInterfaceClass: Audio
    0x01,                           // bInterfaceSubClass: Audio Control
    0x00,                           // bInterfaceProtocol: unused
    0x00,                           // iInterface: the product string names the device

    /* AC Interface Header, and nothing else in this interface.
     *
     * wTotalLength 9 is this header's own length: MIDI 1.0 section 6.1.2.1
     * defines the field as "combined length of this descriptor header and all
     * Jack and Element descriptors", which is exactly what an AC interface
     * carrying no terminals has. bInCollection/baInterfaceNr[] is what does the
     * work here: it names interface 2 as the MIDIStreaming interface this
     * control interface owns, and that is the whole link a host needs.
     *
     * Interface-layer conformance (the Audio Control interface may instead
     * carry terminals when the function is a general audio device) is not
     * needed for a MIDI-only function, and Linux's own gadget MIDI driver ships
     * the same 9-byte header with UAC_DT_AC_HEADER_SIZE(1) and no terminals. */
    0x09,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x01,                           // bDescriptorSubtype: HEADER
    0x00, 0x01,                     // bcdADC 1.00
    0x09, 0x00,                     // wTotalLength 9: the header, no terminals
    0x01,                           // bInCollection: one MIDIStreaming interface
    0x02,                           // baInterfaceNr[0]: interface 2

    /* Interface 2: MIDIStreaming, one alternate setting, two bulk endpoints.
     * Bulk needs no SET_INTERFACE, unlike an isochronous audio stream, so this
     * is the only setting. Named through string index 4: "Cirno MIDI" in this
     * image, not the v2 interface's name. */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x02,                           // bInterfaceNumber 2
    0x00,                           // bAlternateSetting
    0x02,                           // bNumEndpoints 2: one each way
    0x01,                           // bInterfaceClass: Audio
    0x03,                           // bInterfaceSubClass: MIDIStreaming
    0x00,                           // bInterfaceProtocol: unused
    0x04,                           // iInterface: "Cirno MIDI"

    /* MS Interface Header. Seven bytes: bLength, bDescriptorType,
     * bDescriptorSubtype, bcdMSC (2), wTotalLength (2). Unlike the AC header it
     * has no bInCollection list -- the interface count lives on the AC side.
     *
     * wTotalLength 37 (0x25) is the header's own 7 bytes plus every class-specific
     * descriptor that follows it in this interface: 6 + 9 + 6 + 9 for the four
     * jacks. That is the whole of section 6.1.2.2's definition -- "header plus
     * all Jack and Element descriptors" -- and it explicitly does NOT include
     * the two 5-byte CS_ENDPOINT blocks, nor the two plain endpoint descriptors
     * (which are USB's, not the class's). Adding the CS_ENDPOINT blocks here was
     * the earlier 42, and a driver that trusts the field then sees the last five
     * bytes of the MIDIStreaming interface as a trailing fragment.
     *
     * The jack order is the order Linux's f_midi_bind() emits and it is not
     * arbitrary: the host-to-device path is EXTERNAL IN -> EMBEDDED OUT and the
     * device-to-host path is EMBEDDED IN -> EXTERNAL OUT. The two CS_ENDPOINT
     * blocks at the bottom of this interface then point at the *embedded* jacks
     * (2 and 3), because an embedded jack is the one bound to a USB pipe. */
    0x07,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x01,                           // bDescriptorSubtype: MS_HEADER
    0x00, 0x01,                     // bcdMSC 1.00
    0x25, 0x00,                     // wTotalLength 37: header + 4 jacks

    /* MIDI IN Jack 1, EXTERNAL: the host's logical MIDI source port. It names no
     * source of its own -- an IN jack is where a stream begins. */
    0x06,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x02,                           // bDescriptorSubtype: MIDI_IN_JACK
    0x02,                           // bJackType: EXTERNAL
    0x01,                           // bJackID: 1
    0x00,                           // iJack: none

    /* MIDI OUT Jack 2, EMBEDDED, sourced from external jack 1 through pin 1:
     * the far end of the host-to-device path. This is the jack EP4 IN is
     * associated with and the one the device would send through; it is also the
     * jack whose existence makes jack 1 a routable source.
     * bLength 9: 3 header bytes + bJackType + bJackID + bNrInputPins + one
     * (baSourceID, baSourcePin) pair + iJack. */
    0x09,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x03,                           // bDescriptorSubtype: MIDI_OUT_JACK
    0x01,                           // bJackType: EMBEDDED
    0x02,                           // bJackID: 2
    0x01,                           // bNrInputPins: one source
    0x01,                           // baSourceID[0]: external IN jack 1
    0x01,                           // baSourcePin[0]: pin 1
    0x00,                           // iJack: none

    /* MIDI IN Jack 3, EMBEDDED: what actually arrives over EP3 OUT. The CS
     * endpoint block below names this jack, not jack 1: a pipe belongs to an
     * embedded jack by definition, and pointing the pipe at the external one
     * leaves the driver with a jack it will not attach an endpoint to. */
    0x06,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x02,                           // bDescriptorSubtype: MIDI_IN_JACK
    0x01,                           // bJackType: EMBEDDED
    0x03,                           // bJackID: 3
    0x00,                           // iJack: none

    /* MIDI OUT Jack 4, EXTERNAL, sourced from embedded jack 3 through pin 1:
     * closes the host-to-device path so the stream the host sends has somewhere
     * to land. */
    0x09,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x03,                           // bDescriptorSubtype: MIDI_OUT_JACK
    0x02,                           // bJackType: EXTERNAL
    0x04,                           // bJackID: 4
    0x01,                           // bNrInputPins: one source
    0x03,                           // baSourceID[0]: embedded IN jack 3
    0x01,                           // baSourcePin[0]: pin 1
    0x00,                           // iJack: none

    /* Endpoint OUT 3, bulk, 64 bytes = 16 USB-MIDI event packets. The
     * class-specific block that qualifies it comes immediately after, as MIDI
     * 1.0 section 6.2 requires -- the other order makes hosts bind the block
     * to whichever endpoint they met next, i.e. to nothing. */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x03,                           // bEndpointAddress: OUT Endpoint 3
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk

    /* CS Endpoint: the OUT pipe carries embedded jack 3 (EMBEDDED MIDI IN).
     * Without this block a host never opens the pipe, however well the jacks
     * are described. */
    0x05,                           // bLength
    0x25,                           // bDescriptorType (CS_ENDPOINT)
    0x01,                           // bDescriptorSubtype: MS_GENERAL
    0x01,                           // bNumEmbMIDIJack: one jack feeds this pipe
    0x03,                           // baAssocJackID[0]: embedded IN jack 3

    /* Endpoint IN 4, bulk, 64 bytes. */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x84,                           // bEndpointAddress: IN Endpoint 4
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk
    /* CS Endpoint: the IN pipe. Declared but never staged -- this firmware does
     * not send MIDI -- yet the descriptor claims the pipe, so it needs its
     * class-specific block or a host associates it with nothing.
     *
     * The associated entity is embedded jack 2 (EMBEDDED MIDI OUT): the entity
     * the reverse stream would leave through. Pairing direction matters -- an
     * IN pipe belongs to an embedded OUT jack, an OUT pipe to an embedded IN
     * jack -- and a mirrored pair makes the driver declare an endpoint for a
     * jack it has already mapped the other way round. */
    0x05,                           // bLength
    0x25,                           // bDescriptorType (CS_ENDPOINT)
    0x01,                           // bDescriptorSubtype: MS_GENERAL
    0x01,                           // bNumEmbMIDIJack: one jack reads this pipe
    0x02,                           // baAssocJackID[0]: embedded OUT jack 2

#endif /* REIMU_MIDI_MODE */
#endif /* REIMU_DAP_V2 */

#ifdef REIMU_CDC_VCP
    /* ---- virtual serial port: interfaces 2/3, endpoints 5/6/7 ----------
     *
     * 66 bytes on top of whatever is above, hence wTotalLength 0x82. In a MIDI
     * image the Audio pair takes interfaces 1 and 2, so this block moves to 3
     * and 4 and the total becomes 0xC3; only the numbers change, never the
     * bytes.
     *
     * The two CDC interfaces are wrapped in one Interface Association
     * Descriptor. It is not optional decoration: cdc_acm on Linux binds the
     * driver off the association's bFunctionClass/SubClass, and Windows'
     * CDC enumeration walks the same structure. A bare control interface
     * without an IAD still works for the HID and v2 paths, which is why
     * dropping this in changes nothing else in the device.
     */
    0x08,                           // bLength
    0x0B,                           // bDescriptorType (IAD)
#ifdef REIMU_MIDI_MODE
    /* The MIDI image's serial pair is interfaces 3 (control) and 4 (data): the
     * association is still two interfaces wide, it just starts later. */
    0x03,                           // bFirstInterface 3 (USB-MIDI takes 1 and 2)
    0x02,                           // bInterfaceCount 2: interfaces 3 and 4
#else
    0x02,                           // bFirstInterface 2
    0x02,                           // bInterfaceCount 2: interfaces 2 and 3
#endif
    0x02,                           // bFunctionClass: CDC
    0x02,                           // bFunctionSubClass: ACM
    0x01,                           // bFunctionProtocol: AT commands / no protocol
    0x00,                           // iFunction (named from its own interface)

    /* CDC control. Exactly one endpoint, the notification pipe. The interface
     * number is a literal because this file cannot include usb_cdc_acm.h (it
     * only has the descriptor header); usb_cdc_acm.h documents the same value
     * under the same #ifdef, and firmware/tools/check_cfg_desc.py checks the
     * descriptor side of that pair. */
#ifdef REIMU_MIDI_MODE
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x03,                           // bInterfaceNumber 3
#else
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x02,                           // bInterfaceNumber 2
#endif
    0x00,                           // bAlternateSetting
    0x01,                           // bNumEndpoints 1
    0x02,                           // bInterfaceClass: Communications
    0x02,                           // bInterfaceSubClass: Abstract (modem)
    0x01,                           // bInterfaceProtocol: AT commands (none used)
    0x05,                           // iInterface: string 5, "Cirno CMSIS-DAP"

    /* Header functional descriptor. wTotalLength is 0x0000 by PSTN1200 when an
     * IAD carries the association instead. */
    0x05,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x00,                           // bDescriptorSubtype (HEADER)
    0x10, 0x01,                     // bcdCDC 1.10

    /* Call management: no data-interface duty, data lives on the data
     * interface. */
    0x05,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x01,                           // bDescriptorSubtype (CALL_MANAGEMENT)
    0x00,                           // bmCapabilities: no call management
#ifdef REIMU_MIDI_MODE
    0x04,                           // bDataInterface: interface 4
#else
    0x03,                           // bDataInterface: interface 3
#endif

    /* Abstract Control Model: the device supports line coding and serial state,
     * which is what makes this a modem the host can open as a tty. */
    0x04,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x02,                           // bDescriptorSubtype (ACM)
    0x02,                           // bmCapabilities: line coding + serial state

    /* Union: the control interface controls the data interface. */
    0x05,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x06,                           // bDescriptorSubtype (UNION)
#ifdef REIMU_MIDI_MODE
    0x03,                           // bControlInterface: interface 3
    0x04,                           // bSubordinateInterface0: interface 4
#else
    0x02,                           // bControlInterface: interface 2
    0x03,                           // bSubordinateInterface0: interface 3
#endif

    /* Endpoint 7 IN, interrupt: SERIAL_STATE notifications (DTR, TX empty).
     * bInterval 10 ms is a suggestion; the host polls the bulk pipe and only
     * uses this for modem-state changes. */
    0x07,                           // bLength
    0x05,                           // bDescriptorType (Endpoint)
    0x87,                           // bEndpointAddress: IN Endpoint 7
    0x03,                           // bmAttributes: interrupt
    0x40, 0x00,                     // wMaxPacketSize
    0x0A,                           // bInterval 10 ms

    /* CDC data, the actual byte pipe. Class 0x0A is the data class and has to
     * match the union above or the association is malformed. */
#ifdef REIMU_MIDI_MODE
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x04,                           // bInterfaceNumber 4
#else
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x03,                           // bInterfaceNumber 3
#endif
    0x00,                           // bAlternateSetting
    0x02,                           // bNumEndpoints 2
    0x0A,                           // bInterfaceClass: CDC data
    0x00,                           // bInterfaceSubClass
    0x00,                           // bInterfaceProtocol
    0x00,                           // iInterface: the control interface names it

    /* Endpoint 5 OUT, bulk, 64 bytes: host -> bridge */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x05,                           // bEndpointAddress: OUT Endpoint 5
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk

    /* Endpoint 6 IN, bulk, 64 bytes: bridge -> host */
    0x07,                           // bLength
    0x05,                           // bDescriptorType
    0x86,                           // bEndpointAddress: IN Endpoint 6
    0x02,                           // bmAttributes: bulk
    0x40, 0x00,                     // wMaxPacketSize
    0x00,                           // bInterval: unused for bulk
#endif
};

/* The configuration descriptor is hand-counted and wTotalLength is the field
 * the host trusts, so a wrong byte count is the one mistake here that fails
 * silently in the source and loudly on the wire -- as a "descriptor error"
 * that names nothing useful. Pin it at compile time instead. The four totals
 * are 41 (HID alone), 64 (HID + v2), 130 (HID + v2 + CDC) and 195
 * (HID + USB-MIDI + CDC), the last of which is also its wTotalLength 0xC3.
 *
 * This assertion is only trustworthy because MyCfgDescr is declared with an
 * explicit length (MY_CFG_DESCR_LEN, above). An unsized array gets a size of its
 * own that includes GCC's per-symbol alignment, so sizeof() there reported a
 * number that happened to agree with wTotalLength once and would silently have
 * drifted on any edit that changed the trailing alignment. With the length
 * declared, sizeof(MyCfgDescr) == wTotalLength by construction and this
 * assertion checks that the two literals agree -- nothing about the
 * initializer's contents, which is why the ELF walk in
 * firmware/tools/check_cfg_desc.py still exists: it reads wTotalLength back out
 * of the built image and walks every descriptor inside it. */
#define DESCR_TOTAL_ASSERT(name, expected) \
    typedef char name[(sizeof(MyCfgDescr) == (expected)) ? 1 : -1]
#if defined(REIMU_MIDI_MODE)
DESCR_TOTAL_ASSERT(cfg_total_len_is_0xc3, 0xC3U);
#elif defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
DESCR_TOTAL_ASSERT(cfg_total_len_is_0x82, 0x82U);
#elif defined(REIMU_DAP_V2)
DESCR_TOTAL_ASSERT(cfg_total_len_is_0x40, 0x40U);
#else
DESCR_TOTAL_ASSERT(cfg_total_len_is_0x29, 0x29U);
#endif

/* HID Report Descriptor */
const uint8_t  MyHIDReportDesc[ ] =
{
    0x06, 0x00, 0xFF,               // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x01,                     // Usage (0x01)
    0xA1, 0x01,                     // Collection (Application)
    0x09, 0x02,                     //   Usage (0x02)
    0x26, 0xFF, 0x00,               //   Logical Maximum (255)
    0x75, 0x08,                     //   Report Size (8)
    0x15, 0x00,                     //   Logical Minimum (0)
    0x95, 0x40,                     //   Report Count (64)
    0x81, 0x06,                     //   Input (Data,Var,Rel,No Wrap,Linear,Preferred State,No Null Position)
    0x09, 0x02,                     //   Usage (0x02)
    0x15, 0x00,                     //   Logical Minimum (0)
    0x26, 0xFF, 0x00,               //   Logical Maximum (255)
    0x75, 0x08,                     //   Report Size (8)
    0x95, 0x40,                     //   Report Count (64)
    0x91, 0x06,                     //   Output (Data,Var,Rel,No Wrap,Linear,Preferred State,No Null Position,Non-volatile)
    0xC0,                           // End Collection
};

/* Language Descriptor */
const uint8_t  MyLangDescr[] =
{
    0x04, 0x03, 0x09, 0x04
};

/* Manufacturer Descriptor */
const uint8_t  MyManuInfo[] =
{
    0x0E, 0x03, 'w', 0, 'c', 0, 'h', 0, '.', 0, 'c', 0, 'n', 0
};

/* Product Information */
/* Must read "Cirno CMSIS-DAP": hosts show this in lsusb/pyocd list, and it is
 * the only human-readable probe identity now that iSerialNumber is 0.
 * "Cirno CMSIS-DAP" is 15 characters, so bLength = 2 + 2*15 = 0x20.
 * pyocd still recognises the probe (VID:PID 1a86:8019 is known); select it
 * with cmsis_dap_vid_pid, never by serial. */
const uint8_t  MyProdInfo[] =
{
    0x20, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'C', 0, 'M', 0, 'S', 0, 'I', 0, 'S', 0, '-', 0, 'D', 0, 'A', 0, 'P', 0
};

/* Serial Number Information */
const uint8_t  MySerNumInfo[] =
{
    0x16, 0x03, '0', 0, '1', 0, '2', 0, '3', 0, '4', 0, '5', 0
              , '6', 0, '7', 0, '8', 0, '9', 0
};

#if defined(REIMU_MIDI_MODE)
/* Interface 2 name, string index 4 -- the same slot "CMSIS-DAP v2" uses in the
 * probe image. "Cirno MIDI" is ten characters, so bLength = 2 + 2*10 = 0x16.
 * The two symbols are never linked together (the guards at the top of this file
 * forbid it), which is what lets one index mean two names. */
const uint8_t  MyMidiInfo[] =
{
    0x16, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'M', 0, 'I', 0, 'D', 0, 'I', 0
};
#elif defined(REIMU_DAP_V2)
/* Interface 1 name, string index 4. "CMSIS-DAP v2" is twelve characters, not
 * ten: bLength = 2 + 2*12 = 0x1A. Getting this wrong is silent in the source
 * and visible only on the wire -- a host would read a 22-byte descriptor
 * carrying 12 characters and take "CMSIS-DAP " for the name. The index is only
 * referenced by iInterface in the v2 interface descriptor, so adding it here
 * cannot move the indices the HID side uses (1 manufacturer, 2 product,
 * 3 serial). */
const uint8_t  MyDapV2Info[] =
{
    0x1A, 0x03, 'C', 0, 'M', 0, 'S', 0, 'I', 0, 'S', 0, '-', 0, 'D', 0, 'A', 0, 'P', 0, ' ', 0, 'v', 0, '2', 0
};
#endif

#ifdef REIMU_CDC_VCP
/* Interface name, string index 5. "Cirno CMSIS-DAP" is fifteen characters, so
 * bLength = 2 + 2*15 = 0x20. The count is the whole descriptor: a wrong value
 * is invisible here and shows up on the wire as a host reading past the array.
 * firmware/tools/check_cfg_desc.py checks it against the array on every build. */
const uint8_t  MyCdcInfo[] =
{
    0x20, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'C', 0, 'M', 0, 'S', 0, 'I', 0, 'S', 0, '-', 0, 'D', 0, 'A', 0, 'P', 0
};
#endif
