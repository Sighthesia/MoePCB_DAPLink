#!/usr/bin/env python3
"""test_panel_key_ble.py - host build of the radio switch, without a radio.

What it protects
----------------
The panel key's >= 1.5 s tier switches BLE advertising on and off
(firmware/dap/panel_key_ble.c -> MoEPCB_BleWchSetAdvertising() in
firmware/dap/moepcb_ble_wch_runtime.c). Four things about it are the kind that
compile, look right, and are wrong on the board:

1. The switch must actually invert: one long press off, the next on.

2. A disconnect must NOT undo a user "off". The WCH V1.4 Peripheral example
   restarts advertising from its link-terminated event, and this firmware did
   the same, unconditionally. With that code left alone the user switches the
   radio off, the terminated link (or any later disconnect) delivers
   LINK_TERMINATED, the handler switches advertising back on -- and the switch
   has done nothing exactly when it matters. Test 2 of DisconnectGateTest is
   written so it fails when the gate is removed: it drives the real
   ble_state_changed() with a real GAP_LINK_TERMINATED_EVENT and asserts that
   no GAPROLE_ADVERT_ENABLED=1 was written.

3. Switching off while connected must terminate the link BEFORE writing the
   advertiser parameter. GAPROLE_ADVERT_ENABLED=0 says nothing about an
   existing connection, so the other order leaves a live link behind a switch
   that reads "off". Both orders give the same return values; only call order
   tells them apart, which is why the harness records the calls in order.

4. A refused write must change nothing and must be reported as a failure, not
   as flipped state -- and the feedback differs (4 blinks, not 1/2), which is
   only possible if the outcome is taken from the return code.

How the harness works
---------------------
Same shape as test_panel_key.py: the real sources are compiled against stub
headers and driven by a C harness with a hand-driven clock. Two differences,
both forced by what is under test:

  * The WCH stack is stubbed at the header level (ch32v20x*.h, wchble.h): just
    the declarations moepcb_ble_wch_runtime.c names. The two calls that matter,
    GAPRole_SetParameter() and GAPRole_TerminateLink(), are implemented by the
    harness so they can be counted and ordered.
  * The harness is a script interpreter: each test passes a program name that
    is matched against real code paths, e.g. "refused" makes the next
    SetParameter return INVALIDPARAMETER.

Reaching into the code under test
---------------------------------
The disconnect test calls ble_state_changed() -- a static function -- directly,
so the harness #includes the .c file. Queueing a TMOS event would only test the
queue, not the handler. That is why the stub headers exist at all: the file has
to compile for its internal callback to be callable.

Usage:
    python3 -m unittest firmware/tools/test_panel_key_ble.py -v
    python3 firmware/tools/test_panel_key_ble.py -v

Requires a host C compiler (cc). Skipped, not failed, when there is none.
"""

import os
import shutil
import subprocess
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP = os.path.join(os.path.dirname(HERE), "dap")
PANEL_KEY_C = os.path.join(DAP, "panel_key.c")
PANEL_KEY_BLE_C = os.path.join(DAP, "panel_key_ble.c")

# The board / SDK header, cut down to what moepcb_ble_wch_runtime.c and the
# panel key sources name. Types are real; values are only as meaningful as this
# test needs.
STUB_CH32V20X = textwrap.dedent(
    """\
    #ifndef STUB_CH32V20X_H
    #define STUB_CH32V20X_H
    #include <stdint.h>
    #include <stddef.h>

    typedef struct { volatile uint32_t BSHR; volatile uint32_t BCR; } GPIO_TypeDef;
    extern GPIO_TypeDef stub_gpioa;
    #define GPIOA (&stub_gpioa)

    typedef struct { uint32_t HSE_CAL_CTRL; } OSC_TypeDef;
    extern OSC_TypeDef *stub_osc;
    #define OSC (stub_osc)

    typedef enum { GPIO_Speed_50MHz = 3 } GPIOSpeed_TypeDef;
    typedef enum { GPIO_Mode_Out_PP = 1 } GPIOMode_TypeDef;
    typedef struct {
        uint16_t GPIO_Pin;
        GPIOSpeed_TypeDef GPIO_Speed;
        GPIOMode_TypeDef GPIO_Mode;
    } GPIO_InitTypeDef;

    typedef enum { Bit_RESET = 0, Bit_SET } BitAction;
    typedef enum { DISABLE = 0, ENABLE = 1 } FunctionalState;

    #define GPIO_Pin_0 ((uint16_t)0x0001)
    #define GPIO_Pin_1 ((uint16_t)0x0002)
    #define GPIO_Pin_2 ((uint16_t)0x0004)
    #define GPIO_Pin_3 ((uint16_t)0x0008)
    #define GPIO_Pin_11 ((uint16_t)0x0800)
    #define GPIO_Pin_12 ((uint16_t)0x1000)

    #define RCC_APB2Periph_GPIOA ((uint32_t)0x00000004)
    #define RCC_APB2Periph_GPIOB ((uint32_t)0x00000008)
    #define RCC_APB2Periph_GPIOC ((uint32_t)0x00000010)
    #define RCC_AHBPeriph_CRC ((uint32_t)0x00000040)
    #define RCC_APB1Periph_PWR ((uint32_t)0x10000000)
    #define RCC_APB1Periph_BKP ((uint32_t)0x08000000)

    /* Interrupt numbers: opaque here, only passed to NVIC_EnableIRQ(). */
    enum { BB_IRQn = 26, LLE_IRQn = 27 };

    void RCC_APB2PeriphClockCmd(uint32_t periph, FunctionalState enable);
    void RCC_AHBPeriphClockCmd(uint32_t periph, FunctionalState enable);
    void RCC_APB1PeriphClockCmd(uint32_t periph, FunctionalState enable);
    void GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init);
    uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin);
    void NVIC_EnableIRQ(uint8_t irq);
    void NVIC_SystemReset(void);
    #endif
    """
)

