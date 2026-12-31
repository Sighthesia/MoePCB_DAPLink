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
#ifdef MOEPCB_RUNTIME_DEVICE_ID
#include "moepcb_device_id.h"
#endif

#ifdef REIMU_DUAL_TRANSPORT
/* The active personality is the one thing this file cannot decide for itself:
 * both configurations and both index-4 names are compiled in and the run time
 * picks between them (usb_personality.h). */
#include "usb_personality.h"
#endif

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

/* REIMU_DUAL_TRANSPORT is the one image that carries BOTH personalities and
 * picks between them at run time (usb_personality.h): the panel key's >= 3 s
 * tier re-enumerates the device as a CMSIS-DAP v2 probe or as a USB-MIDI
 * device.
 *
 * It is deliberately NOT a combination of the two single-personality macros:
 *   - REIMU_MIDI_MODE means "there is no v2 interface in this build". Here
 *     there are two configurations, so defining it would delete the descriptor
 *     the run time is supposed to be able to select.
 *   - it still needs REIMU_DAP_V2 and REIMU_CDC_VCP, because the EP3/EP4
 *     wiring and the serial interface numbering are properties of the image,
 *     not of the personality.
 * Both single-personality images therefore still build alone, unchanged, and
 * the pair below is refused so nobody has to reason about a third meaning. */
#ifdef REIMU_DUAL_TRANSPORT
#  if defined(REIMU_MIDI_MODE)
#    error "REIMU_DUAL_TRANSPORT already switches at run time: do not combine it with REIMU_MIDI_MODE, which means a single MIDI personality with no v2 interface"
#  endif
#  if !defined(REIMU_DAP_V2) || !defined(REIMU_CDC_VCP)
#    error "REIMU_DUAL_TRANSPORT carries the CMSIS-DAP v2 and USB-MIDI personalities on the VCP image's endpoints: build it with REIMU_DAP_V2 and REIMU_CDC_VCP"
#  endif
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
#ifdef MOEPCB_RUNTIME_DEVICE_ID
    0x03, /* Factory MAC encoded before USB attach */
#else
    0x00,
#endif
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
 * branch, because the images carry different configurations.
 *
 * Why there are three copies of the same table in this file
 * ---------------------------------------------------------
 * The initializer of every array is one of the four BYTES_* macros below, built
 * from three block macros: the HID interface, the EP3/EP4 interface(s), and the
 * serial port. The two configurations a dual image serves differ only in which
 * EP3/EP4 block is spliced in and how the serial block is numbered -- which is
 * why one source can produce both, and why the dual image's DAP configuration
 * is byte-for-byte the probe image's and its MIDI configuration byte-for-byte
 * the MIDI image's. They cannot drift: they are the same macro.
 *   - MyCfgDescr        every single-personality image (the object that existed
 *                       before this file grew a second shape); the #if below
 *                       picks the initializer per build, so no image gained a
 *                       byte.
 *   - MyCfgDescrDapV2   dual image only: HID + CMSIS-DAP v2 + CDC (130 bytes)
 *   - MyCfgDescrMidi    dual image only: HID + Audio Control + MIDIStreaming +
 *                       CDC (195 bytes)
 *
 * A preprocessor branch over the whole initializer -- not inside it. An `#if`
 * inside the byte list is a branch in the one place a mistake is invisible: the
 * compiler cannot report that the wrong arm was taken, and neither can a review
 * of a 195-line table. Whole-file arms are checked by the declared length and by
 * the compile-time assertion below, per configuration.
 *
 * The sub-blocks are itemised a few bytes per line (with every sub-block's length
 * written in the comment above it), not one byte per line: 195 single-byte lines
 * with the byte's meaning in a trailing comment is what the first version of
 * this file looked like, and it is unreadable at exactly the moment it matters. */
/* HID interface block: bytes 0x09..0x28, identical in every configuration. The
 * HID descriptor the EP0 code serves separately lives at offset 18 inside it. */
#define MY_CFG_DESCR_HID_BLOCK                                                 \
    0x09, 0x04, 0x00, 0x00, 0x02, 0x03, 0x00, 0x00, 0x00,   /* interface 0, HID */ \
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22,               /* HID descriptor      */ \
              DEF_USBD_REPORT_DESC_LEN & 0xFF, DEF_USBD_REPORT_DESC_LEN >> 8, \
    0x07, 0x05, 0x01, 0x03, 0x40, 0x00, 0x01,               /* EP1 OUT, interrupt  */ \
    0x07, 0x05, 0x82, 0x03, 0x40, 0x00, 0x01                /* EP2 IN, interrupt   */

