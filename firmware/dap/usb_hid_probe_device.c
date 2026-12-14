/********************************** (C) COPYRIGHT *******************************
* File Name          : ch32v20x_usbfs_device.c
* Author             : WCH
* Version            : V1.0.0
* Date               : 2021/06/06
* Description        : This file provides all the USBFS firmware functions.
*********************************************************************************
* Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
* Attention: This software (modified or not) and binary are used for 
* microcontroller manufactured by Nanjing Qinheng Microelectronics.
*******************************************************************************/

#include "usb_hid_probe_device.h"
#ifdef MOEPCB_RUNTIME_DEVICE_ID
#include "usb_hid_probe_desc.h"
#endif
#include "usb_hid_probe_class.h"
#include "usb_dap_v2.h"
#include "usb_cdc_acm.h"
#include "usb_midi.h"
#ifdef REIMU_DUAL_TRANSPORT
/* Only the dual image can change personality at run time, and this file is where
 * that shows up: the EP3 dispatcher has to pick a transport, and EP0 has to
 * serve the configuration and the index-4 name of whichever one is live. */
#include "usb_personality.h"
#endif
/*******************************************************************************/
/* Variable Definition */


/* Global */
const uint8_t    *pUSBFS_Descr;

/* Setup Request */
volatile uint8_t  USBFS_SetupReqCode;
volatile uint8_t  USBFS_SetupReqType;
volatile uint16_t USBFS_SetupReqValue;
volatile uint16_t USBFS_SetupReqIndex;
volatile uint16_t USBFS_SetupReqLen;

/* USB Device Status */
volatile uint8_t  USBFS_DevConfig;
volatile uint8_t  USBFS_DevAddr;
volatile uint8_t  USBFS_DevSleepStatus;
volatile uint8_t  USBFS_DevEnumStatus;

/* HID Class Command */
volatile uint8_t USBFS_HidIdle;
volatile uint8_t USBFS_HidProtocol;

/* Endpoint Buffer */
__attribute__ ((aligned(4))) uint8_t USBFS_EP0_Buf[DEF_USBD_UEP0_SIZE];   
__attribute__ ((aligned(4))) uint8_t USBFS_EP2_Buf[DEF_USB_EP2_FS_SIZE]; 

#if defined(REIMU_DAP_V2) || defined(REIMU_MIDI_MODE)
/* CMSIS-DAP v2 bulk pair, or the USB-MIDI pair -- the same two endpoints either
 * way, so the arrays are shared and only the class layer above them differs.
 * One 64-byte buffer each, exactly like the HID pair:
 * the reply is a bare DAP response of at most DAP_PACKET_SIZE bytes, and
 * DAP_PACKET_SIZE is what DAP_Info(0x04) advertises, so nothing ever has to
 * leave in a single transfer. Alignment and placement match
 * USBFS_EP0_Buf/USBFS_EP2_Buf: the hardware decodes only the low 16 bits of
 * UEPn_DMA, so a buffer has to live in the low 32K of RAM, and 4-byte alignment
 * is what the driver writes. */
__attribute__ ((aligned(4))) uint8_t USBFS_EP3_Buf[DEF_USB_EP3_FS_SIZE];
__attribute__ ((aligned(4))) uint8_t USBFS_EP4_Buf[DEF_USB_EP4_FS_SIZE];
#endif

#ifdef REIMU_CDC_VCP
/* CDC-ACM bulk pair and the interrupt notification endpoint, one 64-byte buffer
 * each. Same single-buffer placement and reasoning as the two pairs above: EP5
 * is drained into a ring by the interrupt before the next packet lands, and
 * EP6/EP7 are refilled from a ring only while USBFS_Endp_Busy says the previous
 * packet is off the bus. */
__attribute__ ((aligned(4))) uint8_t USBFS_EP5_Buf[DEF_USB_EP5_FS_SIZE];
__attribute__ ((aligned(4))) uint8_t USBFS_EP6_Buf[DEF_USB_EP6_FS_SIZE];
__attribute__ ((aligned(4))) uint8_t USBFS_EP7_Buf[DEF_USB_EP7_FS_SIZE];
#endif

/* USB IN Endpoint Busy Flag */
volatile uint8_t  USBFS_Endp_Busy[ DEF_UEP_NUM ];

/* Ring buffer */
RING_BUFF_COMM  RingBuffer_Comm;
__attribute__ ((aligned(4))) uint8_t Data_Buffer[DEF_RING_BUFFER_SIZE];

/* Application adapter hooks: weak defaults reproduce the plain probe.
 * An application (e.g. the CMSIS-DAP runtime adapter) overrides them. */
__attribute__((weak)) uint8_t USB_HID_Probe_OnEp1Out(const uint8_t *buf, uint16_t len)
{
    (void)buf; (void)len;
    return 0;
}

__attribute__((weak)) void USB_HID_Probe_OnSetupReport(const uint8_t *buf, uint16_t len)
{
    (void)buf; (void)len;
}

__attribute__((weak)) uint16_t USB_HID_Probe_OnGetReport(uint8_t *buf, uint16_t max_len)
{
    (void)buf; (void)max_len;
    return 0;
}

__attribute__((weak)) void USB_HID_Probe_OnBusReset(void)
{
}

/* CMSIS-DAP v2 (bulk) hooks, same arrangement: usb_dap_v2.c overrides them in
 * the images that define REIMU_DAP_V2, and every other image keeps these
 * no-ops. They are outside the #ifdef because the ISR cases that call them
 * are already inside it, and an unused weak no-op costs nothing. */
__attribute__((weak)) void USB_DAP_V2_OnEp3Out(const uint8_t *buf, uint16_t len)
{
    (void)buf; (void)len;
}

__attribute__((weak)) void USB_DAP_V2_OnBusReset(void)
{
}

__attribute__((weak)) void USB_MIDI_OnBusReset(void)
{
}

/* USB-MIDI's EP3 OUT hook, same arrangement. In a REIMU_MIDI_MODE image the
 * EP3 interrupt case below calls this instead of USB_DAP_V2_OnEp3Out();
 * usb_midi.c supplies the strong definition. Weak here so the images that
 * define REIMU_DAP_V2 without a MIDI personality (every v2 image) link with an
 * unused no-op instead of an undefined symbol. */
__attribute__((weak)) void USB_MIDI_OnEp3Out(const uint8_t *buf, uint16_t len)
{
    (void)buf; (void)len;
}

#ifdef REIMU_CDC_VCP
/* Same arrangement for the serial port: the ISR below calls these four, and
 * usb_cdc_acm.c overrides all of them in the images that link it. They exist as
 * weak symbols so a target that adds the endpoint wiring without the class
 * layer still links. */
__attribute__((weak)) uint16_t USB_CDC_OnSetupClass(uint8_t *reply, uint16_t max_len)
{
    (void)reply; (void)max_len;
    return 0U;
}