# The remaining SDK headers, cut down to the declarations the runtime file
# names. The tested paths never call any of them: they exist so the file
# compiles, which is what lets the harness call ble_state_changed() directly.
# RCC_LSE_TypeDef lives with the RTC declarations because that is the header
# the runtime uses it after; the stub RTC header is self-sufficient like the
# SDK's.
STUB_SDK_EXTRAS = {
    "ch32v20x_flash.h": "void FLASH_GetMACAddress(uint8_t *mac);\n",
    "ch32v20x_gpio.h": "",
    "ch32v20x_pwr.h": "void PWR_BackupAccessCmd(FunctionalState enable);\n",
    "ch32v20x_rcc.h": "void RCC_AHBPeriphClockCmd(uint32_t periph, FunctionalState enable);\n",
    "ch32v20x_rtc.h": (
        "typedef enum { RCC_RTCCLKSource_LSI = 0 } RCC_RTCCLKSource_TypeDef;\n"
        "typedef enum { RCC_LSE_OFF = 0, RCC_LSE_ON } RCC_LSE_TypeDef;\n"
        "void RCC_LSICmd(FunctionalState enable);\n"
        "void RCC_LSEConfig(RCC_LSE_TypeDef state);\n"
        "void RCC_RTCCLKConfig(RCC_RTCCLKSource_TypeDef source);\n"
        "void RCC_RTCCLKCmd(FunctionalState enable);\n"
        "void RTC_WaitForLastTask(void);\n"
        "void RTC_SetPrescaler(uint32_t value);\n"
        "void RTC_SetCounter(uint32_t value);\n"
        "uint32_t RTC_GetCounter(void);\n"
    ),
}