/* ---- the two bulk transports ------------------------------------------------
 * Mutually exclusive by hardware: CMSIS-DAP v2 and USB-MIDI both want EP3 OUT /
 * EP4 IN and the block has no third pair (DEF_UEP_NUM is 8 and EP0..EP7 are all
 * spoken for). So a configuration carries one of these blocks, never both.
 *
 * The DAP one is 23 bytes and keeps wTotalLength 0x40 with HID alone, 0x82 with
 * the serial port. Class 0xFF vendor-specific, matching DAPLink's own
 * descriptor, so a host recognises the interface by its bulk endpoints rather
 * than by a class code; it is named through string index 4, "CMSIS-DAP v2". */

/* Interface 1: CMSIS-DAP v2, the bulk transport. */
#define MY_CFG_DESCR_DAP_V2_BLOCK                                              \
    0x09, 0x04, 0x01, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x04,   /* interface 1, vendor */ \
    0x07, 0x05, 0x03, 0x02, 0x40, 0x00, 0x00,               /* EP3 OUT, bulk       */ \
    0x07, 0x05, 0x84, 0x02, 0x40, 0x00, 0x00                /* EP4 IN, bulk        */

/* The MIDI one is 88 bytes (interfaces 1 and 2, addresses 0x29..0x80).
 *
 * Same endpoints, different class. EP3 OUT carries host -> device and EP4 IN
 * device -> host; this firmware only listens, but both directions are declared
 * because a MIDI function with a jack and no pipe behind it is not what a host
 * binds.
 *
 * This block deliberately mirrors what the Linux kernel's gadget MIDI function
 * emits (drivers/usb/gadget/function/f_midi.c, f_midi_bind()), which is the
 * smallest USB-MIDI function known to bind on a stock host: one Audio Control
 * header with no terminals, one MIDIStreaming header, four jacks -- an
 * EXTERNAL/EMBEDDED pair per direction -- and one CS_ENDPOINT block per pipe.
 * Two earlier versions of this block were structurally invalid in ways that
 * enumerate cleanly and then simply never create a MIDI port, so "looks
 * complete" is not a criterion here; "is what a working driver emits" is:
 *
 *   - an Element descriptor (subtype 0x04) sized 10 bytes. Table 6-5 makes
 *     bLength 10 + 2*p + n (p = bNrInputPins, n = bElCapsSize), i.e. 13 for one
 *     pin and one capability byte, so the 10-byte version had every field after
 *     bNrInputPins shifted by three. Removed rather than fixed: Linux does not
 *     emit one, and this chip filters and maps nothing, so the element carried
 *     no information.
 *   - four Audio Control terminals, one of which used 0x0203 as its
 *     wTerminalType. 0x0203 is a *microphone* input terminal; a terminal of that
 *     type may only appear as an INPUT_TERMINAL, and it was written into an
 *     OUTPUT_TERMINAL. Removed rather than retyped: MIDI 1.0 lets a
 *     MIDIStreaming interface stand on its own in the AC header's
 *     baInterfaceNr[] collection, which is all a MIDI-only host needs, and
 *     terminal types invented for "completeness" are exactly what a class
 *     driver rejects.
 *
 * Field definitions: USB Device Class Definition for MIDI Devices 1.0, section
 * 6.2 (class-specific Audio Control and MIDIStreaming descriptors).
 * https://usb.org/sites/default/files/midi10.pdf
 *
 * Byte budget on top of the 41 HID bytes (the configuration header carries the
 * total, 195):
 *    9  Audio Control interface
 *    9  AC Interface Header (wTotalLength 9 = the header, no terminals)
 *    9  MIDIStreaming interface
 *    7  MS Interface Header (wTotalLength 37)
 *    6  MIDI IN Jack, EXTERNAL  (bJackID 1)
 *    9  MIDI OUT Jack, EMBEDDED (bJackID 2, source 1)
 *    6  MIDI IN Jack, EMBEDDED  (bJackID 3)
 *    9  MIDI OUT Jack, EXTERNAL (bJackID 4, source 3)
 *    7  Endpoint OUT 3
 *    5  CS Endpoint   (associated jack 3, EMBEDDED MIDI IN)
 *    7  Endpoint IN 4
 *    5  CS Endpoint   (associated jack 2, EMBEDDED MIDI OUT)
 * 9 + 9 = 18 (Audio Control side) and
 * 9 + 7 + 6 + 9 + 6 + 9 + 7 + 5 + 7 + 5 = 63 (MIDIStreaming side), so this
 * block is 88 bytes and 41 + 88 + 66 = 195 in total. The serial block below
 * (IAD + 58 bytes of CDC descriptors) then moves from interfaces 2/3 to 3/4 to
 * make room for it.
 *
 * Because it is long, the bytes are itemised per descriptor rather than one per
 * line. Byte counts of every sub-block are written above each one. */