__attribute__((weak)) void USB_CDC_OnSetupOutData(void)
{
}

__attribute__((weak)) void USB_CDC_OnEp5Out(const uint8_t *buf, uint16_t len)
{
    (void)buf; (void)len;
}

__attribute__((weak)) void USB_CDC_OnEp6In(void)
{
    USBFS_Endp_Busy[DEF_UEP6] = 0U;
}

__attribute__((weak)) void USB_CDC_OnEp7In(void)
{
    USBFS_Endp_Busy[DEF_UEP7] = 0U;
}

__attribute__((weak)) void USB_CDC_OnBusReset(void)
{
}
#endif

#ifdef REIMU_DUAL_TRANSPORT
/* Clear of USB_Personality_Set() onwards, while the pending switch has not been
 * carried out yet (usb_personality.h). Declared here rather than in the header
 * because it is driver state, not an interface: the only reader is the transfer
 * dispatch a few hundred lines below, and the only writer is the one function
 * that owns the switch. volatile because the interrupt reads it. */
extern volatile uint8_t uUSB_Quiescing;
#endif

/******************************************************************************/
/* Function declarations */
void USBFS_IRQHandler_C(void);
void USBFS_IRQHandler(void) __attribute__((naked));

void USBFS_IRQHandler(void)
{
    __asm volatile(
        "addi sp, sp, -128\n"
        "sw x1,   0(sp)\n"
        "sw x3,   4(sp)\n"
        "sw x4,   8(sp)\n"
        "sw x5,  12(sp)\n"
        "sw x6,  16(sp)\n"
        "sw x7,  20(sp)\n"
        "sw x8,  24(sp)\n"
        "sw x9,  28(sp)\n"
        "sw x10, 32(sp)\n"
        "sw x11, 36(sp)\n"
        "sw x12, 40(sp)\n"
        "sw x13, 44(sp)\n"
        "sw x14, 48(sp)\n"
        "sw x15, 52(sp)\n"
        "sw x16, 56(sp)\n"
        "sw x17, 60(sp)\n"
        "sw x18, 64(sp)\n"
        "sw x19, 68(sp)\n"
        "sw x20, 72(sp)\n"
        "sw x21, 76(sp)\n"
        "sw x22, 80(sp)\n"
        "sw x23, 84(sp)\n"
        "sw x24, 88(sp)\n"
        "sw x25, 92(sp)\n"
        "sw x26, 96(sp)\n"
        "sw x27,100(sp)\n"
        "sw x28,104(sp)\n"
        "sw x29,108(sp)\n"
        "sw x30,112(sp)\n"
        "sw x31,116(sp)\n"
        "call USBFS_IRQHandler_C\n"
        "lw x1,   0(sp)\n"
        "lw x3,   4(sp)\n"
        "lw x4,   8(sp)\n"
        "lw x5,  12(sp)\n"
        "lw x6,  16(sp)\n"
        "lw x7,  20(sp)\n"
        "lw x8,  24(sp)\n"
        "lw x9,  28(sp)\n"
        "lw x10, 32(sp)\n"
        "lw x11, 36(sp)\n"
        "lw x12, 40(sp)\n"
        "lw x13, 44(sp)\n"
        "lw x14, 48(sp)\n"
        "lw x15, 52(sp)\n"
        "lw x16, 56(sp)\n"
        "lw x17, 60(sp)\n"
        "lw x18, 64(sp)\n"
        "lw x19, 68(sp)\n"
        "lw x20, 72(sp)\n"
        "lw x21, 76(sp)\n"
        "lw x22, 80(sp)\n"
        "lw x23, 84(sp)\n"
        "lw x24, 88(sp)\n"
        "lw x25, 92(sp)\n"
        "lw x26, 96(sp)\n"
        "lw x27,100(sp)\n"
        "lw x28,104(sp)\n"
        "lw x29,108(sp)\n"
        "lw x30,112(sp)\n"
        "lw x31,116(sp)\n"
        "addi sp, sp, 128\n"
        "mret\n"
    );
}

/*********************************************************************
 * @fn      USBFS_RCC_Init
 *
 * @brief   Initializes the usbfs clock configuration.
 *
 * @return  none
 */
void USBFS_RCC_Init( void )
{
    RCC_ClocksTypeDef RCC_ClocksStatus={0};
    RCC_GetClocksFreq(&RCC_ClocksStatus);
    if( RCC_ClocksStatus.SYSCLK_Frequency == 144000000 )
    {
        RCC_USBCLKConfig( RCC_USBCLKSource_PLLCLK_Div3 );
    }
    else if( RCC_ClocksStatus.SYSCLK_Frequency == 96000000 ) 
    {
        RCC_USBCLKConfig( RCC_USBCLKSource_PLLCLK_Div2 );
    }
    else if( RCC_ClocksStatus.SYSCLK_Frequency == 48000000 ) 
    {
        RCC_USBCLKConfig( RCC_USBCLKSource_PLLCLK_Div1 );
    }
#if defined(CH32V20x_D8W) || defined(CH32V20x_D8)
    else if ( RCC_ClocksStatus.SYSCLK_Frequency == 240000000 && RCC_USB5PRE_JUDGE() == SET )
    {
        RCC_USBCLKConfig( RCC_USBCLKSource_PLLCLK_Div5 );
    }
#endif
    RCC_AHBPeriphClockCmd( RCC_AHBPeriph_USBFS, ENABLE );
}


/*********************************************************************
 * @fn      USBFS_Device_Endp_Init
 *
 * @brief   Initializes USB device endpoints.
 *
 * @return  none
 */