# The WCH BLE library header, cut down to the symbols the tested file names.
# Values that matter to the assertions (SUCCESS, TRUE/FALSE,
# GAPROLE_ADVERT_ENABLED, GAP_LINK_TERMINATED_EVENT) are the SDK's own. The
# three structures the file under test initialises positionally keep the SDK's
# field order.
STUB_WCHBLE = textwrap.dedent(
    """\
    #ifndef STUB_WCHBLE_H
    #define STUB_WCHBLE_H
    #include <stdint.h>

    typedef uint8_t bStatus_t;
    typedef uint8_t BOOL;
    typedef uint8_t tmosTaskID;
    typedef uint16_t tmosEvents;

    #define SUCCESS 0x00
    #define FAILURE 0x01
    #define INVALIDPARAMETER 0x02
    #define TRUE 1
    #define FALSE 0

    #define INVALID_TASK_ID 0xFF
    #define INVALID_CONNHANDLE 0xFFFF
    #define GAP_CONNHANDLE_INIT 0xFFFF

    #define ATT_BT_UUID_SIZE 2
    #define ATT_UUID_SIZE 16
    #define GATT_PROP_WRITE_NO_RSP 0x04
    #define GATT_PROP_WRITE 0x08
    #define GATT_PROP_NOTIFY 0x10
    #define GATT_PERMIT_READ 0x01
    #define GATT_PERMIT_WRITE 0x02
    #define GATT_ALL_SERVICES 0xFF
    #define GATT_MAX_ENCRYPT_KEY_SIZE 16
    #define GATT_CLIENT_CFG_NOTIFY 0x0001
    #define ATT_HANDLE_VALUE_NOTI 0x1B
    #define ATT_MTU_UPDATED_EVENT 0x01

    #define GAPROLE_ADVERT_ENABLED 0x305
    #define GAPROLE_ADVERT_DATA 0x306
    #define GAPROLE_SCAN_RSP_DATA 0x307
    #define GAPROLE_MIN_CONN_INTERVAL 0x308
    #define GAPROLE_MAX_CONN_INTERVAL 0x309

    #define GAPROLE_STATE_ADV_MASK 0x0F
    #define GAPROLE_WAITING 3
    #define GAPROLE_CONNECTED 4
    #define GAPROLE_ADVERTISING 2

    #define GAP_LINK_ESTABLISHED_EVENT 0x01
    #define GAP_LINK_TERMINATED_EVENT 0x02

    #define TGAP_DISC_ADV_INT_MIN 0x01
    #define TGAP_DISC_ADV_INT_MAX 0x02

    #define GGS_DEVICE_NAME_ATT 0x01

    #define ATT_ERR_INVALID_OFFSET 0x01
    #define ATT_ERR_WRITE_NOT_PERMITTED 0x03
    #define ATT_ERR_INVALID_VALUE_SIZE 0x0D

    #define GAP_MSG_EVENT 0x01
    #define GATT_MSG_EVENT 0x02
    #define SYS_EVENT_MSG 0x8000

    #define LL_TX_POWEER_0_DBM 0
    #define CAB_LSIFQ 32000
    #define Level_64 3

    typedef struct { uint8_t event; uint8_t status; } tmos_event_hdr_t;

    /* The SDK's attribute type is { len, const uint8_t *uuid }, and the code
     * under test initialises it from a UUID array -- so a pointer is what the
     * struct holds. The 16-bit well-known constants reuse the same slot with
     * the SDK's 2 in `len`, which is the SDK-signature wart the runtime keeps
     * on purpose; only the length byte is ever compared. */
    typedef struct {
        uint8_t len;
        const uint8_t *uuid;
    } attAttrType_t;

    /* The SDK's name for the 128-bit attribute type, used for the NUS service
     * declaration; same shape as above. */
    typedef attAttrType_t gattAttrType_t;

    /* The SDK's short form. It shares the layout because the file under test
     * passes the same symbolic constants through either name. */
    typedef attAttrType_t attAttrBtType_t;

    typedef struct {
        attAttrBtType_t type;
        uint8_t permissions;
        uint16_t handle;
        uint8_t *pValue;
    } gattAttribute_t;



    typedef struct { uint16_t connHandle; uint8_t value; } gattCharCfg_t;
    typedef struct { uint8_t status; } gattMsg_t;
    typedef struct { uint16_t handle; uint16_t len; uint8_t *pValue; } attHandleValueNoti_t;

    typedef struct gattServiceCBs_t {
        bStatus_t (*pfnReadAttrCB)(uint16_t, gattAttribute_t *, uint8_t *,
                                   uint16_t *, uint16_t, uint16_t, uint8_t);
        bStatus_t (*pfnWriteAttrCB)(uint16_t, gattAttribute_t *, uint8_t *,
                                    uint16_t, uint16_t, uint8_t);
        void *pfnAuthorizeAttrCB;
    } gattServiceCBs_t;

    typedef uint32_t gapRole_States_t;
    typedef struct {
        tmos_event_hdr_t hdr; /* [0] GAP_MSG_EVENT, [1] status */
        uint8_t opcode;
    } gapEventHdr_t;
    typedef struct {
        gapEventHdr_t hdr;
        uint16_t connectionHandle;
    } gapEstLinkReqEvent_t;
    typedef struct {
        gapEventHdr_t hdr;
        uint16_t connectionHandle;
        uint8_t reason;
        uint8_t connRole;
    } gapTerminateLinkEvent_t;
    /* A union in the SDK; a struct here so the harness can fill any member
     * without aliasing another. */
    typedef struct {
        gapEventHdr_t gap;
        gapEstLinkReqEvent_t linkCmpl;
        gapTerminateLinkEvent_t linkTerminate;
    } gapRoleEvent_t;

    typedef void (*gapRolesStateNotify_t)(gapRole_States_t, gapRoleEvent_t *);
    typedef void (*gapRolesRssiRead_t)(uint16_t, int8_t);
    typedef void (*gapRolesParamUpdateCB_t)(uint16_t, uint16_t, uint16_t, uint16_t);
    typedef struct {
        gapRolesStateNotify_t pfnStateChange;
        gapRolesRssiRead_t pfnRssiRead;
        gapRolesParamUpdateCB_t pfnParamUpdate;
    } gapRolesCBs_t;

    typedef void (*gapRolesBroadcasterStateNotify_t)(gapRole_States_t);
    typedef struct {
        gapRolesBroadcasterStateNotify_t pfnStateChange;
        void *pfnRssiRead;
    } gapRolesBroadcasterCBs_t;

    typedef struct { void *pfnPasscode; void *pfnPairState; void *pfnAuthState; } gapBondCBs_t;

    typedef struct {
        uint32_t MEMAddr;
        uint32_t MEMLen;
        uint8_t BufMaxLen;
        uint8_t BufNumber;
        uint8_t TxNumEvent;
        uint8_t TxPower;
        uint32_t ClockFrequency;
        uint16_t ClockAccuracy;
        uint8_t ConnectNumber;
        uint8_t MacAddr[6];
    } bleConfig_t;

    typedef struct {
        uint16_t ClockAccuracy;
        uint32_t ClockFrequency;
        uint32_t ClockMaxCount;
        uint32_t (*getClockValue)(void);
    } bleClockConfig_t;

    typedef struct { void *pfnNotify; } blePaControlConfig_t;

    typedef struct {
        tmos_event_hdr_t hdr;
        uint8_t method;
        union { struct { uint16_t MTU; } mtuEvt; } msg;
    } gattMsgEvent_t;

    bStatus_t BLE_LibInit(bleConfig_t *config);
    void BLE_RegInit(void);
    void BLE_PAControlInit(blePaControlConfig_t *config);
    bStatus_t TMOS_TimerInit(bleClockConfig_t *config);
    tmosTaskID TMOS_ProcessEventRegister(tmosEvents (*fn)(uint8_t, tmosEvents));
    uint8_t *tmos_msg_receive(tmosTaskID task);
    bStatus_t tmos_msg_deallocate(uint8_t *msg);
    bStatus_t tmos_set_event(tmosTaskID task, tmosEvents event);
    void tmos_memset(void *p, int c, uint32_t n);
    void TMOS_SystemProcess(void);
    void Calibration_LSI(uint8_t level);

    bStatus_t GAPRole_PeripheralInit(void);
    bStatus_t GAPRole_CentralInit(void);
    bStatus_t GAPRole_PeripheralStartDevice(tmosTaskID task, gapBondCBs_t *bond,
                                            gapRolesCBs_t *callbacks);
    bStatus_t GAPRole_BroadcasterSetCB(gapRolesBroadcasterCBs_t *callbacks);
    bStatus_t GAPRole_SetParameter(uint16_t param, uint16_t len, void *value);
    bStatus_t GAPRole_TerminateLink(uint16_t connHandle);
    bStatus_t GAP_SetParamValue(uint16_t param, uint16_t value);

    bStatus_t GGS_AddService(uint8_t services);
    bStatus_t GGS_SetParameter(uint16_t param, uint8_t len, void *value);
    bStatus_t GATTServApp_AddService(uint8_t services);
    void GATTServApp_InitCharCfg(uint16_t connHandle, gattCharCfg_t *charCfgTbl);
    uint16_t GATTServApp_ReadCharCfg(uint16_t connHandle, gattCharCfg_t *charCfgTbl);
    bStatus_t GATTServApp_RegisterService(gattAttribute_t *attrs, uint16_t count,
                                          uint8_t maxKeySize, gattServiceCBs_t *cbs);
    bStatus_t GATTServApp_ProcessCCCWriteReq(uint16_t connHandle, gattAttribute_t *attr,
                                             uint8_t *value, uint16_t len,
                                             uint16_t offset, uint16_t validCfg);
    uint8_t *GATT_bm_alloc(uint16_t connHandle, uint8_t opcode, uint16_t len,
                           uint16_t *pSize, uint8_t taskId);
    void GATT_bm_free(gattMsg_t *msg, uint8_t opcode);
    bStatus_t GATT_Notification(uint16_t connHandle, attHandleValueNoti_t *noti,
                                uint8_t authenticated);
    uint16_t ATT_GetMTU(uint16_t connHandle);

    void BB_IRQLibHandler(void);
    void LLE_IRQLibHandler(void);
    extern uint32_t g_LLE_IRQLibHandlerLocation;
    #endif
    """
)