#define MY_CFG_DESCR_MIDI_BLOCK                                                \
    /* interface 1: Audio Control, 9 bytes, no endpoints. It exists to carry   \
     * the header that names interface 2 as its MIDIStreaming collection,      \
     * which is how a host walks this into the audio subsystem at all. */      \
    0x09, 0x04, 0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00,                     \
    /* AC Interface Header, 9 bytes, and nothing else in this interface.       \
     * wTotalLength 9 is its own length: MIDI 1.0 section 6.1.2.1 defines the   \
     * field as "combined length of this descriptor header and all Jack and     \
     * Element descriptors", which is exactly what an AC interface carrying no  \
     * terminals has. bInCollection/baInterfaceNr[] names interface 2 as the   \
     * MIDIStreaming interface this control interface owns, and that is the     \
     * whole link a host needs. Terminal-layer conformance (an AC interface     \
     * may carry terminals when the function is a general audio device) is not  \
     * needed for a MIDI-only function, and Linux's own gadget MIDI driver      \
     * ships the same 9-byte header with UAC_DT_AC_HEADER_SIZE(1), no           \
     * terminals. */                                                           \
    0x09, 0x24, 0x01, 0x00, 0x01, 0x09, 0x00, 0x01, 0x02,                     \
    /* interface 2: MIDIStreaming, one alternate setting, two bulk endpoints.  \
     * Bulk needs no SET_INTERFACE, unlike an isochronous audio stream, so this \
     * is the only setting. Named through string index 4: "Cirno MIDI" in this  \
     * personality, never the v2 interface's name. */                          \
    0x09, 0x04, 0x02, 0x00, 0x02, 0x01, 0x03, 0x00, 0x04,                     \
    /* MS Interface Header, 7 bytes. Unlike the AC header it has no            \
     * bInCollection list -- the interface count lives on the AC side.         \
     * wTotalLength 37 (0x25) is the header's own 7 bytes plus every           \
     * class-specific descriptor that follows it in this interface: 6 + 9 + 6  \
     * + 9 for the four jacks. That is section 6.1.2.2's definition ("header   \
     * plus all Jack and Element descriptors") and it explicitly does NOT      \
     * include the two 5-byte CS_ENDPOINT blocks, nor the two plain endpoint    \
     * descriptors. Adding the CS_ENDPOINT blocks here was the earlier 42, and  \
     * a driver that trusts the field then sees the last five bytes of the     \
     * MIDIStreaming interface as a trailing fragment. */                      \
    0x07, 0x24, 0x01, 0x00, 0x01, 0x25, 0x00,                                 \
    /* MIDI IN Jack 1, EXTERNAL, 6 bytes: the host's logical MIDI source       \
     * port. It names no source of its own -- an IN jack is where a stream      \
     * begins. */                                                              \
    0x06, 0x24, 0x02, 0x02, 0x01, 0x00,                                       \
    /* MIDI OUT Jack 2, EMBEDDED, 9 bytes, sourced from external jack 1        \
     * through pin 1. It is the jack EP4 IN is associated with, i.e. the far    \
     * end of the device-to-host path. bLength 9 = 3 header bytes + bJackType   \
     * + bJackID + bNrInputPins + one (baSourceID, baSourcePin) pair +          \
     * iJack. */                                                               \
    0x09, 0x24, 0x03, 0x01, 0x02, 0x01, 0x01, 0x01, 0x00,                     \
    /* MIDI IN Jack 3, EMBEDDED, 6 bytes: what actually arrives over EP3 OUT.  \
     * The CS endpoint block below names this jack, not jack 1: a pipe belongs  \
     * to an embedded jack by definition, and pointing the pipe at the          \
     * external one leaves the driver with a jack it will not attach an         \
     * endpoint to. */                                                          \
    0x06, 0x24, 0x02, 0x01, 0x03, 0x00,                                       \
    /* MIDI OUT Jack 4, EXTERNAL, 9 bytes, sourced from embedded jack 3        \
     * through pin 1: closes the host-to-device path so the stream the host     \
     * sends has somewhere to land. */                                         \
    0x09, 0x24, 0x03, 0x02, 0x04, 0x01, 0x03, 0x01, 0x00,                     \
    /* Endpoint OUT 3, bulk, 64 bytes = 16 USB-MIDI event packets. The         \
     * class-specific block that qualifies it comes immediately after, as MIDI  \
     * 1.0 section 6.2 requires -- the other order makes hosts bind the block   \
     * to whichever endpoint they met next, i.e. to nothing. */                 \
    0x07, 0x05, 0x03, 0x02, 0x40, 0x00, 0x00,                                 \
    /* CS Endpoint, 5 bytes: the OUT pipe carries embedded jack 3 (EMBEDDED    \
     * MIDI IN). Without this block a host never opens the pipe, however well   \
     * the jacks are described. */                                              \
    0x05, 0x25, 0x01, 0x01, 0x03,                                             \
    /* Endpoint IN 4, bulk, 64 bytes. */                                       \
    0x07, 0x05, 0x84, 0x02, 0x40, 0x00, 0x00,                                 \
    /* CS Endpoint, 5 bytes: the IN pipe. Declared but never staged -- this    \
     * firmware does not send MIDI -- yet the descriptor claims the pipe, so    \
     * it needs its class-specific block or a host associates it with nothing.  \
     * The associated entity is embedded jack 2 (EMBEDDED MIDI OUT), the        \
     * entity the reverse stream would leave through. Pairing direction         \
     * matters: an IN pipe belongs to an embedded OUT jack, an OUT pipe to an   \
     * embedded IN jack, and a mirrored pair makes the driver declare an        \
     * endpoint for a jack it has already mapped the other way round. */        \
    0x05, 0x25, 0x01, 0x01, 0x02