void USBFS_Device_Endp_Init( void )
{
    /* Each MOD register is split into two nibbles, one per endpoint, and
     * UEPn_BUF_MOD is the low bit of each endpoint's own nibble:
     *   UEP4_1_MOD  high nibble = UEP1, low nibble = UEP4
     *   UEP2_3_MOD  high nibble = UEP3, low nibble = UEP2
     * A clear nibble disables the endpoint, so the HID endpoints keep their
     * existing single 64-byte buffers untouched. */
    USBFSD->UEP4_1_MOD = USBFS_UEP1_RX_EN;
    USBFSD->UEP2_3_MOD = USBFS_UEP2_TX_EN;

    USBFSD->UEP0_DMA = (uint32_t)USBFS_EP0_Buf;
    USBFSD->UEP1_DMA = (uint32_t)Data_Buffer;
    USBFSD->UEP2_DMA = (uint32_t)USBFS_EP2_Buf;

    USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_RES_NAK;
    USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_RES_ACK;
    USBFSD->UEP1_RX_CTRL = USBFS_UEP_R_RES_ACK;
    USBFSD->UEP2_TX_CTRL = USBFS_UEP_T_RES_NAK;

#if defined(REIMU_DAP_V2) || defined(REIMU_MIDI_MODE)
    /* Same starting state as the HID pair: OUT arms, IN NAKs until the main
     * loop has a reply staged. A MIDI image arms the same two endpoints even
     * though it never transmits: leaving EP4 out of the MOD register would
     * make the descriptor claim a pipe the hardware does not implement, and a
     * host that opens it (amidi does, to write the OUT jack) would hang on the
     * first zero-length check instead of being NAKed. */
    USBFSD->UEP4_1_MOD |= USBFS_UEP4_TX_EN;
    USBFSD->UEP2_3_MOD |= USBFS_UEP3_RX_EN;
    USBFSD->UEP3_DMA = (uint32_t)USBFS_EP3_Buf;
    USBFSD->UEP4_DMA = (uint32_t)USBFS_EP4_Buf;
    USBFSD->UEP3_RX_CTRL = USBFS_UEP_R_RES_ACK;
    USBFSD->UEP4_TX_CTRL = USBFS_UEP_T_RES_NAK;
#endif

#ifdef REIMU_CDC_VCP
    /* Same starting state as both pairs above: OUT arms, IN NAKs until the main
     * loop has something staged. These three are the last endpoints the block
     * has, so nothing else can claim them afterwards. */
    USBFSD->UEP5_6_MOD = USBFS_UEP5_RX_EN | USBFS_UEP6_TX_EN;
    USBFSD->UEP7_MOD = USBFS_UEP7_TX_EN;

    USBFSD->UEP5_DMA = (uint32_t)USBFS_EP5_Buf;
    USBFSD->UEP6_DMA = (uint32_t)USBFS_EP6_Buf;
    USBFSD->UEP7_DMA = (uint32_t)USBFS_EP7_Buf;

    USBFSD->UEP5_RX_CTRL = USBFS_UEP_R_RES_ACK;
    USBFSD->UEP6_TX_CTRL = USBFS_UEP_T_RES_NAK;
    USBFSD->UEP7_TX_CTRL = USBFS_UEP_T_RES_NAK;
#endif

    /* Clear End-points Busy Status */
    for(uint8_t i=0; i<DEF_UEP_NUM; i++ )
    {
        USBFS_Endp_Busy[ i ] = 0;
    }
}

/*********************************************************************
 * @fn      USBFS_Device_Init
 *
 * @brief   Initializes USB device.
 *
 * @return  none
 */
void USBFS_Device_Init( FunctionalState sta )
{
    if( sta )
    {
        USBFSH->BASE_CTRL = USBFS_UC_RESET_SIE | USBFS_UC_CLR_ALL;
        Delay_Us( 10 );
        USBFS_Device_Endp_Init( );
        USBFSD->INT_EN = USBFS_UIE_SUSPEND | USBFS_UIE_BUS_RST | USBFS_UIE_TRANSFER;
        USBFSD->BASE_CTRL = USBFS_UC_DEV_PU_EN | USBFS_UC_INT_BUSY | USBFS_UC_DMA_EN;
        USBFSD->UDEV_CTRL = USBFS_UD_PD_DIS | USBFS_UD_PORT_EN;
        NVIC_EnableIRQ( USBFS_IRQn );
    }
    else
    {
        USBFSH->BASE_CTRL = USBFS_UC_RESET_SIE | USBFS_UC_CLR_ALL;
        Delay_Us( 10 );
        USBFSD->BASE_CTRL = 0x00;
        NVIC_DisableIRQ( USBFS_IRQn );
    }
}

/*********************************************************************
 * @fn      USBFS_Endp_DataUp
 *
 * @brief   usbfs device data upload
 *          input: endp  - end-point numbers
 *                 *pubf - data buffer
 *                 len   - load data length
 *                 mod   - 0: DEF_UEP_DMA_LOAD 1: DEF_UEP_CPY_LOAD
 *
 * @return  none
 */
uint8_t USBFS_Endp_DataUp(uint8_t endp, uint8_t *pbuf, uint16_t len, uint8_t mod)
{
    uint8_t endp_mode;
    uint8_t buf_load_offset;

    /* DMA config, endp_ctrl config, endp_len config */
    if( ( endp >= DEF_UEP1 ) && ( endp <= DEF_UEP7 ) )
    {
        if( USBFS_Endp_Busy[ endp ] == 0 )
        {
            if( (endp == DEF_UEP1) || (endp == DEF_UEP4) )
            {
                /* endp1/endp4 */
                endp_mode = USBFSD_UEP_MOD( 0 );
                if( endp == DEF_UEP1 )
                {
                    endp_mode = (uint8_t)( endp_mode >> 4 );
                }
            }
            else if( ( endp == DEF_UEP2 ) || ( endp == DEF_UEP3 ) )
            {
                /* endp2/endp3 */
                endp_mode = USBFSD_UEP_MOD( 1 );
                if( endp == DEF_UEP3 )
                {
                    endp_mode = (uint8_t)( endp_mode >> 4 );
                }
            }
            else if( ( endp == DEF_UEP5 ) || ( endp == DEF_UEP6 ) )
            {
                /* endp5/endp6 */
                endp_mode = USBFSD_UEP_MOD( 2 );
                if( endp == DEF_UEP6 )
                {
                    endp_mode = (uint8_t)( endp_mode >> 4 );
                }
            }
            else
            {
                /* endp7 */
                endp_mode = USBFSD_UEP_MOD( 3 );
            }

            if( endp_mode & USBFSD_UEP_TX_EN )
            {
                if( endp_mode & USBFSD_UEP_RX_EN )
                {
                    if( endp_mode & USBFSD_UEP_BUF_MOD )
                    {
                        if( USBFSD_UEP_TX_CTRL(endp) & USBFS_UEP_T_TOG )
                        {
                            buf_load_offset = 192;
                        }
                        else
                        {
                            buf_load_offset = 128;
                        }
                    }
                    else
                    {
                        buf_load_offset = 64;
                    }
                }
                else
                {
                    if( endp_mode & USBFSD_UEP_BUF_MOD )
                    {
                        /* double tx buffer */
                        if( USBFSD_UEP_TX_CTRL( endp ) & USBFS_UEP_T_TOG )
                        {
                            buf_load_offset = 64;
                        }
                        else
                        {
                            buf_load_offset = 0;
                        }
                    }
                    else
                    {
                        buf_load_offset = 0;
                    }
                }
                if( buf_load_offset == 0 )
                {
                    if( mod == DEF_UEP_DMA_LOAD )
                    {
                        /* DMA mode */
                        USBFSD_UEP_DMA( endp ) = (uint16_t)(uint32_t)pbuf;
                    }
                    else
                    {
                        /* copy mode */
                        memcpy( USBFSD_UEP_BUF( endp ), pbuf, len );
                    }
                }
                else
                {
                    memcpy( USBFSD_UEP_BUF( endp ) + buf_load_offset, pbuf, len );
                }
                /* Set end-point busy */
                USBFS_Endp_Busy[ endp ] = 0x01;
                /* tx length */
                USBFSD_UEP_TLEN( endp ) = len;
                /* response ack */
                USBFSD_UEP_TX_CTRL( endp ) = ( USBFSD_UEP_TX_CTRL( endp ) & ~USBFS_UEP_T_RES_MASK ) | USBFS_UEP_T_RES_ACK;
            }
        }
        else
        {
            return 1;
        }
    }
    else
    {
        return 1;
    }
    return 0;
}