# The adapter headers the runtime file includes are the real ones: unlike the
# SDK they are plain stdint C, so faking them would only risk the stub drifting
# from the signatures the code under test is compiled against.
STUB_HEADERS = {
    "led_animation.h": (
        "#ifndef STUB_LED_ANIMATION_H\n#define STUB_LED_ANIMATION_H\n"
        "#include <stdint.h>\n"
        "uint32_t LED_Animation_Millis(void);\n"
        "void LED_Animation_Acknowledge(void);\n"
        "void LED_Animation_AddBrightness(void);\n"
        "void LED_Animation_SetPattern(uint8_t pattern);\n"
        "void LED_Animation_SetLocked(uint8_t locked);\n"
        "uint8_t LED_Animation_Locked(void);\n"
        "void LED_Animation_SetAngry(uint8_t angry);\n"
        "#endif\n"
    ),
    "touch_input.h": (
        "#ifndef STUB_TOUCH_INPUT_H\n#define STUB_TOUCH_INPUT_H\n"
        "#include <stdint.h>\n"
        "void Touch_Input_ToggleLock(void);\n"
        "uint8_t Touch_Input_Locked(void);\n"
        "void Touch_Input_SetLocked(uint8_t locked);\n"
        "void Touch_Input_Inhibit(uint32_t ms);\n"
        "#endif\n"
    ),
    "key_input.h": (
        "#ifndef STUB_KEY_INPUT_H\n#define STUB_KEY_INPUT_H\n"
        "#include <stdint.h>\n"
        "void Key_Input_Service(void);\n"
        "uint8_t Key_Input_Active(void);\n"
        "uint8_t Key_Input_Pressed(void);\n"
        "uint8_t Key_Input_Released(void);\n"
        "uint32_t Key_Input_HoldMillis(void);\n"
        "#endif\n"
    ),
}

# The UUID structs the stub wchble.h forward-declares. They are kept out of
# STUB_WCHBLE for one reason: the harness has to fill their fields, and those
# field names belong to the SDK, not to this test.
STUB_WELL_KNOWN_UUIDS = textwrap.dedent(
    """\
    #ifndef STUB_WCHBLE_INTERNAL_H
    #define STUB_WCHBLE_INTERNAL_H
    #include "wchble.h"

    /* The SDK's well-known UUID constants. Only their addresses are ever
     * compared by the code under test (GATT_RegisterService compares the
     * service declaration against primary/secondaryServiceUUID), so the
     * contents here are placeholders. */
    /* The SDK declares these are UUID byte arrays; the code under test only
     * ever compares their addresses. */
    extern const uint8_t primaryServiceUUID[ATT_UUID_SIZE];
    extern const uint8_t characterUUID[ATT_UUID_SIZE];
    extern const uint8_t clientCharCfgUUID[ATT_UUID_SIZE];
    extern const uint8_t batteryServiceUUID[ATT_UUID_SIZE];
    #endif
    """
)