/* ---- the serial port -------------------------------------------------------
 * 66 bytes (IAD + 58 bytes of CDC descriptors), endpoints 5/6/7.
 *
 * The two CDC interfaces are wrapped in one Interface Association Descriptor.
 * It is not optional decoration: cdc_acm on Linux binds the driver off the
 * association's bFunctionClass/SubClass, and Windows' CDC enumeration walks the
 * same structure. A bare control interface without an IAD still works for the
 * HID and v2 paths, which is why dropping this in changes nothing else in the
 * device.
 *
 * In a MIDI configuration the Audio pair takes interfaces 1 and 2, so this block
 * moves to 3 and 4 and bFirstInterface/bDataInterface/UNION follow: only the
 * numbers change, never the bytes. That is the single argument -- first_ctl --
 * of the macro; the two configurations differ in nothing else.
 *
 * The interface numbers are literals because this file cannot include
 * usb_cdc_acm.h (it only has the descriptor header); usb_cdc_acm.h documents the
 * same values under the same #ifdef, and firmware/tools/check_cfg_desc.py checks
 * the descriptor side of that pair. */
#define MY_CFG_DESCR_CDC_BLOCK(first_ctl)                                      \
    /* IAD, 8 bytes: two interfaces wide, starting at first_ctl. */            \
    0x08, 0x0B, (first_ctl), 0x02, 0x02, 0x02, 0x01, 0x00,                     \
    /* CDC control, 9 bytes: one endpoint, the notification pipe. */           \
    0x09, 0x04, (first_ctl), 0x00, 0x01, 0x02, 0x02, 0x01, 0x05,               \
    /* Header functional descriptor, 5 bytes. wTotalLength is 0x0000 by         \
     * PSTN1200 when an IAD carries the association instead. */                 \
    0x05, 0x24, 0x00, 0x10, 0x01,                                             \
    /* Call management, 5 bytes: no data-interface duty, data lives on the     \
     * data interface. */                                                      \
    0x05, 0x24, 0x01, 0x00, (first_ctl + 1),                                   \
    /* Abstract Control Model, 4 bytes: the device supports line coding and    \
     * serial state, which is what makes this a modem the host can open as a    \
     * tty. */                                                                 \
    0x04, 0x24, 0x02, 0x02,                                                   \
    /* Union, 5 bytes: the control interface controls the data interface. */    \
    0x05, 0x24, 0x06, (first_ctl), (first_ctl + 1),                            \
    /* Endpoint 7 IN, interrupt, 7 bytes: SERIAL_STATE notifications (DTR, TX   \
     * empty). bInterval 10 ms is a suggestion; the host polls the bulk pipe    \
     * and only uses this for modem-state changes. */                           \
    0x07, 0x05, 0x87, 0x03, 0x40, 0x00, 0x0A,                                 \
    /* CDC data, 9 bytes: the actual byte pipe. Class 0x0A is the data class    \
     * and has to match the union above or the association is malformed. */      \
    0x09, 0x04, (first_ctl + 1), 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,            \
    /* Endpoint 5 OUT, bulk, 64 bytes: host -> bridge. */                      \
    0x07, 0x05, 0x05, 0x02, 0x40, 0x00, 0x00,                                 \
    /* Endpoint 6 IN, bulk, 64 bytes: bridge -> host. */                       \
    0x07, 0x05, 0x86, 0x02, 0x40, 0x00, 0x00

