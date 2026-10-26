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
#define DEF_USBD_CONFIG_DESC_LEN     ((uint16_t)MyCfgDescr[2] + (uint16_t)(MyCfgDescr[3] << 8))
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
#ifdef REIMU_MIDI_MODE
/* String descriptor 4's slot, reused. In a MIDI image nothing points at
 * "CMSIS-DAP v2" (that interface does not exist there), and index 4 is the one
 * free number in the list -- so the MIDI Streaming interface is named with it
 * instead of inventing a sixth entry. The array is still a different symbol
 * (MyMidiInfo), which is what keeps string 4 meaning two different things in
 * two different images without them ever being built together. */
#define DEF_STRING_DESC_MIDI         0x04
#define DEF_USBD_MIDI_DESC_LEN       ((uint16_t)MyMidiInfo[0])
#endif

/******************************************************************************/
/* external variables */
extern const uint8_t MyDevDescr[];
extern const uint8_t MyCfgDescr[];
extern const uint8_t MyLangDescr[];
extern const uint8_t MyManuInfo[];
extern const uint8_t MyProdInfo[];
extern const uint8_t MySerNumInfo[];
extern const uint8_t  MyHIDReportDesc[];
#ifdef REIMU_DAP_V2
extern const uint8_t MyDapV2Info[];
#endif
#ifdef REIMU_CDC_VCP
extern const uint8_t MyCdcInfo[];
#endif
#ifdef REIMU_MIDI_MODE
extern const uint8_t MyMidiInfo[];
#endif
#endif /* USER_USB_DESC_H_ */