HARNESS = textwrap.dedent(
    """\
    #include <stdint.h>
    #include <stdio.h>
    #include <stdlib.h>
    #include <string.h>

    #include "ch32v20x.h"
    #include "ch32v20x_flash.h"
    #include "ch32v20x_gpio.h"
    #include "ch32v20x_pwr.h"
    #include "ch32v20x_rcc.h"
    #include "ch32v20x_rtc.h"
    #include "wchble.h"
    #include "wchble_internal.h"
    #include "led_animation.h"
    #include "touch_input.h"
    #include "key_input.h"
    #include "panel_key.h"
    #include "moepcb_ble_wch.h"
    #include "moepcb_ble_transport.h"

    /* Values the assertions read. */
    GPIO_TypeDef stub_gpioa;
    static OSC_TypeDef g_osc;
    OSC_TypeDef *stub_osc = &g_osc;

    static uint32_t now_ms;
    static int pin_pressed;
    static int ack_count;      /* every LED_Animation_Acknowledge() call        */
    static int ack_at_release; /* the count at the moment the key was released  */
    static int touch_locked;

    /* --- the calls the switch is judged by ------------------------------- */

    /* Every GAPRole_SetParameter() / GAPRole_TerminateLink() call, in order, so
     * "terminate first, then switch off" is observable. */
    static struct { char kind; uint16_t value; } g_log[32];
    static int g_log_len;
    static int g_log_overflow;

    static bStatus_t g_set_parameter_status = SUCCESS;
    static uint16_t g_adv_writes_on;
    static uint16_t g_adv_writes_off;
    static uint16_t g_terminations;

    static void log_call(char kind, uint16_t value)
    {
        if (g_log_len < (int)(sizeof(g_log) / sizeof(g_log[0]))) {
            g_log[g_log_len].kind = kind;
            g_log[g_log_len].value = value;
            g_log_len++;
        } else {
            g_log_overflow = 1;
        }
    }

    bStatus_t GAPRole_SetParameter(uint16_t param, uint16_t len, void *value)
    {
        if (param == GAPROLE_ADVERT_ENABLED && len == sizeof(uint8_t) && value) {
            uint8_t wanted = *(uint8_t *)value;
            log_call(wanted ? 'A' : 'a', (uint16_t)wanted);
            if (g_set_parameter_status != SUCCESS) {
                return g_set_parameter_status;
            }
            if (wanted) {
                g_adv_writes_on++;
            } else {
                g_adv_writes_off++;
            }
        }
        return SUCCESS;
    }

    bStatus_t GAPRole_TerminateLink(uint16_t connHandle)
    {
        log_call('T', connHandle);
        g_terminations++;
        return SUCCESS;
    }

    bStatus_t GAPRole_PeripheralInit(void) { return SUCCESS; }
    bStatus_t GAPRole_CentralInit(void) { return SUCCESS; }
    bStatus_t GAPRole_PeripheralStartDevice(tmosTaskID task, gapBondCBs_t *bond,
                                            gapRolesCBs_t *callbacks)
    {
        (void)task; (void)bond; (void)callbacks;
        return SUCCESS;
    }
    bStatus_t GAPRole_BroadcasterSetCB(gapRolesBroadcasterCBs_t *callbacks)
    {
        (void)callbacks;
        return SUCCESS;
    }
    bStatus_t GAP_SetParamValue(uint16_t param, uint16_t value)
    {
        (void)param; (void)value;
        return SUCCESS;
    }
    bStatus_t GGS_AddService(uint8_t services) { (void)services; return SUCCESS; }
    bStatus_t GGS_SetParameter(uint16_t param, uint8_t len, void *value)
    {
        (void)param; (void)len; (void)value;
        return SUCCESS;
    }
    bStatus_t GATTServApp_AddService(uint8_t services) { (void)services; return SUCCESS; }
    void GATTServApp_InitCharCfg(uint16_t connHandle, gattCharCfg_t *charCfgTbl)
    {
        (void)connHandle; (void)charCfgTbl;
    }
    uint16_t GATTServApp_ReadCharCfg(uint16_t connHandle, gattCharCfg_t *charCfgTbl)
    {
        (void)connHandle; (void)charCfgTbl;
        return GATT_CLIENT_CFG_NOTIFY;
    }
    bStatus_t GATTServApp_RegisterService(gattAttribute_t *attrs, uint16_t count,
                                          uint8_t maxKeySize, gattServiceCBs_t *cbs)
    {
        (void)attrs; (void)count; (void)maxKeySize; (void)cbs;
        return SUCCESS;
    }
    bStatus_t GATTServApp_ProcessCCCWriteReq(uint16_t connHandle, gattAttribute_t *attr,
                                             uint8_t *value, uint16_t len,
                                             uint16_t offset, uint16_t validCfg)
    {
        (void)connHandle; (void)attr; (void)value; (void)len; (void)offset;
        (void)validCfg;
        return SUCCESS;
    }
    uint8_t *GATT_bm_alloc(uint16_t connHandle, uint8_t opcode, uint16_t len,
                           uint16_t *pSize, uint8_t taskId)
    {
        (void)connHandle; (void)opcode; (void)len; (void)pSize; (void)taskId;
        return NULL;
    }
    void GATT_bm_free(gattMsg_t *msg, uint8_t opcode) { (void)msg; (void)opcode; }
    bStatus_t GATT_Notification(uint16_t connHandle, attHandleValueNoti_t *noti,
                                uint8_t authenticated)
    {
        (void)connHandle; (void)noti; (void)authenticated;
        return SUCCESS;
    }
    uint16_t ATT_GetMTU(uint16_t connHandle) { (void)connHandle; return 23; }

    bStatus_t BLE_LibInit(bleConfig_t *config) { (void)config; return SUCCESS; }
    void BLE_RegInit(void) {}
    void BLE_PAControlInit(blePaControlConfig_t *config) { (void)config; }
    bStatus_t TMOS_TimerInit(bleClockConfig_t *config) { (void)config; return SUCCESS; }
    tmosTaskID TMOS_ProcessEventRegister(tmosEvents (*fn)(uint8_t, tmosEvents))
    {
        (void)fn;
        return 1;
    }
    uint8_t *tmos_msg_receive(tmosTaskID task) { (void)task; return NULL; }
    bStatus_t tmos_msg_deallocate(uint8_t *msg) { (void)msg; return SUCCESS; }
    bStatus_t tmos_set_event(tmosTaskID task, tmosEvents event)
    {
        (void)task; (void)event;
        return SUCCESS;
    }
    void tmos_memset(void *p, int c, uint32_t n) { memset(p, c, n); }
    void TMOS_SystemProcess(void) {}
    void Calibration_LSI(uint8_t level) { (void)level; }
    void BB_IRQLibHandler(void) {}
    void LLE_IRQLibHandler(void) {}

    /* The well-known UUIDs. Only `len` and the symbol are looked at by the
     * code under test (ATT_CompareUUID compares lengths), so the bytes are one
     * shared placeholder and `len` is the SDK's 2. */
    static const uint8_t stub_uuid_bytes[2] = {0};
    const uint8_t primaryServiceUUID[ATT_UUID_SIZE] = {0};
    const uint8_t characterUUID[ATT_UUID_SIZE] = {0};
    const uint8_t clientCharCfgUUID[ATT_UUID_SIZE] = {0};
    const uint8_t batteryServiceUUID[ATT_UUID_SIZE] = {0};

    /* Adapter modules the runtime calls and this test does not exercise. */
    void MoEPCB_BleProfileOnDisconnect(void) {}
    int MoEPCB_BleProfileDeviceName(const uint8_t *uid, uint8_t uid_len,
                                    char *out, uint8_t out_size)
    {
        (void)uid; (void)uid_len; (void)out; (void)out_size;
        return -1;
    }
    int MoEPCB_BleProfileBuildAdvData(uint8_t *out, uint8_t out_size, uint8_t *written)
    {
        (void)out; (void)out_size; (void)written;
        return -1;
    }
    int MoEPCB_BleProfileBuildScanRespData(const char *device_name, uint8_t *out,
                                           uint8_t out_size, uint8_t *written)
    {
        (void)device_name; (void)out; (void)out_size; (void)written;
        return -1;
    }
    void MoEPCB_BleTransportOnConnect(uint16_t conn_handle) { (void)conn_handle; }
    void MoEPCB_BleTransportOnDisconnect(uint16_t conn_handle) { (void)conn_handle; }
    void MoEPCB_BleTransportOnNotifyComplete(uint16_t conn_handle, uint8_t status)
    {
        (void)conn_handle; (void)status;
    }
    int MoEPCB_BleTransportOnRxWrite(uint16_t conn_handle, const uint8_t *data,
                                     uint16_t len)
    {
        (void)conn_handle; (void)data; (void)len;
        return 0;
    }
    void MoEPCB_BleTransportSetPayloadLimit(uint16_t limit) { (void)limit; }
    void MoEPCB_BleTransportSetNotifyBackend(moepcb_ble_notify_backend_t backend)
    {
        (void)backend;
    }
    void MoEPCB_BleTransportService(void) {}

    /* The project-owned event queue lives in moepcb_ble_wch.c, which this test
     * does not compile: the runtime's callbacks only push into it, and nothing
     * here reads the queue. */
    int MoEPCB_BleWchQueueEventFromIsr(const moepcb_ble_wch_event_t *event)
    {
        (void)event;
        return 0;
    }

    /* Remaining SDK surface. */
    void RCC_APB2PeriphClockCmd(uint32_t periph, FunctionalState enable)
    {
        (void)periph; (void)enable;
    }
    void RCC_AHBPeriphClockCmd(uint32_t periph, FunctionalState enable)
    {
        (void)periph; (void)enable;
    }
    void RCC_APB1PeriphClockCmd(uint32_t periph, FunctionalState enable)
    {
        (void)periph; (void)enable;
    }
    void GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init) { (void)port; (void)init; }
    uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin)
    {
        (void)port; (void)pin;
        return pin_pressed ? Bit_RESET : Bit_SET;
    }
    void NVIC_EnableIRQ(uint8_t irq) { (void)irq; }
    void NVIC_SystemReset(void) {}
    void FLASH_GetMACAddress(uint8_t *mac)
    {
        int i;
        for (i = 0; i < 6; ++i) {
            mac[i] = (uint8_t)(0xA0 + i);
        }
    }
    void PWR_BackupAccessCmd(FunctionalState enable) { (void)enable; }
    void RCC_LSICmd(FunctionalState enable) { (void)enable; }
    void RCC_LSEConfig(RCC_LSE_TypeDef state) { (void)state; }
    void RCC_RTCCLKConfig(RCC_RTCCLKSource_TypeDef source) { (void)source; }
    void RCC_RTCCLKCmd(FunctionalState enable) { (void)enable; }
    void RTC_WaitForLastTask(void) {}
    void RTC_SetPrescaler(uint32_t value) { (void)value; }
    void RTC_SetCounter(uint32_t value) { (void)value; }
    uint32_t RTC_GetCounter(void) { return now_ms; }

    /* Application-layer stubs. */
    uint32_t LED_Animation_Millis(void) { return now_ms; }
    /* Tier crossings re-arm the acknowledge directly; the action feedback goes
     * through Panel_Key_AnnounceBlink() -> the train in panel_key.c. Counting
     * them apart is what lets a test say "the action asked for N blinks" while
     * the hold's crossings are someone else's signal (test_panel_key.py). */
    static int blink_notes_armed; /* acknowledges caused by the last action    */
    void LED_Animation_Acknowledge(void) { ++ack_count; }
    void LED_Animation_AddBrightness(void) {}
    void LED_Animation_SetPattern(uint8_t pattern) { (void)pattern; }
    void LED_Animation_SetLocked(uint8_t locked) { touch_locked = locked ? 1 : 0; }
    uint8_t LED_Animation_Locked(void) { return (uint8_t)touch_locked; }
    void LED_Animation_SetAngry(uint8_t angry) { (void)angry; }
    void Touch_Input_SetLocked(uint8_t locked) { (void)locked; }
    uint8_t Touch_Input_Locked(void) { return 0U; }
    void Touch_Input_ToggleLock(void) { touch_locked = touch_locked ? 0 : 1; }
    void Touch_Input_Inhibit(uint32_t ms) { (void)ms; }

    /* The runtime file, included so ble_state_changed() is reachable. */
    #include "moepcb_ble_wch_runtime.c"

    /* Everything above this point is internal to the file just included. Any
     * function defined after it -- the key driver model, the press helper, the
     * scenario code -- needs a prototype here, or C99 implicit-declaration
     * rules silently treat `static` definitions below as *external* ones and
     * an external call to Panel_Key_Service() would be handed to the linker,
     * which prefers the weak definition in panel_key.c. */
    static void loop_pass(void);
    static void press(uint32_t hold_ms);
    static void set_hold_ms(uint32_t hold_ms);
    static void feed_disconnect(uint16_t handle);
    static void feed_connect(uint16_t handle);
    static void print_log(void);
    static void reset_log(void);

    /* ---- key driver, modelled on key_input.c's contract ------------------ */

    static uint16_t key_service_pressed;
    static uint16_t key_service_released;
    static uint32_t key_hold_ms;

    /* Models key_input.c's 20 ms poll: one make edge per press, one break edge
     * per release, and no release for the initial "still released" state. */
    static int key_last_level = -1;

    void Key_Input_Service(void)
    {
        static uint32_t next_poll_ms;
        int now = pin_pressed;

        if ((int32_t)(now_ms - next_poll_ms) < 0) {
            return;
        }
        next_poll_ms = now_ms + 20u;
        if (key_last_level < 0) {
            key_last_level = now;
            return;
        }
        if (now == key_last_level) {
            return;
        }
        key_last_level = now;
        if (now) {
            key_service_pressed = 1;
            key_service_released = 0;
        } else {
            key_service_released = 1;
            key_service_pressed = 0;
        }
    }
    uint8_t Key_Input_Active(void) { return pin_pressed ? 1U : 0U; }
    /* Read-and-clear, 0 when nothing is latched -- key_input.c's contract. */
    uint8_t Key_Input_Pressed(void)
    {
        uint8_t value = (uint8_t)(key_service_pressed != 0);
        key_service_pressed = 0;
        return value;
    }
    uint8_t Key_Input_Released(void)
    {
        uint8_t value = (uint8_t)(key_service_released != 0);
        key_service_released = 0;
        return value;
    }
    uint32_t Key_Input_HoldMillis(void) { return key_hold_ms; }

    static void loop_pass(void)
    {
        Key_Input_Service();
        Panel_Key_Service();
    }

    /* Feed one real GAP event through the role callback the stack would call. */
    static void feed_disconnect(uint16_t handle)
    {
        gapRoleEvent_t event;

        memset(&event, 0, sizeof(event));
        event.gap.hdr.event = GAP_MSG_EVENT;
        event.gap.hdr.status = 0x08;
        event.gap.opcode = GAP_LINK_TERMINATED_EVENT;
        event.linkTerminate.connectionHandle = handle;
        event.linkTerminate.reason = 0x13; /* remote user terminated */
        ble_state_changed((gapRole_States_t)GAPROLE_WAITING, &event);
    }

    static void feed_connect(uint16_t handle)
    {
        gapRoleEvent_t event;

        memset(&event, 0, sizeof(event));
        event.gap.hdr.event = GAP_MSG_EVENT;
        event.gap.hdr.status = SUCCESS;
        event.gap.opcode = GAP_LINK_ESTABLISHED_EVENT;
        event.linkCmpl.connectionHandle = handle;
        ble_state_changed((gapRole_States_t)GAPROLE_CONNECTED, &event);
    }

    /* The key driver reports a duration on the release edge; this is what
     * Key_Input_HoldMillis() returns for the press being released. */
    static void set_hold_ms(uint32_t hold_ms)
    {
        key_hold_ms = hold_ms;
    }

    /* Press for hold_ms, release, then run long enough for a queued blink train
     * to drain. 200 loop passes per millisecond models a fast cooperative
     * loop. */
    static void press(uint32_t hold_ms)
    {
        int i;
        uint32_t t;

        /* Idle first: the debounce has to settle on "not pressed". */
        for (t = 0; t < 200u; ++t) {
            for (i = 0; i < 200; ++i) {
                loop_pass();
            }
            ++now_ms;
        }

        set_hold_ms(hold_ms);
        pin_pressed = 1;
        for (t = 0; t < hold_ms; ++t) {
            for (i = 0; i < 200; ++i) {
                loop_pass();
            }
            ++now_ms;
        }
        pin_pressed = 0;
        /* Freeze the count before the release can happen: everything from here
         * on that acknowledges belongs to the action's own announcement, at
         * most one blink per PANEL_KEY_BLINK_MS. */
        ack_at_release = ack_count;
        for (t = 0; t < 400u; ++t) {
            for (i = 0; i < 200; ++i) {
                loop_pass();
            }
            ++now_ms;
        }
        blink_notes_armed = ack_count - ack_at_release;
    }

    static void print_log(void)
    {
        int i;

        printf("log_len %d\\n", g_log_len);
        printf("log_overflow %d\\n", g_log_overflow);
        for (i = 0; i < g_log_len; ++i) {
            printf("log %c %u\\n", g_log[i].kind, (unsigned)g_log[i].value);
        }
    }

    static void reset_log(void)
    {
        g_log_len = 0;
        g_log_overflow = 0;
        ack_count = 0;
        ack_at_release = 0;
        blink_notes_armed = 0;
        g_adv_writes_on = 0;
        g_adv_writes_off = 0;
        g_terminations = 0;
    }

    int main(int argc, char **argv)
    {
        const char *script;

        if (argc < 2) {
            return 2;
        }
        script = argv[1];

        /* Bring the runtime up far enough that the advertiser and the role
         * callbacks exist; the bring-up also sets the power-up intent. This is
         * the call the image reaches through MoEPCB_BleWchInit(); the state
         * layer above it (moepcb_ble_wch.c) is not under test here. */
        g_adv_user_enabled = 1U;
        if (MoEPCB_BleWchRuntimeInit() != 0) {
            printf("init_failed 1\\n");
            return 3;
        }
        Panel_Key_Init();

        if (strcmp(script, "toggle_twice") == 0) {
            uint8_t initial = MoEPCB_BleWchAdvertisingEnabled();

            reset_log();
            press(1600);
            printf("after_first %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();

            reset_log();
            press(1600);
            printf("after_second %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();

            printf("initial %u\\n", (unsigned)initial);
        } else if (strcmp(script, "disconnect_after_off") == 0) {
            /* The regression test: user switches off, then the link goes away
             * (which is exactly what a switch-off during a connection causes). */
            reset_log();
            press(1600);
            printf("after_off %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());

            reset_log();
            feed_disconnect(0x0040);
            printf("after_disconnect %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();
        } else if (strcmp(script, "disconnect_when_on") == 0) {
            /* The other half of the gate: with no user "off" the restart must
             * still happen, or the board goes silent after its first
             * disconnect. */
            reset_log();
            feed_disconnect(0x0040);
            printf("after_disconnect %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();
        } else if (strcmp(script, "off_while_connected") == 0) {
            feed_connect(0x0040);
            reset_log();
            press(1600);
            printf("after_off %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();
        } else if (strcmp(script, "refused") == 0) {
            int rc;

            reset_log();
            g_set_parameter_status = INVALIDPARAMETER;
            rc = MoEPCB_BleWchSetAdvertising(0);
            printf("rc %d\\n", rc);
            printf("after %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            printf("stage 0x%02X\\n", (unsigned)MoEPCB_BleWchDiagStage());
            printf("detail %d\\n", (int)MoEPCB_BleWchDiagDetail());
            print_log();

            /* The key path reports a refusal with its own count, not the
             * success count. */
            reset_log();
            g_set_parameter_status = FAILURE;
            press(1600);
            printf("key_after %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            printf("key_acks %d\\n", blink_notes_armed);
            g_set_parameter_status = SUCCESS;
        } else if (strcmp(script, "feedback") == 0) {
            reset_log();
            press(1600); /* on -> off: 2 blinks */
            printf("off_acks %d\\n", blink_notes_armed);

            reset_log();
            press(1600); /* off -> on: 1 blink */
            printf("on_acks %d\\n", blink_notes_armed);
        } else if (strcmp(script, "short_press") == 0) {
            int i;
            uint32_t t;

            reset_log();
            set_hold_ms(100u);
            pin_pressed = 1;
            for (t = 0; t < 100u; ++t) {
                for (i = 0; i < 200; ++i) {
                    loop_pass();
                }
                ++now_ms;
            }
            pin_pressed = 0;
            for (t = 0; t < 400u; ++t) {
                for (i = 0; i < 200; ++i) {
                    loop_pass();
                }
                ++now_ms;
            }
            printf("after %u\\n", (unsigned)MoEPCB_BleWchAdvertisingEnabled());
            print_log();
        } else {
            printf("unknown script\\n");
            return 4;
        }

        return 0;
    }
    """
)


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        path = shutil.which(candidate)
        if path:
            return path
    return None


