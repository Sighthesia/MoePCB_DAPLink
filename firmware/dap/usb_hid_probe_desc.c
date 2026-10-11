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

/* Configuration Descriptor */
const uint8_t  MyCfgDescr[] =
{
    /* Configuration Descriptor */
    0x09,                           // bLength
    0x02,                           // bDescriptorType
#if defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
    0x82, 0x00,                     // wTotalLength 130: 41 HID + 23 v2 bulk + 66 CDC
    0x04,                           // bNumInterfaces 0=HID 1=v2 2=CDC ctl 3=CDC data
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

#ifdef REIMU_DAP_V2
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
#endif

#ifdef REIMU_CDC_VCP
    /* ---- virtual serial port: interfaces 2 and 3, endpoints 5/6/7 -------
     *
     * 66 bytes on top of whatever is above, hence wTotalLength 0x82.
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
    0x02,                           // bFirstInterface 2
    0x02,                           // bInterfaceCount 2
    0x02,                           // bFunctionClass: CDC
    0x02,                           // bFunctionSubClass: ACM
    0x01,                           // bFunctionProtocol: AT commands / no protocol
    0x00,                           // iFunction (named from its own interface)

    /* Interface 2: CDC control. Exactly one endpoint, the notification pipe. */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x02,                           // bInterfaceNumber 2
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

    /* Call management: no data-interface duty, data lives on interface 3. */
    0x05,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x01,                           // bDescriptorSubtype (CALL_MANAGEMENT)
    0x00,                           // bmCapabilities: no call management
    0x03,                           // bDataInterface 3

    /* Abstract Control Model: the device supports line coding and serial state,
     * which is what makes this a modem the host can open as a tty. */
    0x04,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x02,                           // bDescriptorSubtype (ACM)
    0x02,                           // bmCapabilities: line coding + serial state

    /* Union: interface 2 controls interface 3. */
    0x05,                           // bLength
    0x24,                           // bDescriptorType (CS_INTERFACE)
    0x06,                           // bDescriptorSubtype (UNION)
    0x02,                           // bControlInterface
    0x03,                           // bSubordinateInterface0

    /* Endpoint 7 IN, interrupt: SERIAL_STATE notifications (DTR, TX empty).
     * bInterval 10 ms is a suggestion; the host polls the bulk pipe and only
     * uses this for modem-state changes. */
    0x07,                           // bLength
    0x05,                           // bDescriptorType (Endpoint)
    0x87,                           // bEndpointAddress: IN Endpoint 7
    0x03,                           // bmAttributes: interrupt
    0x40, 0x00,                     // wMaxPacketSize
    0x0A,                           // bInterval 10 ms

    /* Interface 3: CDC data, the actual byte pipe. Class 0x0A is the data
     * class and has to match the union above or the association is malformed. */
    0x09,                           // bLength
    0x04,                           // bDescriptorType (Interface)
    0x03,                           // bInterfaceNumber 3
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
 * that names nothing useful. Pin it at compile time instead. The three totals
 * are 41 (HID alone), 64 (HID + v2) and 130 (HID + v2 + CDC). */
#define DESCR_TOTAL_ASSERT(name, expected) \
    typedef char name[(sizeof(MyCfgDescr) == (expected)) ? 1 : -1]
#if defined(REIMU_DAP_V2) && defined(REIMU_CDC_VCP)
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

#ifdef REIMU_DAP_V2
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