/* ---- the two configurations, spelled out from the three blocks ------------
 *
 * The configuration header (9 bytes) names wTotalLength and bNumInterfaces,
 * which are the only numbers that depend on the choice of blocks. Everything
 * after it is a splice. */
#define BYTES_DAP_V2_CDC                                                       \
    /* 41 HID + 23 v2 bulk + 66 CDC = 130; interfaces 0=HID 1=v2 2=CDC 3=data */ \
    0x09, 0x02, 0x82, 0x00, 0x04, 0x01, 0x03, 0x80, 0x23,                     \
    MY_CFG_DESCR_HID_BLOCK,                                                    \
    MY_CFG_DESCR_DAP_V2_BLOCK,                                                 \
    MY_CFG_DESCR_CDC_BLOCK(0x02)

#define BYTES_MIDI_CDC                                                         \
    /* 41 HID + 88 USB-MIDI + 66 CDC = 195; interfaces 0=HID 1=AC 2=MS          \
     * 3=CDC control 4=CDC data */                                             \
    0x09, 0x02, 0xC3, 0x00, 0x05, 0x01, 0x03, 0x80, 0x23,                     \
    MY_CFG_DESCR_HID_BLOCK,                                                    \
    MY_CFG_DESCR_MIDI_BLOCK,                                                   \
    MY_CFG_DESCR_CDC_BLOCK(0x03)

/* ---- HID only and HID + v2, the two images that build without a serial port -
 *
 * Same three blocks with the serial one left out. They exist so those images
 * keep exactly one initializer path; MY_CFG_DESCR_LEN below gives them 41 and
 * 64 bytes. */
#define BYTES_HID_ONLY                                                         \
    /* 41: HID alone. */                                                       \
    0x09, 0x02, 0x29, 0x00, 0x01, 0x01, 0x03, 0x80, 0x23,                     \
    MY_CFG_DESCR_HID_BLOCK

#define BYTES_DAP_V2                                                           \
    /* 64: HID + v2 bulk. */                                                   \
    0x09, 0x02, 0x40, 0x00, 0x02, 0x01, 0x03, 0x80, 0x23,                     \
    MY_CFG_DESCR_HID_BLOCK,                                                    \
    MY_CFG_DESCR_DAP_V2_BLOCK

/* The length of each configuration, per image shape and per dual personality. */
#if defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
#  if defined(REIMU_MIDI_MODE)
#    define MY_CFG_DESCR_LEN  195U
#  elif defined(REIMU_DUAL_TRANSPORT)
#    define MY_CFG_DESCR_DAP_V2_LEN  130U
#    define MY_CFG_DESCR_MIDI_LEN    195U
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
#if defined(REIMU_DUAL_TRANSPORT)
/* Dual image: both personalities, both arrays, both assertions. `MyCfgDescr`
 * survives only as the descriptor of the personality the device BOOTS in (DAP
 * v2), which is what a single-personality reference in this image means; the run
 * time goes through USB_Descriptor_Config() (bottom of this file). */