class _Base(unittest.TestCase):
    def setUp(self):
        self.cc = _cc()
        if self.cc is None:
            raise unittest.SkipTest("no host C compiler (cc/gcc/clang) on PATH")

        self.tmp = tempfile.mkdtemp(prefix="panel_key_ble_test_")
        stub_dir = os.path.join(self.tmp, "stub")
        os.makedirs(stub_dir)

        headers = {"ch32v20x.h": STUB_CH32V20X,
                   "wchble.h": STUB_WCHBLE,
                   "wchble_internal.h": STUB_WELL_KNOWN_UUIDS}
        headers.update(STUB_HEADERS)
        for name, body in STUB_SDK_EXTRAS.items():
            guard = "STUB_%s" % name.upper().replace(".", "_")
            headers[name] = ('#ifndef %s\n#define %s\n#include "ch32v20x.h"\n%s#endif\n'
                             % (guard, guard, body))
        for name, body in headers.items():
            with open(os.path.join(stub_dir, name), "w") as fh:
                fh.write(body)

        harness_c = os.path.join(self.tmp, "harness.c")
        with open(harness_c, "w") as fh:
            fh.write(HARNESS)

        self.binary = os.path.join(self.tmp, "panel_key_ble_test")
        cmd = [self.cc, "-std=gnu99", "-O0", "-Wall", "-Wextra", "-Werror",
               "-Wno-unused-function", "-Wno-unused-variable",
               # Host build: addresses are 64-bit and the runtime's bring-up
               # casts pointers to uint32_t for the SDK config, which only
               # exists because the target is rv32.
               "-Wno-pointer-to-int-cast",
               "-I", stub_dir, "-I", DAP,
               "-DMOEPCB_BLE_RUNTIME", "-DMOEPCB_BLE_ROLE=MOEPCB_BLE_ROLE_PERIPHERAL",
               # -fno-common stays on: the harness defines the SDK's globals and
               # the runtime file expects to reference them.
               harness_c, PANEL_KEY_BLE_C, PANEL_KEY_C, "-o", self.binary]

        build = subprocess.run(cmd, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(
                "the runtime + panel key sources do not build against the stub:\n%s"
                % build.stderr)

    def tearDown(self):
        if getattr(self, "tmp", None):
            shutil.rmtree(self.tmp, ignore_errors=True)

    def _run(self, script):
        out = subprocess.run([self.binary, script], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        fields = {}
        log = []
        for line in out.stdout.splitlines():
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "log" and len(parts) == 3:
                log.append((parts[1], int(parts[2])))
            elif len(parts) == 2:
                fields[parts[0]] = int(parts[1], 0)
        fields["log"] = log
        return fields


class AdvertisingToggleTest(_Base):
    """The switch inverts, and a short press leaves the radio alone."""

    def test_toggle_twice(self):
        r = self._run("toggle_twice")
        self.assertEqual(r["initial"], 1, "advertising must be on at power-up: %r" % (r,))
        self.assertEqual(r["after_first"], 0,
                         "the first long press must switch advertising off: %r" % (r,))
        self.assertEqual(r["after_second"], 1,
                         "the second long press must switch it back on: %r" % (r,))

    def test_short_press_does_not_move_the_radio(self):
        r = self._run("short_press")
        self.assertEqual(r["after"], 1, r)
        self.assertEqual(r["log"], [],
                         "a short press wrote the advertiser: %r" % (r["log"],))


class DisconnectGateTest(_Base):
    """The link-terminated restart is gated on the user's intent."""

    def test_adv_stays_off_after_disconnect(self):
        """THE regression test for "switch off, lose a connection, radio back".

        Remove the `if (g_adv_user_enabled != 0U)` gate around the restart in
        ble_state_changed() and the log shows an ("A", 1) write after the
        disconnect, failing this test.
        """
        r = self._run("disconnect_after_off")
        self.assertEqual(r["after_off"], 0, r)
        self.assertEqual(r["after_disconnect"], 0,
                         "a disconnect switched the radio back on: %r" % (r,))
        self.assertEqual(r["log"], [],
                         "the link-terminated handler wrote the advertiser "
                         "despite a user 'off': %r" % (r["log"],))

    def test_disconnect_still_restarts_when_never_switched_off(self):
        """The other direction: without a user "off" the restart must happen.

        Deleting the whole link-terminated block (instead of gating it) passes
        the test above and fails this one -- the board would go silent after
        its first disconnect.
        """
        r = self._run("disconnect_when_on")
        self.assertEqual(r["after_disconnect"], 1, r)
        self.assertEqual(r["log"], [("A", 1)],
                         "the restart after a disconnect is missing: %r" % (r["log"],))


class ConnectedSwitchOffTest(_Base):
    """Switching off while connected drops the link first."""

    def test_terminate_before_advertiser_write(self):
        r = self._run("off_while_connected")
        self.assertEqual(r["after_off"], 0, r)
        self.assertEqual(r["log"], [("T", 0x0040), ("a", 0)],
                         "expected TerminateLink(0x40) then ADVERT_ENABLED=0, "
                         "got %r" % (r["log"],))


class RefusedWriteTest(_Base):
    """A refused write changes nothing and is reported as a failure."""

    def test_refused_write_keeps_state_and_reports(self):
        r = self._run("refused")
        self.assertEqual(r["rc"], -1, "a refused write must return -1: %r" % (r,))
        self.assertEqual(r["after"], 1,
                         "a refused write must not flip the intent: %r" % (r,))
        self.assertEqual(r["stage"], 0x16, r)
        self.assertEqual(r["detail"], 0x02,
                         "detail must carry the raw bStatus_t: %r" % (r,))

    def test_key_reports_refusal_with_its_own_blink_count(self):
        r = self._run("refused")
        self.assertEqual(r["key_after"], 1,
                         "the key path flipped on a refusal: %r" % (r,))
        self.assertEqual(r["key_acks"], 4,
                         "refusal must be announced with 4 blinks: %r" % (r,))


class FeedbackTest(_Base):
    """1 blink = on, 2 blinks = off."""

    def test_blink_counts(self):
        r = self._run("feedback")
        self.assertEqual(r["off_acks"], 2,
                         "switching off must be 2 blinks: %r" % (r,))
        self.assertEqual(r["on_acks"], 1,
                         "switching on must be 1 blink: %r" % (r,))


if __name__ == "__main__":
    unittest.main()