/*********************************************************************
 * @fn      USBFS_IRQHandler
 *
 * @brief   This function handles HD-FS exception.
 *
 * @return  none
 */
void USBFS_IRQHandler_C( void )
{
    uint8_t  intflag, intst, errflag;
    uint16_t len;

    intflag = USBFSD->INT_FG;
    intst   = USBFSD->INT_ST;

#ifdef REIMU_DUAL_TRANSPORT
    /* A personality switch is in progress. Clearing the flag and returning is
     * what makes the quiesce window short: the switch is a main-loop job that
     * holds the port powerless for a few milliseconds, and there is nothing a
     * transfer that was in flight could still be delivered to. Leaving the flag
     * set would re-enter this handler until the switch ran; leaving it unset
     * silently would keep the interrupt line low and let the next transfer land
     * on an endpoint table that is about to be rebuilt. Acknowledging and
     * dropping is the only answer that is both. */
    if ( uUSB_Quiescing )
    {
        USBFSD->INT_FG = (uint8_t)(intflag & (uint8_t)(USBFS_UIF_TRANSFER | USBFS_UIF_BUS_RST
                                                      | USBFS_UIF_SUSPEND | USBFS_UIF_FIFO_OV));
        return;
    }
#endif

    if( intflag & USBFS_UIF_TRANSFER )
    {
        switch( intst & USBFS_UIS_TOKEN_MASK )
        {
            /* data-in stage processing */
            case USBFS_UIS_TOKEN_IN:
                switch( intst & ( USBFS_UIS_TOKEN_MASK | USBFS_UIS_ENDP_MASK ) )
                {
                    /* end-point 0 data in interrupt */
                    case USBFS_UIS_TOKEN_IN | DEF_UEP0:
                        if( USBFS_SetupReqLen == 0 )
                        {
                            USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG | USBFS_UEP_R_RES_ACK;
                        }
						
                        if ( ( USBFS_SetupReqType & USB_REQ_TYP_MASK ) != USB_REQ_TYP_STANDARD )
                        {
                            /* Non-standard request endpoint 0 Data upload */
                        }
                        else
                        {
                            switch( USBFS_SetupReqCode )
                            {
                                case USB_GET_DESCRIPTOR:
                                    len = USBFS_SetupReqLen >= DEF_USBD_UEP0_SIZE ? DEF_USBD_UEP0_SIZE : USBFS_SetupReqLen;
                                    memcpy( USBFS_EP0_Buf, pUSBFS_Descr, len );
                                    USBFS_SetupReqLen -= len;
                                    pUSBFS_Descr += len;
                                    USBFSD->UEP0_TX_LEN = len;
                                    USBFSD->UEP0_TX_CTRL ^= USBFS_UEP_T_TOG;
                                    break;

                                case USB_SET_ADDRESS:
                                    USBFSD->DEV_ADDR = (USBFSD->DEV_ADDR & USBFS_UDA_GP_BIT) | USBFS_DevAddr;
                                    break;

                                default:
                                        break;
                            }
                        }
                        break;



                        /* end-point 2 data in interrupt */
                        case USBFS_UIS_TOKEN_IN | DEF_UEP2:
                            
                            USBFSD->UEP2_TX_CTRL = (USBFSD->UEP2_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_NAK;
							USBFSD->UEP2_TX_CTRL ^= USBFS_UEP_T_TOG;
                            USBFS_Endp_Busy[ DEF_UEP2 ] = 0;
                            break;

#if defined(REIMU_DAP_V2) || defined(REIMU_MIDI_MODE)
                    /* end-point 4 data in interrupt (CMSIS-DAP v2 replies, or
                     * the USB-MIDI IN pipe this device never stages).
                     * Same shape as UEP2: back to NAK, flip the prepared
                     * toggle, drop the busy flag. Nothing else: a reply is at
                     * most one packet long, so the next one can be staged as
                     * soon as the main loop comes round. */
                    case USBFS_UIS_TOKEN_IN | DEF_UEP4:
                            USBFSD->UEP4_TX_CTRL = (USBFSD->UEP4_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_NAK;
                            USBFSD->UEP4_TX_CTRL ^= USBFS_UEP_T_TOG;
                            USBFS_Endp_Busy[ DEF_UEP4 ] = 0;
                            break;
#endif

#ifdef REIMU_CDC_VCP
                    /* end-point 6 data in interrupt (serial port bytes leaving
                     * the bridge). Identical shape to UEP2/UEP4: back to NAK,
                     * flip the prepared toggle, drop the busy flag so the main
                     * loop can stage the next packet. */
                    case USBFS_UIS_TOKEN_IN | DEF_UEP6:
                            USBFSD->UEP6_TX_CTRL = (USBFSD->UEP6_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_NAK;
                            USBFSD->UEP6_TX_CTRL ^= USBFS_UEP_T_TOG;
                            /* Not just USBFS_Endp_Busy: the class layer also
                             * releases the TX ring bytes here, and only here,
                             * because this interrupt is the only proof the host
                             * took them. */
                            USB_CDC_OnEp6In();
                            break;

                    /* end-point 7 data in interrupt (SERIAL_STATE). Same again;
                     * the notification is rebuilt by the main loop each time. */
                    case USBFS_UIS_TOKEN_IN | DEF_UEP7:
                            USBFSD->UEP7_TX_CTRL = (USBFSD->UEP7_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_NAK;
                            USBFSD->UEP7_TX_CTRL ^= USBFS_UEP_T_TOG;
                            USB_CDC_OnEp7In();
                            break;
#endif


                    default :
                        break;
                }
                break;

            /* data-out stage processing */
            case USBFS_UIS_TOKEN_OUT:
                switch( intst & ( USBFS_UIS_TOKEN_MASK | USBFS_UIS_ENDP_MASK ) )
                {
                    /* end-point 0 data out interrupt */
                    case USBFS_UIS_TOKEN_OUT | DEF_UEP0:
                            if( intst & USBFS_UIS_TOG_OK )
                            {
                                if ( ( USBFS_SetupReqType & USB_REQ_TYP_MASK ) != USB_REQ_TYP_STANDARD )
                                {
                                    if (( USBFS_SetupReqType & USB_REQ_TYP_MASK ) == USB_REQ_TYP_CLASS)
                                    {
                                        switch( USBFS_SetupReqCode )
                                        {
                                            case HID_SET_REPORT:
                                                memcpy(&HID_Report_Buffer[0],USBFS_EP0_Buf,DEF_USBD_UEP0_SIZE);
                                                HID_Set_Report_Flag = SET_REPORT_WAIT_DEAL;
                                                USB_HID_Probe_OnSetupReport(
                                                    (const uint8_t *)USBFS_EP0_Buf,
                                                    (USBFS_SetupReqLen > DEF_USBD_UEP0_SIZE) ? DEF_USBD_UEP0_SIZE : USBFS_SetupReqLen );
                                                USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_NAK;
                                                break;
#ifdef REIMU_CDC_VCP
                                            /* SET_LINE_CODING is the one CDC
                                             * request with a data stage; the
                                             * seven payload bytes have just
                                             * landed in USBFS_EP0_Buf. Clearing
                                             * SetupReqLen matches the SDK's
                                             * SimulateCDC-HID driver, so the
                                             * following zero-length status IN
                                             * sees an empty counter. The status
                                             * packet itself must be armed here:
                                             * nothing else stages EP0 TX after
                                             * an OUT data stage, so without
                                             * this the host's status IN is
                                             * NAKed until its 5 s timeout --
                                             * measured 2026-10-09 as 5.3 s per
                                             * genuine SET_LINE_CODING on Linux
                                             * (and the same stall breaks
                                             * STCISP's baud switches on
                                             * Windows). Mirrors the no-data
                                             * OUT path at SETUP time below. */
                                            case CDC_SET_LINE_CODING:
                                                USBFS_SetupReqLen = 0;
                                                USB_CDC_OnSetupOutData();
                                                USBFSD->UEP0_TX_LEN  = 0;
                                                USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_ACK;
                                                break;
#endif
                                            default:
                                                break;
                                        }
                                    }
                                }
                                else
                                {
                                    /* Standard request end-point 0 Data download */
                                    /* Add your code here */
                                }

                            }
                            break;

                    /* end-point 1 data out interrupt */
                    case USBFS_UIS_TOKEN_OUT | DEF_UEP1:
                        if ( intst & USBFS_UIS_TOG_OK )
                        {
                            uint8_t block = RingBuffer_Comm.LoadPtr;
                            /* Toggle the OUT data toggle for the next packet. */
                            USBFSD->UEP1_RX_CTRL ^= USBFS_UEP_R_TOG;
                            if( USB_HID_Probe_OnEp1Out( &Data_Buffer[block * DEF_USBD_FS_PACK_SIZE],
                                                        USBFSD->RX_LEN ) )
                            {
                                /* Adapter consumed the report in place. Keep EP1
                                 * armed at the buffer start instead of filling
                                 * the probe ring buffer. */
                                USBFSD->UEP1_DMA = (uint32_t)Data_Buffer;
                                USBFSD->UEP1_RX_CTRL = (USBFSD->UEP1_RX_CTRL & ~USBFS_UEP_R_RES_MASK) | USBFS_UEP_R_RES_ACK;
                                break;
                            }
                            /* Write In Buffer */
                            RingBuffer_Comm.PackLen[RingBuffer_Comm.LoadPtr] = USBFSD->RX_LEN;
                            RingBuffer_Comm.LoadPtr ++;
                            if(RingBuffer_Comm.LoadPtr == DEF_Ring_Buffer_Max_Blks)
                            {
                                RingBuffer_Comm.LoadPtr = 0;
                            }
                            USBFSD->UEP1_DMA = (uint32_t)(&Data_Buffer[(RingBuffer_Comm.LoadPtr) * DEF_USBD_FS_PACK_SIZE]);
                            RingBuffer_Comm.RemainPack ++;
                            if(RingBuffer_Comm.RemainPack >= DEF_Ring_Buffer_Max_Blks-DEF_RING_BUFFER_REMINE)
                            {
                                USBFSD->UEP1_RX_CTRL = (USBFSD->UEP1_RX_CTRL & ~USBFS_UEP_R_RES_MASK) | USBFS_UEP_R_RES_NAK;
                                RingBuffer_Comm.StopFlag = 1;
                            }
                        }
                        break;
#if defined(REIMU_DAP_V2) || defined(REIMU_MIDI_MODE)
                    /* end-point 3 data out interrupt (CMSIS-DAP v2 commands, or
                     * USB-MIDI event packets).
                     * EP3 uses a single buffer that never moves, so unlike EP1
                     * there is no ring pointer to rewind: flipping the toggle
                     * and staying in ACK is all the re-arming it needs. One
                     * packet is one DAP command; the class layer copies it out
                     * before the next packet lands on the same buffer. */
                    case USBFS_UIS_TOKEN_OUT | DEF_UEP3:
                        if ( intst & USBFS_UIS_TOG_OK )
                        {
                            USBFSD->UEP3_RX_CTRL ^= USBFS_UEP_R_TOG;
#if defined(REIMU_MIDI_MODE)
                            /* A MIDI transfer is up to 16 event packets, all
                             * of which have to reach the interpretation ring in
                             * one go -- splitting them would still work, but
                             * the packets are already aligned to the buffer and
                             * there is no reason to make the hook stateful. */
                            USB_MIDI_OnEp3Out( USBFS_EP3_Buf, (uint16_t)USBFSD->RX_LEN );
#elif defined(REIMU_DUAL_TRANSPORT)
                            /* One endpoint, two transports, one owner at a time
                             * (usb_personality.h). The dispatch is a test and a
                             * direct call, not an indirect one through a
                             * function pointer: EP3 carries at most one packet
                             * per frame either way, so the cost is irrelevant,
                             * but a stored pointer would be a second variable
                             * that has to be kept in step with the personality
                             * and with the descriptor the host was enumerated
                             * with -- and a stale one would hand a DAP command
                             * to the MIDI decoder, which would then light LEDs
                             * from the middle of a debug sequence. The
                             * personality byte is the single source of truth
                             * for all three, and it is only written with the
                             * USB interrupt masked. */
                            if ( USB_Personality_Get() == USB_PERSONALITY_MIDI )
                            {
                                USB_MIDI_OnEp3Out( USBFS_EP3_Buf, (uint16_t)USBFSD->RX_LEN );
                            }
                            else
                            {
                                USB_DAP_V2_OnEp3Out( USBFS_EP3_Buf, (uint16_t)USBFSD->RX_LEN );
                            }
#else
                            USB_DAP_V2_OnEp3Out( USBFS_EP3_Buf, (uint16_t)USBFSD->RX_LEN );
#endif
                        }
                        break;
#endif
#ifdef REIMU_CDC_VCP
                    /* end-point 5 data out interrupt (host -> serial bridge).
                     * EP5 uses a single buffer that never moves, so unlike EP1
                     * there is no ring pointer to rewind: flipping the toggle
                     * and staying in ACK is all the re-arming it needs.
                     * usb_cdc_acm.c copies the packet out before the next one
                     * lands on the same buffer. */
                    case USBFS_UIS_TOKEN_OUT | DEF_UEP5:
                        if ( intst & USBFS_UIS_TOG_OK )
                        {
                            USBFSD->UEP5_RX_CTRL ^= USBFS_UEP_R_TOG;
                            USB_CDC_OnEp5Out( USBFS_EP5_Buf, (uint16_t)USBFSD->RX_LEN );
                        }
                        break;
#endif
                    default:
                        break;

                }
                break;

            /* Setup stage processing */
            case USBFS_UIS_TOKEN_SETUP:
                USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG|USBFS_UEP_T_RES_NAK;
                USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG|USBFS_UEP_R_RES_NAK;
                /* Store All Setup Values */
                USBFS_SetupReqType  = pUSBFS_SetupReqPak->bRequestType;
                USBFS_SetupReqCode  = pUSBFS_SetupReqPak->bRequest;
                USBFS_SetupReqLen   = pUSBFS_SetupReqPak->wLength;
                USBFS_SetupReqValue = pUSBFS_SetupReqPak->wValue;
                USBFS_SetupReqIndex = pUSBFS_SetupReqPak->wIndex;
                len = 0;
                errflag = 0;
                if ( ( USBFS_SetupReqType & USB_REQ_TYP_MASK ) != USB_REQ_TYP_STANDARD )
                {
                    if (( USBFS_SetupReqType & USB_REQ_TYP_MASK ) == USB_REQ_TYP_CLASS)
                    {
                        switch( USBFS_SetupReqCode )
                        {
                            case HID_SET_REPORT:
                                break;

#ifdef REIMU_CDC_VCP
                            /* CDC-ACM control requests. Opposite numbers to
                             * every HID request above, so the opcode alone
                             * separates the two; wIndex is still checked because
                             * it is the only thing that says which interface a
                             * request is really addressed to. */
                            case CDC_SET_LINE_CODING:
                            case CDC_GET_LINE_CODING:
                            case CDC_SET_CONTROL_LINE_STATE:
                            case CDC_SEND_BREAK:
                                if( USBFS_SetupReqIndex != DEF_USB_CDC_IF_CONTROL )
                                {
                                    errflag = 0xFF;
                                }
                                else if( USB_CDC_OnSetupClass( USBFS_EP0_Buf, DEF_USBD_UEP0_SIZE )
                                         == CDC_SETUP_STALL )
                                {
                                    errflag = 0xFF;
                                }
                                break;
#endif

                            case HID_GET_REPORT:
                                if( USBFS_SetupReqIndex == 0x00 )
                                {
                                    uint16_t rlen = USB_HID_Probe_OnGetReport( USBFS_EP0_Buf, DEF_USBD_UEP0_SIZE );
                                    if( rlen > 0 )
                                    {
                                        if( USBFS_SetupReqLen > rlen )
                                        {
                                            USBFS_SetupReqLen = rlen;
                                        }
                                        len = rlen;
                                    }
                                    else
                                    {
                                        len = DEF_USBD_UEP0_SIZE;
                                        memcpy(USBFS_EP0_Buf,&HID_Report_Buffer[0],DEF_USBD_UEP0_SIZE);
                                    }
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                                break;

                            case HID_SET_IDLE:
                                if( USBFS_SetupReqIndex == 0x00 )
                                {
                                    USBFS_HidIdle = USBFS_EP0_Buf[ 3 ];
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                                break;

                            case HID_SET_PROTOCOL:
                                if( USBFS_SetupReqIndex == 0x00 )
                                {
                                    USBFS_HidProtocol = USBFS_EP0_Buf[ 2 ];
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                                break;

                            case HID_GET_IDLE:
                                if( USBFS_SetupReqIndex == 0x00 )
                                {
                                    USBFS_EP0_Buf[ 0 ] = USBFS_HidIdle;
                                    len = 1;
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                                break;
                            case HID_GET_PROTOCOL:
                                if( USBFS_SetupReqIndex == 0x00 )
                                {
                                    USBFS_EP0_Buf[ 0 ] = USBFS_HidProtocol;
                                    len = 1;
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                                break;
                            default:
                                errflag = 0xFF;
                                break;
                        }
                    }
                }
                else
                {
                    /* usb standard request processing */
                    switch( USBFS_SetupReqCode )
                    {
                        /* get device/configuration/string/report/... descriptors */
                        case USB_GET_DESCRIPTOR:
                            switch( (uint8_t)(USBFS_SetupReqValue>>8) )
                            {
                                /* get usb device descriptor */
                                case USB_DESCR_TYP_DEVICE:
                                    pUSBFS_Descr = MyDevDescr;
                                    len = DEF_USBD_DEVICE_DESC_LEN;
                                    break;

                                /* get usb configuration descriptor.
                                 * USB_Descriptor_Config()/ConfigLen() are the
                                 * personality the device is presenting right
                                 * now: a compile-time constant in every image
                                 * with one personality, and the live one in the
                                 * dual image. Taking both from the same call is
                                 * what keeps the announced length and the bytes
                                 * served from disagreeing across a switch. */
                                case USB_DESCR_TYP_CONFIG:
                                    pUSBFS_Descr = USB_Descriptor_Config();
                                    len = USB_Descriptor_ConfigLen();
									break;
                              /* get usb report descriptor */
                              case USB_DESCR_TYP_REPORT:
                                    if (USBFS_SetupReqIndex == 0)
                                    {
                                        pUSBFS_Descr = MyHIDReportDesc;
                                        len = DEF_USBD_REPORT_DESC_LEN;
                                    }
                                    else
                                    {
                                        errflag = 0xFF;
                                    }
                                    break;
                                /* get hid descriptor */
                                case USB_DESCR_TYP_HID:
                                    if (USBFS_SetupReqIndex == 0)
                                    {
                                        /* Offset 18 is the HID descriptor inside
                                         * the configuration: 9 configuration
                                         * bytes + 9 interface bytes. Every
                                         * personality starts with the same 41
                                         * bytes (config header, interface 0, HID,
                                         * EP1, EP2), so this offset holds for all
                                         * of them -- which is why it is derived
                                         * from the live configuration rather than
                                         * from a fixed array. */
                                        pUSBFS_Descr = &USB_Descriptor_Config()[18];
                                        len = 0x09;
                                    }
                                    else
                                    {
                                        errflag = 0xFF;
                                    }
                                    break;

                                /* get usb string descriptor */
                                case USB_DESCR_TYP_STRING:
                                    switch( (uint8_t)(USBFS_SetupReqValue&0xFF) )
                                    {
                                        /* Descriptor 0, Language descriptor */
                                        case DEF_STRING_DESC_LANG:
                                            pUSBFS_Descr = MyLangDescr;
                                            len = DEF_USBD_LANG_DESC_LEN;
                                            break;

                                        /* Descriptor 1, Manufacturers String descriptor */
                                        case DEF_STRING_DESC_MANU:
                                            pUSBFS_Descr = MyManuInfo;
                                            len = DEF_USBD_MANU_DESC_LEN;
                                            break;

                                        /* Descriptor 2, Product String descriptor */
                                        case DEF_STRING_DESC_PROD:
                                            pUSBFS_Descr = MyProdInfo;
                                            len = DEF_USBD_PROD_DESC_LEN;
                                            break;

                                        /* Descriptor 3, Serial-number String descriptor */
                                        case DEF_STRING_DESC_SERN:
#ifdef MOEPCB_RUNTIME_DEVICE_ID
                                            pUSBFS_Descr = MoEPCB_SerialNumberDescriptor;
                                            len = MoEPCB_SerialNumberDescriptor[0];
#else
                                            pUSBFS_Descr = MySerNumInfo;
                                            len = DEF_USBD_SN_DESC_LEN;
#endif
                                            break;
#if defined(REIMU_MIDI_MODE)
                                            /* String descriptor 4 in a MIDI
                                             * image: the MIDIStreaming
                                             * interface's name. Same index,
                                             * different interface -- the v2
                                             * interface does not exist here,
                                             * and a host that asked for 4 would
                                             * otherwise get a STALL for the
                                             * name this device's own descriptor
                                             * points at. */
                                            case DEF_STRING_DESC_MIDI:
                                                pUSBFS_Descr = MyMidiInfo;
                                                len = DEF_USBD_MIDI_DESC_LEN;
                                                break;
#elif defined(REIMU_DUAL_TRANSPORT)
                                            /* String descriptor 4 in a dual
                                             * image: whichever of the two
                                             * interfaces that slot names in the
                                             * configuration being served -- the
                                             * v2 vendor interface (DAP) or the
                                             * MIDIStreaming interface (MIDI).
                                             * Both arrays are linked, so picking
                                             * by symbol presence is not possible
                                             * here; the personality decides, and
                                             * it is the same byte the EP3
                                             * dispatcher and the configuration
                                             * choice read. */
                                            case DEF_STRING_DESC_MIDI:
                                                pUSBFS_Descr = USB_Personality_InterfaceName();
                                                len = USB_Personality_InterfaceNameLen();
                                                break;
#elif defined(REIMU_DAP_V2)
                                            /* String descriptor 4: the name of
                                             * the v2 interface, which is what
                                             * iInterface 4 in that interface
                                             * descriptor points at. */
                                            case DEF_STRING_DESC_DAP_V2:
                                                pUSBFS_Descr = MyDapV2Info;
                                                len = DEF_USBD_DAP_V2_DESC_LEN;
                                                break;
#endif
#ifdef REIMU_CDC_VCP
                                            /* String descriptor 5: the name of
                                             * the serial interface. */
                                            case DEF_STRING_DESC_CDC:
                                                pUSBFS_Descr = MyCdcInfo;
                                                len = DEF_USBD_CDC_DESC_LEN;
                                                break;
#endif

                                        default:
                                            errflag = 0xFF;
                                            break;
                                    }
                                    break;
  
                                default :
                                    errflag = 0xFF;
                                    break;
                            }

                            /* Copy Descriptors to Endp0 DMA buffer */
                            if( USBFS_SetupReqLen>len )
                            {
                                USBFS_SetupReqLen = len;
                            }
                            len = (USBFS_SetupReqLen >= DEF_USBD_UEP0_SIZE) ? DEF_USBD_UEP0_SIZE : USBFS_SetupReqLen;
                            memcpy( USBFS_EP0_Buf, pUSBFS_Descr, len );
                            pUSBFS_Descr += len;
                            break;

                        /* Set usb address */
                        case USB_SET_ADDRESS:
                            USBFS_DevAddr = (uint8_t)( USBFS_SetupReqValue & 0xFF );
                            break;

                        /* Get usb configuration now set */
                        case USB_GET_CONFIGURATION:
                            USBFS_EP0_Buf[ 0 ] = USBFS_DevConfig;
                            if( USBFS_SetupReqLen > 1 )
                            {
                                USBFS_SetupReqLen = 1;
                            }
                            break;

                        /* Set usb configuration to use */
                        case USB_SET_CONFIGURATION:
                            USBFS_DevConfig = (uint8_t)( USBFS_SetupReqValue & 0xFF );
                            USBFS_DevEnumStatus = 0x01;
                            break;

                        /* Clear or disable one usb feature */
                        case USB_CLEAR_FEATURE:
                            if( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_DEVICE )
                            {
                                /* clear one device feature */
                                if( (uint8_t)( USBFS_SetupReqValue & 0xFF ) == USB_REQ_FEAT_REMOTE_WAKEUP )
                                {
                                    /* clear usb sleep status, device not prepare to sleep */
                                    USBFS_DevSleepStatus &= ~0x01;
                                }
                            }
                            else if ( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_ENDP )
                            {
                                if( (uint8_t)( USBFS_SetupReqValue & 0xFF ) == USB_REQ_FEAT_ENDP_HALT )
                                {
                                    switch( (uint8_t)(USBFS_SetupReqIndex&0xFF) )
                                    {
                                        case ( DEF_UEP_OUT | DEF_UEP1 ):
                                            /* Set End-point 1 OUT ACK */
                                            USBFSD->UEP1_RX_CTRL =  USBFS_UEP_R_RES_ACK;
                                            break;

                                        case ( DEF_UEP_IN | DEF_UEP2 ):
                                            /* Set End-point 2 IN NAK */
                                            USBFSD->UEP2_TX_CTRL =  USBFS_UEP_T_RES_NAK;
                                            break;

                                        default:
                                            errflag = 0xFF;
                                            break;
                                    }
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                            }
                            else
                            {
                                errflag = 0xFF;
                            }
                            break;

                        /* set or enable one usb feature */
                        case USB_SET_FEATURE:
                            if( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_DEVICE )
                            {
                                /* Set Device Feature */
                                if( (uint8_t)( USBFS_SetupReqValue & 0xFF ) == USB_REQ_FEAT_REMOTE_WAKEUP )
                                {
                                    if( USB_Descriptor_Config()[ 7 ] & 0x20 )
                                    {
                                        /* Set Wake-up flag, device prepare to sleep */
                                        USBFS_DevSleepStatus |= 0x01;
                                    }
                                    else
                                    {
                                        errflag = 0xFF;
                                    }
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                            }
                            else if( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_ENDP )
                            {
                                /* Set End-point Feature */
                                if( (uint8_t)( USBFS_SetupReqValue & 0xFF ) == USB_REQ_FEAT_ENDP_HALT )
                                {

                                    switch( (uint8_t)(USBFS_SetupReqIndex&0xFF) )
                                    {
                                        case ( DEF_UEP_OUT | DEF_UEP1 ):
                                            USBFSD->UEP1_RX_CTRL = ( USBFSD->UEP1_RX_CTRL & ~USBFS_UEP_R_RES_MASK ) | USBFS_UEP_R_RES_STALL;
                                            break;
	                                    case ( DEF_UEP_IN | DEF_UEP2 ):
                                            USBFSD->UEP2_TX_CTRL = ( USBFSD->UEP2_TX_CTRL & ~USBFS_UEP_T_RES_MASK ) | USBFS_UEP_T_RES_STALL;
                                            break;

                                        default:
                                            errflag = 0xFF;
                                            break;
                                    }
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                            }
                            else
                            {
                                errflag = 0xFF;
                            }
                            break;

                        /* This request allows the host to select another setting for the specified interface  */
                        case USB_GET_INTERFACE:
                            USBFS_EP0_Buf[0] = 0x00;
                            if ( USBFS_SetupReqLen > 1 )
                            {
                                USBFS_SetupReqLen = 1;
                            }
                            break;

                        case USB_SET_INTERFACE:
                            break;

                        /* host get status of specified device/interface/end-points */
                        case USB_GET_STATUS:
                            USBFS_EP0_Buf[ 0 ] = 0x00;
                            USBFS_EP0_Buf[ 1 ] = 0x00;

                            if ( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_DEVICE )
                            {
                                if( USBFS_DevSleepStatus & 0x01 )
                                {
                                    USBFS_EP0_Buf[ 0 ] = 0x02;
                                }
                            }
                            else if( ( USBFS_SetupReqType & USB_REQ_RECIP_MASK ) == USB_REQ_RECIP_ENDP )
                            {
                                if((uint8_t)(USBFS_SetupReqIndex&0xFF) == ( DEF_UEP_OUT |DEF_UEP1 ))
                                {
                                    if( ( USBFSD->UEP1_RX_CTRL & USBFS_UEP_R_RES_MASK ) == USBFS_UEP_R_RES_STALL )
                                    {
                                        USBFS_EP0_Buf[ 0 ] = 0x01;
                                    }
                                }
                                else if((uint8_t)(USBFS_SetupReqIndex&0xFF) == ( DEF_UEP_IN | DEF_UEP2 ))
                                {
                                    if( ( USBFSD->UEP2_TX_CTRL & USBFS_UEP_T_RES_MASK ) == USBFS_UEP_T_RES_STALL )
                                    {
                                        USBFS_EP0_Buf[ 0 ] = 0x01;
                                    }
                                }
                                else
                                {
                                    errflag = 0xFF;
                                }
                            }
                            else
                            {
                                errflag = 0xFF;
                            }

                            if ( USBFS_SetupReqLen > 2 )
                            {
                                USBFS_SetupReqLen = 2;
                            }

                            break;

                        default:
                            errflag = 0xFF;
                            break;
                    }
                }

                /* errflag = 0xFF means a request not support or some errors occurred, else correct */
                if( errflag == 0xFF)
                {
                    /* if one request not support, return stall */
                    USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG|USBFS_UEP_T_RES_STALL;
                    USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG|USBFS_UEP_R_RES_STALL;
                }
                else
                {
                    /* end-point 0 data Tx/Rx */
                    if( USBFS_SetupReqType & DEF_UEP_IN )
                    {
                        len = ( USBFS_SetupReqLen > DEF_USBD_UEP0_SIZE )? DEF_USBD_UEP0_SIZE : USBFS_SetupReqLen;
                        USBFS_SetupReqLen -= len;
                        USBFSD->UEP0_TX_LEN  = len;
                        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG|USBFS_UEP_T_RES_ACK;
                    }
                    else
                    {
                        if( USBFS_SetupReqLen == 0 )
                        {
                            USBFSD->UEP0_TX_LEN  = 0;
                            USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG|USBFS_UEP_T_RES_ACK;
                        }
                        else
                        {
                            USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG|USBFS_UEP_R_RES_ACK;
                        }
                    }
                }
                break;

            default :
                break;
        }
        USBFSD->INT_FG = USBFS_UIF_TRANSFER;
    }
    else if( intflag & USBFS_UIF_BUS_RST )
    {
        /* usb reset interrupt processing */
        USBFS_DevConfig = 0;
        USBFS_DevAddr = 0;
        USBFS_DevSleepStatus = 0;
        USBFS_DevEnumStatus = 0;

        USBFSD->DEV_ADDR = 0;
        USBFS_Device_Endp_Init( );
        USB_HID_Probe_OnBusReset();
        /* Separate from the HID hook so a target that only speaks v2 still
         * gets told; both are weak no-ops when neither transport is built. */
        USB_DAP_V2_OnBusReset();
#ifdef REIMU_MIDI_MODE
        /* Same endpoints, so the MIDI interpretation ring needs the same
         * notice: anything queued from the session that just ended refers to
         * notes the new host never sent. */
        USB_MIDI_OnBusReset();
#endif
#ifdef REIMU_DUAL_TRANSPORT
        /* Both transports, always -- not the one the personality says.
         *
         * The two hooks touch only their own ring and counters (they publish a
         * "reset pending" flag that their own service loop acts on), so calling
         * both costs two volatiles and cannot cross-contaminate. Selecting by
         * personality would leave the OTHER transport holding whatever it had
         * queued when the bus was reset, and that queue is exactly what gets
         * answered into the new session the next time the key swings back. A
         * reset means "nobody is listening any more" for every transport in the
         * image, so every transport is told.
         *
         * That reset also covers the re-enumeration USB_Personality_Service()
         * performs: the host resets the bus on a fresh connect, this branch runs,
         * and the switch's own explicit clear is the belt to this braces --
         * present because a switch must not DEPEND on a host sending a reset it
         * is entitled not to. */
        USB_MIDI_OnBusReset();
#endif
#ifdef REIMU_CDC_VCP
        /* And the same for the serial port. USBFS_Device_Endp_Init() above has
         * already cleared USBFS_Endp_Busy[] and re-armed EP5, so the class layer
         * only has to rewind its own rings and drop the modem flags. */
        USB_CDC_OnBusReset();
#endif
        USBFSD->INT_FG = USBFS_UIF_BUS_RST;
    }
    else if( intflag & USBFS_UIF_SUSPEND )
    {
        USBFSD->INT_FG = USBFS_UIF_SUSPEND;
        Delay_Us(10);
        /* usb suspend interrupt processing */
        if( USBFSD->MIS_ST & USBFS_UMS_SUSPEND )
        {
            USBFS_DevSleepStatus |= 0x02;
            if( USBFS_DevSleepStatus == 0x03 )
            {
                /* Handling usb sleep here */
            }
        }
        else
        {
            USBFS_DevSleepStatus &= ~0x02;
        }

    }
    else
    {
        /* other interrupts */
        USBFSD->INT_FG = intflag;
    }
}

/*********************************************************************
 * @fn      USBFS_Send_Resume
 *
 * @brief   USBFS device sends wake-up signal to host
 *
 * @return  none
 */
void USBFS_Send_Resume( void )
{
    USBFSD->UDEV_CTRL ^= USBFS_UD_LOW_SPEED;
    Delay_Ms( 5 );
    USBFSD->UDEV_CTRL ^= USBFS_UD_LOW_SPEED;
    Delay_Ms( 1 );
}