const uint8_t  MyCfgDescrDapV2[MY_CFG_DESCR_DAP_V2_LEN] = { BYTES_DAP_V2_CDC };
const uint8_t  MyCfgDescrMidi[MY_CFG_DESCR_MIDI_LEN]     = { BYTES_MIDI_CDC };
#define MyCfgDescr  MyCfgDescrDapV2
#elif defined(REIMU_MIDI_MODE)
const uint8_t  MyCfgDescr[MY_CFG_DESCR_LEN] = { BYTES_MIDI_CDC };
#elif defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
const uint8_t  MyCfgDescr[MY_CFG_DESCR_LEN] = { BYTES_DAP_V2_CDC };
#elif defined(REIMU_DAP_V2)
const uint8_t  MyCfgDescr[MY_CFG_DESCR_LEN] = { BYTES_DAP_V2 };
#else
const uint8_t  MyCfgDescr[MY_CFG_DESCR_LEN] = { BYTES_HID_ONLY };
#endif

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
#if defined(REIMU_DUAL_TRANSPORT)
/* Two configurations in one image, so two assertions with their own names. One
 * assertion over "whichever array is current" would check the DAP table and
 * never look at the MIDI one -- and the MIDI table is the one a future edit is
 * most likely to break, because it renumbers every serial interface by one. */
typedef char cfg_dap_v2_total_len_is_0x82[(sizeof(MyCfgDescrDapV2) == 0x82U) ? 1 : -1];
typedef char cfg_midi_total_len_is_0xc3[(sizeof(MyCfgDescrMidi) == 0xC3U) ? 1 : -1];
#elif defined(REIMU_MIDI_MODE)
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
/* Must read "Cirno DAPLink": hosts show this in lsusb/pyocd list, and it is
 * the human-readable probe identity. The MOEPCB symbols stay MOEPCB_* (the
 * upstream MoePCB secondary-development naming); only this DAPLink device
 * identity carries the DAPLink name.
 * "Cirno DAPLink" is 13 characters, so bLength = 2 + 2*13 = 0x1C.
 * pyocd still recognises the probe (VID:PID 1a86:8019 is known); select it
 * with cmsis_dap_vid_pid, never by serial. The v2 bulk interface keeps its
 * "CMSIS-DAP v2" name below: pyOCD's v2 matching requires "CMSIS-DAP" there. */
const uint8_t  MyProdInfo[] =
{
#if defined(MOEPCB_BOOTLOADER_IMAGE)
#  if defined(BOARD_REIMU)
    0x32, 0x03, 'R', 0, 'e', 0, 'i', 0, 'm', 0, 'u', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0, ' ', 0, 'B', 0, 'o', 0, 'o', 0, 't', 0, 'l', 0, 'o', 0, 'a', 0, 'd', 0, 'e', 0, 'r', 0
#  else
    0x32, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0, ' ', 0, 'B', 0, 'o', 0, 'o', 0, 't', 0, 'l', 0, 'o', 0, 'a', 0, 'd', 0, 'e', 0, 'r', 0
#  endif
#elif defined(BOARD_REIMU)
    0x1C, 0x03, 'R', 0, 'e', 0, 'i', 0, 'm', 0, 'u', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0
#else
    0x1C, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0
#endif
};

/* Serial Number Information */
const uint8_t  MySerNumInfo[] =
{
    0x16, 0x03, '0', 0, '1', 0, '2', 0, '3', 0, '4', 0, '5', 0
              , '6', 0, '7', 0, '8', 0, '9', 0
};
#ifdef MOEPCB_RUNTIME_DEVICE_ID
uint8_t MoEPCB_SerialNumberDescriptor[26] = { 0x1AU, 0x03U };
void MoEPCB_UsbSerialNumberInit(void)
{
    uint8_t identity[6] = { 0U };
    uint8_t i;
    static const char digits[] = "0123456789ABCDEF";
    if (MoEPCB_DeviceIdRead(identity) != 0)
    {
        MoEPCB_SerialNumberDescriptor[0] = 2U;
        return;
    }
    for (i = 0U; i < 6U; ++i)
    {
        uint8_t value = identity[i];
        MoEPCB_SerialNumberDescriptor[2U + i * 4U] = (uint8_t)digits[value >> 4U];
        MoEPCB_SerialNumberDescriptor[3U + i * 4U] = 0U;
        MoEPCB_SerialNumberDescriptor[4U + i * 4U] = (uint8_t)digits[value & 0x0FU];
        MoEPCB_SerialNumberDescriptor[5U + i * 4U] = 0U;
    }
}
#endif

