/********************************** (C) COPYRIGHT *******************************
 * File Name          : usb_desc.h
 * Author             : WCH
 * Version            : V1.0.0
 * Date               : 2022/08/20
 * Description        : header file of usb_desc.c
*********************************************************************************
* Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
* Attention: This software (modified or not) and binary are used for 
* microcontroller manufactured by Nanjing Qinheng Microelectronics.
*******************************************************************************/
#ifndef USER_USB_DESC_H_
#define USER_USB_DESC_H_

#include "ch32v20x.h"

/******************************************************************************/
/* global define */
/* file version */
#define DEF_FILE_VERSION             0x01
/* usb device info define  */
#define DEF_USB_VID                  0x1A86
#define DEF_USB_PID                  0x8019
/* USB device descriptor, device serial number(bcdDevice) */
#define DEF_IC_PRG_VER               DEF_FILE_VERSION

/******************************************************************************/
/* usb device endpoint size define */
#define DEF_USBD_UEP0_SIZE        64     /* usb hs/fs device end-point 0 size */
/* HS */
#define DEF_USBD_HS_PACK_SIZE        512    /* usb hs device max bluk/int pack size */
#define DEF_USBD_HS_ISO_PACK_SIZE    1024   /* usb hs device max iso pack size */
/* FS */
#define DEF_USBD_FS_PACK_SIZE        64     /* usb fs device max bluk/int pack size */
#define DEF_USBD_FS_ISO_PACK_SIZE    1023   /* usb fs device max iso pack size */
/* LS */
#define DEF_USBD_LS_UEP0_SIZE        8      /* usb ls device end-point 0 size */
#define DEF_USBD_LS_PACK_SIZE        64     /* usb ls device max int pack size */


/* FS end-point size */
#define DEF_USB_EP1_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP2_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP3_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP4_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP5_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP6_FS_SIZE          DEF_USBD_FS_PACK_SIZE
#define DEF_USB_EP7_FS_SIZE          DEF_USBD_FS_PACK_SIZE
/* LS end-point size */
/* ... */

/******************************************************************************/
/* usb device Descriptor length, length of usb descriptors, if one descriptor not
 * exists , set the length to 0  */
#define DEF_USBD_DEVICE_DESC_LEN     ((uint8_t)MyDevDescr[0])
#ifdef REIMU_DUAL_TRANSPORT
/* A dual image carries two configuration descriptors and swaps between them
 * while the device is off the bus, so this length is a run-time value, not a
 * macro over an array. Callers use USB_Descriptor_Config() and
 * USB_Descriptor_ConfigLen() (defined at the bottom of usb_hid_probe_desc.c)
 * so that the array and its length always come from the same personality --
 * reading one through a stale copy of the other is exactly the mismatch that
 * makes EP0 announce a length it never serves. */
#else
#define DEF_USBD_CONFIG_DESC_LEN     ((uint16_t)MyCfgDescr[2] + (uint16_t)(MyCfgDescr[3] << 8))
#endif
#define DEF_USBD_REPORT_DESC_LEN     34
#define DEF_USBD_LANG_DESC_LEN       ((uint16_t)MyLangDescr[0])
#define DEF_USBD_MANU_DESC_LEN       ((uint16_t)MyManuInfo[0])
#define DEF_USBD_PROD_DESC_LEN       ((uint16_t)MyProdInfo[0])
#define DEF_USBD_SN_DESC_LEN         ((uint16_t)MySerNumInfo[0])
#ifdef REIMU_DAP_V2
/* String descriptor 4, the CMSIS-DAP v2 interface name. Defined here rather
 * than reusing the SDK's DEF_STRING_DESC_* block because those live in
 * ch32v20x_usb.h and index 4 is ours. */
#define DEF_STRING_DESC_DAP_V2       0x04
#define DEF_USBD_DAP_V2_DESC_LEN     ((uint16_t)MyDapV2Info[0])
#endif
#ifdef REIMU_CDC_VCP
/* String descriptor 5, the serial interface name. It is what a host shows for
 * the tty it creates, so it says what the port is rather than what the device
 * is. Only reachable through iInterface 5 in the CDC control interface
 * descriptor, so adding it cannot move the indices the HID side uses. */
#define DEF_STRING_DESC_CDC          0x05
#define DEF_USBD_CDC_DESC_LEN        ((uint16_t)MyCdcInfo[0])
#endif
#if defined(REIMU_MIDI_MODE) || defined(REIMU_DUAL_TRANSPORT)
/* String descriptor 4's slot, reused. In a MIDI personality nothing points at
 * "CMSIS-DAP v2" (that interface does not exist there), and index 4 is the one
 * free number in the list -- so the MIDIStreaming interface is named with it
 * instead of inventing a sixth entry. The array is a different symbol
 * (MyMidiInfo); in the single-personality MIDI image the two never coexist, and
 * in a dual image they do, which is why the EP0 dispatcher resolves index 4 by
 * the active personality rather than by whichever symbol happens to be linked. */
#define DEF_STRING_DESC_MIDI         0x04
#define DEF_USBD_MIDI_DESC_LEN       ((uint16_t)MyMidiInfo[0])
#endif

/******************************************************************************/
/* external variables */
extern const uint8_t MyDevDescr[];
#ifdef REIMU_DUAL_TRANSPORT
/* Both configurations, named after their personality. MyCfgDescr is a macro for
 * the boot personality (usb_hid_probe_desc.c) and must not be used by the
 * run-time paths of this image: they go through the two functions below. */
extern const uint8_t MyCfgDescrDapV2[];
extern const uint8_t MyCfgDescrMidi[];
#else
extern const uint8_t MyCfgDescr[];
#endif
extern const uint8_t MyLangDescr[];
extern const uint8_t MyManuInfo[];
extern const uint8_t MyProdInfo[];
extern const uint8_t MySerNumInfo[];
#ifdef MOEPCB_RUNTIME_DEVICE_ID
extern uint8_t MoEPCB_SerialNumberDescriptor[26];
void MoEPCB_UsbSerialNumberInit(void);
#endif
extern const uint8_t  MyHIDReportDesc[];
#ifdef REIMU_DAP_V2
extern const uint8_t MyDapV2Info[];
#endif
#ifdef REIMU_CDC_VCP
extern const uint8_t MyCdcInfo[];
#endif
#if defined(REIMU_MIDI_MODE) || defined(REIMU_DUAL_TRANSPORT)
extern const uint8_t MyMidiInfo[];
#endif

/* The configuration descriptor of the personality the device is presenting
 * right now, and its wTotalLength.
 *
 * No call-site branch and no pointer load in the images this has nothing to do
 * with: they are `static inline` here, both halves fold to the single array
 * their own #defines chose, and the compiler emits the same expression the
 * DEF_USBD_CONFIG_DESC_LEN macro used to. Only a dual image (REIMU_DUAL_TRANSPORT)
 * carries a real definition, because only it can change personality while the
 * board is running. */
#ifdef REIMU_DUAL_TRANSPORT
extern const uint8_t *USB_Descriptor_Config(void);
extern uint16_t USB_Descriptor_ConfigLen(void);
#else
static inline const uint8_t *USB_Descriptor_Config(void)
{
    return MyCfgDescr;
}
static inline uint16_t USB_Descriptor_ConfigLen(void)
{
    return DEF_USBD_CONFIG_DESC_LEN;
}
#endif

#endif /* USER_USB_DESC_H_ */
