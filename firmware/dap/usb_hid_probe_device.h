/********************************** (C) COPYRIGHT *******************************
* File Name          : ch32v20x_usbfs_device.h
* Author             : WCH
* Version            : V1.0.0
* Date               : 2022/08/20
* Description        : header file for ch32f20x_usbfs_device.c
*********************************************************************************
* Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
* Attention: This software (modified or not) and binary are used for 
* microcontroller manufactured by Nanjing Qinheng Microelectronics.
*******************************************************************************/
#ifndef __CH32V20X_USBFS_DEVICE_H_
#define __CH32V20X_USBFS_DEVICE_H_
#ifdef __cplusplus
 extern "C" {
#endif 

#include "debug.h"
#include "string.h"
#include "ch32v20x_usb.h"
#include "usb_hid_probe_desc.h"


/******************************************************************************/
/* Global Define */
#ifndef __PACKED
  #define __PACKED   __attribute__((packed))
#endif

/* end-point number */
#define DEF_UEP_IN                    0x80
#define DEF_UEP_OUT                   0x00
#define DEF_UEP0                      0x00
#define DEF_UEP1                      0x01
#define DEF_UEP2                      0x02
#define DEF_UEP3                      0x03
#define DEF_UEP4                      0x04
#define DEF_UEP5                      0x05
#define DEF_UEP6                      0x06
#define DEF_UEP7                      0x07
#define DEF_UEP_NUM                   8

#define USBFSD_UEP_MOD_BASE           0x5000000C
#define USBFSD_UEP_DMA_BASE           0x50000010
#define USBFSD_UEP_LEN_BASE           0x50000030
#define USBFSD_UEP_CTL_BASE           0x50000032
#define USBFSD_UEP_RX_EN              0x08
#define USBFSD_UEP_TX_EN              0x04
#define USBFSD_UEP_BUF_MOD            0x01
#define DEF_UEP_DMA_LOAD              0 /* Direct the DMA address to the data to be processed */
#define DEF_UEP_CPY_LOAD              1 /* Use memcpy to move data to a buffer */
#define USBFSD_UEP_MOD(n)             (*((volatile uint8_t *)(USBFSD_UEP_MOD_BASE+n)))
#define USBFSD_UEP_TX_CTRL(n)         (*((volatile uint8_t *)(USBFSD_UEP_CTL_BASE+n*0x04)))
#define USBFSD_UEP_RX_CTRL(n)         (*((volatile uint8_t *)(USBFSD_UEP_CTL_BASE+n*0x04+1)))
#define USBFSD_UEP_DMA(n)             (*((volatile uint32_t *)(USBFSD_UEP_DMA_BASE+n*0x04)))
#define USBFSD_UEP_BUF(n)             ((uint8_t *)(*((volatile uint32_t *)(USBFSD_UEP_DMA_BASE+n*0x04)))+0x20000000)
#define USBFSD_UEP_TLEN(n)            (*((volatile uint16_t *)(USBFSD_UEP_LEN_BASE+n*0x04)))

/* Ringbuffer define  */
#define DEF_Ring_Buffer_Max_Blks      16
#define DEF_RING_BUFFER_SIZE          (DEF_Ring_Buffer_Max_Blks*DEF_USBD_FS_PACK_SIZE)
#define DEF_RING_BUFFER_REMINE        4
#define DEF_RING_BUFFER_RESTART       10

/* Ring Buffer typedef */
typedef struct __PACKED _RING_BUFF_COMM
{
    volatile uint8_t LoadPtr;
    volatile uint8_t DealPtr;
    volatile uint8_t RemainPack;
    volatile uint8_t PackLen[DEF_Ring_Buffer_Max_Blks];
    volatile uint8_t StopFlag;
} RING_BUFF_COMM, *pRING_BUFF_COMM;

/* Setup Request Packets */
#define pUSBFS_SetupReqPak                 ((PUSB_SETUP_REQ)USBFS_EP0_Buf)

/*******************************************************************************/
/* Variable Definition */
/* Global */
extern const    uint8_t  *pUSBFS_Descr;

/* Setup Request */
extern volatile uint8_t  USBFS_SetupReqCode;
extern volatile uint8_t  USBFS_SetupReqType;
extern volatile uint16_t USBFS_SetupReqValue;
extern volatile uint16_t USBFS_SetupReqIndex;
extern volatile uint16_t USBFS_SetupReqLen;

/* USB Device Status */
extern volatile uint8_t  USBFS_DevConfig;
extern volatile uint8_t  USBFS_DevAddr;
extern volatile uint8_t  USBFS_DevSleepStatus;
extern volatile uint8_t  USBFS_DevEnumStatus;

/* Endpoint Buffer */
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP0_Buf[];
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP2_Buf[];

/* CMSIS-DAP v2 bulk pair, one 64-byte buffer each. Defined only by
 * usb_hid_probe_device.c in a REIMU_DAP_V2 build -- the same images that also
 * link usb_dap_v2.c, which is the only user.
 *
 * A REIMU_MIDI_MODE image defines the same two arrays for the same endpoints
 * (EP3 OUT / EP4 IN) but hands them to usb_midi.c. The symbols are shared
 * because the hardware objects are: EP3 and EP4 are one pair of endpoints
 * either way, and the two modes never exist in one image. */
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP3_Buf[];
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP4_Buf[];

#ifdef REIMU_CDC_VCP
/* CDC-ACM pair plus the notification endpoint, one 64-byte buffer each. */
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP5_Buf[];
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP6_Buf[];
extern __attribute__ ((aligned(4))) uint8_t USBFS_EP7_Buf[];
#endif


/* USB IN Endpoint Busy Flag */
extern volatile uint8_t  USBFS_Endp_Busy[ ];

/* Ringbuffer variables */
extern RING_BUFF_COMM  RingBuffer_Comm;
extern __attribute__ ((aligned(4))) uint8_t  Data_Buffer[ ];

/******************************************************************************/
/* external functions */
extern void USBFS_Device_Init( FunctionalState sta );
extern void USBFS_Device_Endp_Init(void);
extern void USBFS_RCC_Init(void);
extern void USBFS_Send_Resume(void);

/******************************************************************************/
/* Application adapter hooks (weak in usb_hid_probe_device.c).
 * The plain probe target keeps the default no-op behaviour. A DAP adapter
 * supplies strong definitions to consume EP1 OUT reports and to answer the
 * HID control SET_REPORT/GET_REPORT class requests. */
extern uint8_t  USB_HID_Probe_OnEp1Out(const uint8_t *buf, uint16_t len);
extern void     USB_HID_Probe_OnSetupReport(const uint8_t *buf, uint16_t len);
extern uint16_t USB_HID_Probe_OnGetReport(uint8_t *buf, uint16_t max_len);
extern void     USB_HID_Probe_OnBusReset(void);

/* CMSIS-DAP v2 (bulk) hooks, declared in usb_dap_v2.h and weak here. */
extern void     USB_DAP_V2_OnEp3Out(const uint8_t *buf, uint16_t len);
extern void     USB_DAP_V2_OnBusReset(void);

/* USB-MIDI hooks, declared in usb_midi.h and weak in the driver. In a
 * REIMU_MIDI_MODE build the EP3 interrupt hands packets to
 * USB_MIDI_OnEp3Out() in place of USB_DAP_V2_OnEp3Out(), and the reset branch
 * calls USB_MIDI_OnBusReset(). EP4 is armed but never staged to transmit,
 * because this personality only listens. */
extern void     USB_MIDI_OnEp3Out(const uint8_t *buf, uint16_t len);
extern void     USB_MIDI_OnBusReset(void);

/* CDC-ACM hooks, all weak no-ops here and defined by usb_cdc_acm.c in the
 * REIMU_CDC_VCP images. USB_CDC_OnSetupClass serves the SETUP stage (fills the
 * reply buffer for an IN request), USB_CDC_OnSetupOutData the OUT data stage
 * where SET_LINE_CODING's seven bytes land, USB_CDC_OnEp5Out the EP5 OUT
 * interrupt. Same arrangement as the two pairs above. */
#ifdef REIMU_CDC_VCP
extern uint16_t USB_CDC_OnSetupClass(uint8_t *reply, uint16_t max_len);
extern void     USB_CDC_OnSetupOutData(void);
extern void     USB_CDC_OnEp5Out(const uint8_t *buf, uint16_t len);
extern void     USB_CDC_OnBusReset(void);

/* IN completions. These are not just busy-flag clears: the class layer releases
 * the TX ring bytes inside them, because a completion interrupt is the only
 * evidence the host actually took the packet. */
extern void     USB_CDC_OnEp6In(void);
extern void     USB_CDC_OnEp7In(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* USER_CH32V20X_USB_DEVICE_H_ */