#if defined(REIMU_DUAL_TRANSPORT)
/* Both index-4 names, because both configurations are in this image.
 *
 * The two interfaces that carry string index 4 -- the CMSIS-DAP v2 vendor
 * interface and the MIDIStreaming interface -- can never be present at the same
 * time (they share EP3/EP4), so one index number still names exactly one of
 * them. What changes is that WHICH one depends on the configuration the host is
 * reading, and that is a run-time fact here: the EP0 string dispatcher in
 * usb_hid_probe_device.c asks USB_Personality_InterfaceName() for it. Serving
 * the v2 name for the MIDI interface after a switch would only mislabel a port,
 * which is exactly the kind of defect that never gets noticed without a check
 * that knows both names exist. */
const uint8_t  MyMidiInfo[] =
{
#if defined(BOARD_REIMU)
    0x16, 0x03, 'R', 0, 'e', 0, 'i', 0, 'm', 0, 'u', 0, ' ', 0, 'M', 0, 'I', 0, 'D', 0, 'I', 0
#else
    0x16, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'M', 0, 'I', 0, 'D', 0, 'I', 0
#endif
};
const uint8_t  MyDapV2Info[] =
{
    0x1A, 0x03, 'C', 0, 'M', 0, 'S', 0, 'I', 0, 'S', 0, '-', 0, 'D', 0, 'A', 0, 'P', 0, ' ', 0, 'v', 0, '2', 0
};
#elif defined(REIMU_MIDI_MODE)
/* Interface 2 name, string index 4 -- the same slot "CMSIS-DAP v2" uses in the
 * probe image. "Cirno MIDI" is ten characters, so bLength = 2 + 2*10 = 0x16.
 * The two symbols are never linked together (the guards at the top of this file
 * forbid it), which is what lets one index mean two names. */
const uint8_t  MyMidiInfo[] =
{
#if defined(BOARD_REIMU)
    0x16, 0x03, 'R', 0, 'e', 0, 'i', 0, 'm', 0, 'u', 0, ' ', 0, 'M', 0, 'I', 0, 'D', 0, 'I', 0
#else
    0x16, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'M', 0, 'I', 0, 'D', 0, 'I', 0
#endif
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
/* Interface name, string index 5 (the CDC virtual serial). "Cirno DAPLink"
 * is thirteen characters, so bLength = 2 + 2*13 = 0x1C. The count is the whole
 * descriptor: a wrong value is invisible here and shows up on the wire as a
 * host reading past the array.
 * firmware/tools/check_cfg_desc.py checks it against the array on every build. */
const uint8_t  MyCdcInfo[] =
{
#if defined(BOARD_REIMU)
    0x1C, 0x03, 'R', 0, 'e', 0, 'i', 0, 'm', 0, 'u', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0
#else
    0x1C, 0x03, 'C', 0, 'i', 0, 'r', 0, 'n', 0, 'o', 0, ' ', 0, 'D', 0, 'A', 0, 'P', 0, 'L', 0, 'i', 0, 'n', 0, 'k', 0
#endif
};
#endif

/* ---- which configuration the host is being served ------------------------
 *
 * Only a dual image has a choice to make, and that choice is made in exactly
 * one place: usb_personality.c owns the personality byte and flips it while the
 * USB device is off the bus. Everything else asks these two functions instead of
 * reading an array directly, which is why the EP0 dispatcher in
 * usb_hid_probe_device.c has no branch of its own.
 *
 * The single-personality images get the same answers as compile-time constants.
 * They are `static inline` in the header, so no call is ever emitted and no
 * symbol moves: the descriptor they serve is the one their own #defines selected,
 * exactly as before this file grew a second shape. */
#ifdef REIMU_DUAL_TRANSPORT
const uint8_t *USB_Descriptor_Config(void)
{
    /* Asked of usb_personality.c rather than kept as a second copy here: one
     * writer, one array, no chance of the descriptor and the EP3 dispatcher
     * disagreeing about which personality is live. */
    return (USB_Personality_Get() == USB_PERSONALITY_MIDI) ? MyCfgDescrMidi
                                                          : MyCfgDescrDapV2;
}

uint16_t USB_Descriptor_ConfigLen(void)
{
    /* wTotalLength is bytes 2..3 of the configuration header -- the number the
     * host trusts and the number of bytes EP0 will serve before ending the
     * transfer. It is read from the bytes that actually go out, so the announced
     * length and the array cannot disagree. */
    const uint8_t *cfg = USB_Descriptor_Config();

    return (uint16_t)((uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8));
}
#endif
