#include "ch32v20x.h"
#include "ch32v20x_flash.h"
#include "ch32v20x_gpio.h"
#include "ch32v20x_pwr.h"
#include "ch32v20x_rtc.h"
#include "ch32v20x_rcc.h"
#include "wchble.h"

#include "moepcb_ble_central.h"
#include "moepcb_ble_central_runtime.h"
#include "moepcb_ble_profile.h"
#include "moepcb_partner.h"
#ifdef MOEPCB_FIXED_PEER
static uint8_t partner_connected;
uint8_t MoEPCB_PartnerConnected(void) { return partner_connected; }
#endif
#include "moepcb_ble_transport.h"
#include "moepcb_ble_wch.h"
#ifdef MOEPCB_NEARBY
#include "moepcb_nearby.h"
#include "led_animation.h"
static uint8_t adv_busy, beacon[31];
static uint32_t beacon_due;
static uint8_t nearby_rsp_base_len;
#endif
#ifdef MOEPCB_BLE_PEERSCAN
#include "moepcb_ble_peerscan.h"
#endif

/* Crash-record hook (firmware/dap/moepcb_fault_report.h). Declared weak on
 * purpose: the USB-free diagnostic images compile this file without the
 * record module and must keep linking. */
extern void MoEPCB_FaultReportNoteStage(uint8_t stage) __attribute__((weak));

/* WCH V1.4 runtime binding. This file is compiled only by BLE runtime
 * targets; host tests and ordinary/VCP images never include the SDK header. */

#define BLE_MEMHEAP_SIZE (1024U * 10U)
#define BLE_BUFF_MAX_LEN 251U
#define BLE_BUFF_NUM 8U
#define BLE_TX_NUM_EVENT 4U
#define BLE_TX_POWER LL_TX_POWEER_0_DBM
#define BLE_PERIPHERAL_MAX_CONNECTION 1U
#define BLE_CENTRAL_MAX_CONNECTION 1U
#define BLE_CLOCK_FREQUENCY (CAB_LSIFQ / 2U)
#define BLE_CLOCK_ACCURACY 1000U
#define BLE_START_DEVICE_EVENT 0x0001U
#define BLE_ADV_INTERVAL 160U

static uint32_t g_ble_mem_buf[BLE_MEMHEAP_SIZE / 4U]
    __attribute__((aligned(4)));
uint32_t g_LLE_IRQLibHandlerLocation;
static tmosTaskID g_ble_task_id = INVALID_TASK_ID;
static uint16_t g_peripheral_conn_handle;

/*
 * The user's advertising intent: 1 = advertising should be on (the power-up
 * default), 0 = the user switched it off with the panel key.
 *
 * Two things hang on this word and nothing else can stand in for it:
 *
 *  - The link-terminated handler below used to restart advertising
 *    unconditionally, because the WCH V1.4 Peripheral example does
 *    (Peripheral_LinkTerminated) and the stack does not resume advertising on
 *    its own. Unconditional means "switch the radio off, lose one connection,
 *    and the radio is back" -- the switch would be useless. The restart is
 *    now gated on this word.
 *  - The intent must not be inferred from the stack: GAPROLE_ADVERT_ENABLED
 *    is not something this module reads back (the stack rejects a write it
 *    cannot honour, and we record the refusal), so the intent is kept here
 *    where a failed write cannot fake it.
 *
 * Initialised to 1 to match the power-up state MoEPCB_BleWchRuntimeInit()
 * asks for; MoEPCB_BleWchSetAdvertising() is the only writer.
 */
static volatile uint8_t g_adv_user_enabled = 1U;

static uint8_t g_adv_data[MOEPCB_BLE_ADV_MAX_BYTES];
static uint8_t g_scan_rsp_data[MOEPCB_BLE_ADV_MAX_BYTES];
static uint8_t g_adv_data_len;
static uint8_t g_scan_rsp_data_len;
static char g_device_name[MOEPCB_BLE_DEVICE_NAME_LEN];
static uint8_t g_att_rx_value[MOEPCB_BLE_ATT_MAX_PAYLOAD];
static uint8_t g_att_tx_value[MOEPCB_BLE_ATT_MAX_PAYLOAD];
static gattCharCfg_t g_att_tx_cccd[1];

/*
 * BLE bring-up telemetry.
 *
 * Every step of MoEPCB_BleWchRuntimeInit() records where it stopped, so the
 * failure point is read back over USB (CMSIS-DAP vendor command 0x80/0x12,
 * decoded by firmware/tools/ble_diag_read.py) rather than guessed from a
 * scope trace on a spare pin.  Two values are kept:
 *
 *   stage  - the named step that was last entered (MOEPCB_BLE_STAGE_*)
 *   detail - the raw code that step rejected (0 when the step succeeded)
 *
 * The USB-free bring-up image (MOEPCB_BLE_DIAG_GPIO) additionally mirrors the
 * low four bits of `stage` on PC0..PC3 so the same codes can be eyeballed on a
 * logic analyser when there is no USB to read them over.
 *
 * Stage codes are also mirrored in firmware/tools/BLE_DIAG.md.
 */
#define MOEPCB_BLE_STAGE_IDLE            0x00U /* nothing ran yet           */
#define MOEPCB_BLE_STAGE_ENTER           0x01U /* entry reached             */
#define MOEPCB_BLE_STAGE_LIB_FAIL        0x02U /* BLE_LibInit failed        */
#define MOEPCB_BLE_STAGE_LIB_OK          0x03U /* BLE_LibInit ok            */
#define MOEPCB_BLE_STAGE_TASK_FAIL       0x04U /* TMOS task register failed */
#define MOEPCB_BLE_STAGE_TIME_FAIL       0x05U /* TMOS timer/RTC failed     */
#define MOEPCB_BLE_STAGE_ROLE_FAIL       0x06U /* GAPRole_PeripheralInit failed */
#define MOEPCB_BLE_STAGE_ADV_ENABLE_FAIL 0x07U /* GAPROLE_ADVERT_ENABLED failed */
#define MOEPCB_BLE_STAGE_ADV_DATA_FAIL   0x08U /* GAPROLE_ADVERT_DATA failed    */
#define MOEPCB_BLE_STAGE_SCAN_RSP_FAIL   0x09U /* GAPROLE_SCAN_RSP_DATA failed  */
#define MOEPCB_BLE_STAGE_MIN_INT_FAIL    0x0AU /* GAPROLE_MIN_CONN_INTERVAL failed */
#define MOEPCB_BLE_STAGE_MAX_INT_FAIL    0x0BU /* GAPROLE_MAX_CONN_INTERVAL failed */
#define MOEPCB_BLE_STAGE_GAPPARAM_FAIL   0x0CU /* GAP_SetParamValue failed  */
#define MOEPCB_BLE_STAGE_NUS_GGS_FAIL    0x0DU /* GGS_AddService failed     */
#define MOEPCB_BLE_STAGE_NUS_GATTS_FAIL  0x0EU /* GATTServApp_AddService failed */
#define MOEPCB_BLE_STAGE_NUS_SVC_FAIL    0x0FU /* GATTServApp_RegisterService failed */
#define MOEPCB_BLE_STAGE_GGS_FAIL        0x10U /* GGS device name failed    */
#define MOEPCB_BLE_STAGE_EVENT_FAIL      0x11U /* tmos_set_event failed     */
#define MOEPCB_BLE_STAGE_QUEUED          0x12U /* start event queued        */
#define MOEPCB_BLE_STAGE_START_FAIL      0x13U /* GAPRole_PeripheralStartDevice failed */
#define MOEPCB_BLE_STAGE_STARTED         0x14U /* advertising start accepted */
/* The only two codes that are not bring-up steps. Everything 0x00..0x14 is a
 * fact about MoEPCB_BleWchRuntimeInit(); these describe what happened to the
 * radio afterwards, from the panel key.
 *
 * They get their own codes instead of reusing ADV_ENABLE_FAIL (0x07) for two
 * reasons: a deliberate "off" must never read as a broken bring-up in the
 * readout a person reaches for when the board stops advertising, and a refused
 * runtime toggle must be tellable apart from both. Switching advertising back
 * on returns the stage to STARTED, i.e. the state the bring-up leaves behind. */
#define MOEPCB_BLE_STAGE_ADV_USER_OFF    0x15U /* user switched advertising off   */
#define MOEPCB_BLE_STAGE_ADV_TOGGLE_FAIL 0x16U /* runtime advert toggle rejected  */

static volatile uint8_t g_ble_diag_stage = MOEPCB_BLE_STAGE_IDLE;
static volatile int32_t g_ble_diag_detail;
static volatile uint32_t g_ble_diag_updates;

uint8_t MoEPCB_BleWchDiagStage(void)
{
    return g_ble_diag_stage;
}

int32_t MoEPCB_BleWchDiagDetail(void)
{
    return g_ble_diag_detail;
}

static void ble_diag_mark(uint8_t stage, int32_t detail)
{
    g_ble_diag_stage = stage;
    g_ble_diag_detail = detail;
    g_ble_diag_updates++;

    /* Mirror the stage into the reset-surviving crash record
     * (firmware/dap/moepcb_fault_report.c) so a crash *or* a hang can be
     * reported with the stage this boot reached: BSS is zeroed on every boot,
     * the record deliberately is not. Weak so the USB-free images that carry
     * this file without the record module (ble-peripheral-pa-test) still
     * link - they read the stage from PC0..PC3 instead. */
    if (MoEPCB_FaultReportNoteStage != 0)
    {
        MoEPCB_FaultReportNoteStage(stage);
    }

#ifdef MOEPCB_BLE_DIAG_GPIO
    {
        GPIO_InitTypeDef gpio = {0};

        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
        gpio.GPIO_Pin = GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2 | GPIO_Pin_3;
        gpio.GPIO_Speed = GPIO_Speed_50MHz;
        gpio.GPIO_Mode = GPIO_Mode_Out_PP;
        GPIO_Init(GPIOC, &gpio);
        GPIOC->BCR = GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2 | GPIO_Pin_3;
        GPIOC->BSHR = ((stage & 0x01U) != 0U ? GPIO_Pin_0 : 0U) |
                      ((stage & 0x02U) != 0U ? GPIO_Pin_1 : 0U) |
                      ((stage & 0x04U) != 0U ? GPIO_Pin_2 : 0U) |
                      ((stage & 0x08U) != 0U ? GPIO_Pin_3 : 0U);
    }
#endif
}

/* Reaching a step that carried no status code. */
static void ble_diag_stage(uint8_t stage)
{
    ble_diag_mark(stage, 0);
}

/* A step rejected `status`; `status` is the reason, kept for the USB readout. */
static void ble_diag_fail(uint8_t stage, int32_t status)
{
    ble_diag_mark(stage, status);
}

uint32_t MoEPCB_BleWchDiagUpdates(void)
{
    return g_ble_diag_updates;
}

static const uint8_t g_nus_service_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
};
static const uint8_t g_nus_rx_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x02U, 0x00U, 0x40U, 0x6EU,
};
static const uint8_t g_nus_tx_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x03U, 0x00U, 0x40U, 0x6EU,
};

static const gattAttrType_t g_nus_service = {ATT_UUID_SIZE, g_nus_service_uuid};
static uint8_t g_nus_rx_props = GATT_PROP_WRITE_NO_RSP | GATT_PROP_WRITE;
static uint8_t g_nus_tx_props = GATT_PROP_NOTIFY;

static gapBondCBs_t g_bond_callbacks = {NULL, NULL, NULL};
static gapRolesCBs_t g_peripheral_callbacks;
static void ble_broadcaster_state_changed(gapRole_States_t state);
static gapRolesBroadcasterCBs_t g_broadcaster_callbacks = {
    ble_broadcaster_state_changed,
    NULL,
};

#ifdef MOEPCB_BLE_EXTERNAL_PA
static blePaControlConfig_t g_pa_lna_control;
#endif

enum {
    NUS_SERVICE_IDX,
    NUS_RX_DECL_IDX,
    NUS_RX_VALUE_IDX,
    NUS_TX_DECL_IDX,
    NUS_TX_VALUE_IDX,
    NUS_TX_CCCD_IDX,
    NUS_ATTR_COUNT,
};

static bStatus_t nus_read_attr(uint16_t conn_handle, gattAttribute_t *attr,
                               uint8_t *value, uint16_t *len, uint16_t offset,
                               uint16_t max_len, uint8_t method);
static bStatus_t nus_write_attr(uint16_t conn_handle, gattAttribute_t *attr,
                                uint8_t *value, uint16_t len, uint16_t offset,
                                uint8_t method);

static gattServiceCBs_t g_nus_callbacks = {
    nus_read_attr,
    nus_write_attr,
    NULL,
};

static gattAttribute_t g_nus_attrs[NUS_ATTR_COUNT] = {
    /* The service declaration's type length must match primaryServiceUUID's
     * own length (2): GATT_RegisterService compares the declaration against
     * primaryServiceUUID/secondaryServiceUUID with ATT_CompareUUID(), which
     * returns FALSE when the two lengths differ, and then rejects the whole
     * service with INVALIDPARAMETER. Passing ATT_UUID_SIZE here is what made
     * GATTServApp_RegisterService() fail and the role never advertise. */
    {{ATT_BT_UUID_SIZE, primaryServiceUUID}, GATT_PERMIT_READ, 0,
     (uint8_t *)&g_nus_service},
    {{ATT_BT_UUID_SIZE, characterUUID}, GATT_PERMIT_READ, 0,
     &g_nus_rx_props},
    {{ATT_UUID_SIZE, g_nus_rx_uuid}, GATT_PERMIT_WRITE, 0, g_att_rx_value},
    {{ATT_BT_UUID_SIZE, characterUUID}, GATT_PERMIT_READ, 0,
     &g_nus_tx_props},
    {{ATT_UUID_SIZE, g_nus_tx_uuid}, GATT_PERMIT_READ, 0, g_att_tx_value},
    {{ATT_BT_UUID_SIZE, clientCharCfgUUID}, GATT_PERMIT_READ | GATT_PERMIT_WRITE,
     0, (uint8_t *)g_att_tx_cccd},
};

static void queue_event(uint8_t type, uint8_t status, uint16_t handle,
                        const uint8_t *data, uint16_t len)
{
    moepcb_ble_wch_event_t event;
    uint16_t index;

    event.type = type;
    event.status = status;
    event.connection_handle = handle;
    event.data_len = len > MOEPCB_BLE_EVENT_PAYLOAD_MAX
                         ? MOEPCB_BLE_EVENT_PAYLOAD_MAX
                         : len;
    for (index = 0U; index < event.data_len; index++)
    {
        event.data[index] = data[index];
    }
    for (; index < MOEPCB_BLE_EVENT_PAYLOAD_MAX; index++)
    {
        event.data[index] = 0U;
    }
    (void)MoEPCB_BleWchQueueEventFromIsr(&event);
}

static void ble_state_changed(gapRole_States_t state, gapRoleEvent_t *event)
{
    uint8_t adv_state = (uint8_t)(state & GAPROLE_STATE_ADV_MASK);

    if ((event != NULL) && (event->gap.opcode == GAP_LINK_ESTABLISHED_EVENT) &&
        (event->gap.hdr.status == SUCCESS))
    {
        g_peripheral_conn_handle = event->linkCmpl.connectionHandle;
#ifdef MOEPCB_FIXED_PEER
        partner_connected = MoEPCB_PartnerMatches(event->linkCmpl.devAddrType,
                                                  event->linkCmpl.devAddr);
#endif
        MoEPCB_BleTransportOnConnect(g_peripheral_conn_handle);
        /* Request a short connection interval (7.5-15 ms) for responsive OTA & control. */
        (void)GAPRole_PeripheralConnParamUpdateReq(
            g_peripheral_conn_handle, 6U, 12U, 0U, 200U, g_ble_task_id);
        queue_event(MOEPCB_BLE_EVENT_CONNECTED, SUCCESS,
                    g_peripheral_conn_handle, NULL, 0U);
    }
    else if ((event != NULL) &&
             (event->gap.opcode == GAP_LINK_TERMINATED_EVENT))
    {
        uint16_t handle = event->linkTerminate.connectionHandle;
        MoEPCB_BleTransportOnDisconnect(handle);
        g_peripheral_conn_handle = 0U;
#ifdef MOEPCB_FIXED_PEER
        partner_connected = 0;
#endif
        MoEPCB_BleProfileOnDisconnect();
        /* The WCH V1.4 Peripheral example restarts advertising from the
         * link-terminated event (Peripheral_LinkTerminated); the stack does
         * not resume it on its own.  Without this the board stays silent
         * after the first disconnect.
         *
         * Keep the restart, but gate it on the user's intent. Deleting the
         * whole block would be wrong in the other direction: then a user who
         * never touched the switch would lose the radio on the first
         * disconnect, which is the bug this block was added to fix. The gate
         * is one word and it is also what makes "switch the radio off"
         * survive: switching off while connected terminates the link, that
         * termination arrives here, and an ungated restart would put the
         * advertiser straight back on -- the switch would visibly do nothing.
         *
         * Read it once per event, never twice: the writer is the main loop,
         * this runs inside the stack's callback, and one byte load is the only
         * access whose consistency matters. Inside the gate the set is
         * unconditional -- by the time this event runs the role is in WAITING,
         * and asking for advertising again is exactly what the example does. */
        if (g_adv_user_enabled != 0U)
        {
            uint8_t advertising = TRUE;
            (void)GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED,
                                       sizeof(advertising), &advertising);
        }
        queue_event(MOEPCB_BLE_EVENT_DISCONNECTED, event->gap.hdr.status,
                    handle, NULL, 0U);
    }
    else if (adv_state == GAPROLE_ADVERTISING)
    {
        queue_event(MOEPCB_BLE_EVENT_ADVERTISING, SUCCESS, 0U, NULL, 0U);
    }
}

static void ble_broadcaster_state_changed(gapRole_States_t state)
{
    if (state == GAPROLE_ADVERTISING)
    {
        queue_event(MOEPCB_BLE_EVENT_ADVERTISING, SUCCESS, 0U, NULL, 0U);
    }
}

static void ble_rssi_read(uint16_t conn_handle, int8_t rssi)
{
    (void)conn_handle;
    (void)rssi;
}

static void ble_param_update(uint16_t conn_handle, uint16_t interval,
                             uint16_t latency, uint16_t timeout)
{
    (void)conn_handle;
    (void)interval;
    (void)latency;
    (void)timeout;
}

static uint32_t ble_rtc_clock(void)
{
    return RTC_GetCounter();
}

static int ble_time_init(void)
{
    bleClockConfig_t clock = {0};

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
    PWR_BackupAccessCmd(ENABLE);
    RCC_LSICmd(ENABLE);
    RCC_LSEConfig(RCC_LSE_OFF);
    RCC_RTCCLKConfig(RCC_RTCCLKSource_LSI);
    RCC_RTCCLKCmd(ENABLE);
    RTC_WaitForLastTask();
    RTC_SetPrescaler(1U);
    RTC_WaitForLastTask();
    RTC_SetCounter(0U);
    RTC_WaitForLastTask();
    /* Match the WCH V1.4 EVT bring-up: calibrate the internal 32 kHz source
     * before registering TMOS timers. Without this first calibration the BLE
     * scheduler can run with a materially wrong time base and never reach a
     * reliable advertising interval. */
    Calibration_LSI(Level_64);
    clock.ClockAccuracy = BLE_CLOCK_ACCURACY;
    clock.ClockFrequency = BLE_CLOCK_FREQUENCY;
    clock.ClockMaxCount = 0xFFFFFFFFUL;
    clock.getClockValue = ble_rtc_clock;
    return TMOS_TimerInit(&clock) == SUCCESS ? 0 : -1;
}

static void ble_peripheral_task(void)
{
    uint8_t *message;

    if (g_ble_task_id == INVALID_TASK_ID)
    {
        return;
    }
    while ((message = tmos_msg_receive(g_ble_task_id)) != NULL)
    {
        tmos_event_hdr_t *header = (tmos_event_hdr_t *)message;
        if (header->event == GAP_MSG_EVENT)
        {
            gapRoleEvent_t *gap = (gapRoleEvent_t *)message;
            /* GAP role callbacks already update the project transport. Keep
             * this branch for diagnostics and future RSSI/event handling. */
            (void)gap;
#ifdef MOEPCB_NEARBY
            if (gap->gap.opcode == GAP_ADV_DATA_UPDATE_DONE_EVENT) {
                adv_busy = 0;
                if (gap->gap.hdr.status == SUCCESS) nearby.updates++;
                else nearby.errors++;
            }
#endif
        }
        else if (header->event == GATT_MSG_EVENT)
        {
            gattMsgEvent_t *gatt = (gattMsgEvent_t *)message;
            if (gatt->method == ATT_MTU_UPDATED_EVENT)
            {
                uint16_t mtu = gatt->msg.mtuEvt.MTU;
                MoEPCB_BleTransportSetPayloadLimit(mtu > 3U ? mtu - 3U : 1U);
            }
        }
        tmos_msg_deallocate(message);
    }
}

static uint16_t ble_task(uint8_t task_id, uint16_t events)
{
    (void)task_id;

    if ((events & BLE_START_DEVICE_EVENT) != 0U)
    {
        bStatus_t status = GAPRole_PeripheralStartDevice(
            g_ble_task_id, &g_bond_callbacks, &g_peripheral_callbacks);

        /* This is the only place that observes whether advertising actually
         * started: queueing the event in MoEPCB_BleWchRuntimeInit() does not
         * run it. The result is published for the USB readout. */
        if (status == SUCCESS)
        {
            ble_diag_stage(MOEPCB_BLE_STAGE_STARTED);
        }
        else
        {
            ble_diag_fail(MOEPCB_BLE_STAGE_START_FAIL, (int32_t)status);
        }
        events ^= BLE_START_DEVICE_EVENT;
    }
    if ((events & SYS_EVENT_MSG) != 0U)
    {
        ble_peripheral_task();
        events ^= SYS_EVENT_MSG;
    }
    return events;
}

static int ble_notify_backend(uint16_t handle, const uint8_t *data, uint16_t len)
{
    attHandleValueNoti_t notification;
    uint8_t *allocated;
    uint16_t copy_len = len;
    uint16_t mtu = ATT_GetMTU(handle);

    if ((handle != g_peripheral_conn_handle) || (data == NULL) || (len == 0U) ||
        (len > MOEPCB_BLE_ATT_MAX_PAYLOAD) ||
        (GATTServApp_ReadCharCfg(handle, g_att_tx_cccd) != GATT_CLIENT_CFG_NOTIFY))
    {
        return -1;
    }
    if ((mtu > 3U) && (copy_len > (uint16_t)(mtu - 3U)))
    {
        return -1;
    }
    allocated = (uint8_t *)GATT_bm_alloc(handle, ATT_HANDLE_VALUE_NOTI,
                                         copy_len, NULL, 0U);
    if (allocated == NULL)
    {
        return -1;
    }
    for (uint16_t index = 0U; index < copy_len; index++)
    {
        allocated[index] = data[index];
    }
    notification.handle = g_nus_attrs[NUS_TX_VALUE_IDX].handle;
    notification.len = copy_len;
    notification.pValue = allocated;
    if (GATT_Notification(handle, &notification, FALSE) != SUCCESS)
    {
        GATT_bm_free((gattMsg_t *)&notification, ATT_HANDLE_VALUE_NOTI);
        return -1;
    }
    /* V1.4 reports notification acceptance synchronously; the transport
     * completion seam is advanced here, while future async variants can use
     * the same callback path. */
    MoEPCB_BleTransportOnNotifyComplete(handle, SUCCESS);
    return 0;
}

static bStatus_t nus_read_attr(uint16_t conn_handle, gattAttribute_t *attr,
                               uint8_t *value, uint16_t *len, uint16_t offset,
                               uint16_t max_len, uint8_t method)
{
    uint16_t available;
    (void)conn_handle;
    (void)method;
    if ((attr == NULL) || (value == NULL) || (len == NULL) ||
        (offset > MOEPCB_BLE_ATT_MAX_PAYLOAD))
    {
        return ATT_ERR_INVALID_OFFSET;
    }
    available = (uint16_t)(MOEPCB_BLE_ATT_MAX_PAYLOAD - offset);
    if (available > max_len)
    {
        available = max_len;
    }
    for (uint16_t index = 0U; index < available; index++)
    {
        value[index] = attr->pValue[offset + index];
    }
    *len = available;
    return SUCCESS;
}

static bStatus_t nus_write_attr(uint16_t conn_handle, gattAttribute_t *attr,
                                uint8_t *value, uint16_t len, uint16_t offset,
                                uint8_t method)
{
    bStatus_t status;

    if ((attr == NULL) || (value == NULL) || (offset != 0U))
    {
        return ATT_ERR_INVALID_OFFSET;
    }
    if (attr->handle == g_nus_attrs[NUS_TX_CCCD_IDX].handle)
    {
        status = GATTServApp_ProcessCCCWriteReq(conn_handle, attr, value, len,
                                                offset, GATT_CLIENT_CFG_NOTIFY);
        return status;
    }
    if (attr->handle != g_nus_attrs[NUS_RX_VALUE_IDX].handle)
    {
        return ATT_ERR_WRITE_NOT_PERMITTED;
    }
    if (len > MOEPCB_BLE_ATT_MAX_PAYLOAD)
    {
        return ATT_ERR_INVALID_VALUE_SIZE;
    }
    (void)method;
    (void)MoEPCB_BleTransportOnRxWrite(conn_handle, value, len);
    queue_event(MOEPCB_BLE_EVENT_RX_DATA, SUCCESS, conn_handle, value, len);
    return SUCCESS;
}

static int ble_register_nus(void)
{
    bStatus_t status;

    status = GGS_AddService(GATT_ALL_SERVICES);
    if (status != SUCCESS)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_NUS_GGS_FAIL, (int32_t)status);
        return -1;
    }
    status = GATTServApp_AddService(GATT_ALL_SERVICES);
    if (status != SUCCESS)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_NUS_GATTS_FAIL, (int32_t)status);
        return -1;
    }
    GATTServApp_InitCharCfg(INVALID_CONNHANDLE, g_att_tx_cccd);
    status = GATTServApp_RegisterService(g_nus_attrs, NUS_ATTR_COUNT,
                                         GATT_MAX_ENCRYPT_KEY_SIZE,
                                         &g_nus_callbacks);
    if (status != SUCCESS)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_NUS_SVC_FAIL, (int32_t)status);
        return -1;
    }
    return 0;
}

/*
 * Runtime advertising switch (the panel key's >= 1.5 s tier).
 *
 * What it does and does not do
 * ----------------------------
 * It moves GAPROLE_ADVERT_ENABLED and, when switching off, drops the current
 * link first. It does NOT tear the BLE stack down: BLE_LibInit(), the TMOS
 * timer and the baseband interrupts all keep running, so the radio is still
 * clocked and the current draw does not go to zero. That is a deliberate
 * trade, not an oversight -- a stop/start of the library would re-enter the
 * bring-up path that docs/BENCH_LOG.md records as the most fragile part of
 * this firmware, and it would have to rebuild the GATT database, the bond
 * callbacks and the MAC-dependent device name to come back. Stopping the
 * advertiser is reversible, has one failure mode, and is what the user asked
 * for ("stop being visible/connectable"), so the README-level promise is
 * exactly that much and no more.
 *
 * Why the link is terminated before the advertiser is switched off
 * ----------------------------------------------------------------
 * GAPROLE_ADVERT_ENABLED = 0 stops advertising; it says nothing about an
 * existing connection. Switching the key while a peer (nRF Connect, a NUS
 * link) is attached would therefore leave the link up with the switch reading
 * "off", and the user would conclude the switch does not work. So the order is
 * fixed: terminate the link, then switch the advertiser off. The termination
 * completes later, in ble_state_changed(), and the link-terminated branch
 * there is gated on the same intent word this function writes -- so the
 * "restart advertising after a disconnect" path cannot undo a user "off".
 *
 * Why the intent word, and not GAPRole_GetParameter()
 * ---------------------------------------------------
 * The switch state the user sees must be "what I asked for, and what the stack
 * accepted", never "what the stack currently thinks". A failed write leaves
 * both the stack and this module exactly as they were, so the caller can
 * report the failure instead of a state change that did not happen. The write
 * order matters for the same reason: the intent is committed only after the
 * stack accepted the value. If it were committed first, a refused write would
 * leave the intent saying "off" while the air still shows the device -- and
 * then the next disconnect would keep it off, hiding the failure behind a
 * state change the stack never performed.
 *
 * The word is not persisted. It survives disconnects and stack-internal
 * events, but not a reset: the board either reboots with the key down (a
 * gesture that can switch the radio off again) or the switch is one press
 * away, and a flash write on every toggle would put the intent in the same
 * place the crash record lives, for no benefit anyone can observe.
 *
 * Context: main loop only
 * -----------------------
 * Called from Panel_Key_Service(), i.e. the cooperative main loop, which is
 * the same context GAPRole_PeripheralStartDevice() is driven from. It must
 * never be called from a BLE callback or interrupt: GAPRole_SetParameter()
 * ends up in the role's own parameter handling, which the stack is already
 * inside while a callback of its own is running. The callback side only reads
 * the intent word, which is why that word is volatile and written before any
 * handler that consults it can run to completion.
 *
 * Return value: 0 when the stack accepted the request, -1 when it refused;
 * the refusal is published in the stage telemetry as 0x16 ADV_TOGGLE_FAIL with
 * the raw bStatus_t in `detail` (see firmware/tools/BLE_DIAG.md).
 *
 * Reference: WCH V1.4 BLE Peripheral role (GAPROLE_ADVERT_ENABLED,
 * GAPRole_TerminateLink), https://github.com/openwch/ch32v20x
 */
int MoEPCB_BleWchSetAdvertising(uint8_t on)
{
    uint8_t advertising = (on != 0U) ? TRUE : FALSE;
    bStatus_t status;

    if ((on != 0U) == (g_adv_user_enabled != 0U))
    {
        return 0;
    }

    if (advertising == FALSE)
    {
        /* Drop the link first (see above). A failed termination is not
         * reported as a failed switch: the advertiser is still switched off
         * below, so the user's request is honoured either way, and the only
         * consequence of a refusal is a link that will terminate on its own
         * supervision timeout. The link-terminated handler is already gated on
         * the intent word, so "off" survives that later event. */
        if (g_peripheral_conn_handle != 0U)
        {
            (void)GAPRole_TerminateLink(g_peripheral_conn_handle);
        }
    }

    status = GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED,
                                  sizeof(advertising), &advertising);
    if (status != SUCCESS)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_ADV_TOGGLE_FAIL, (int32_t)status);
        return -1;
    }

    g_adv_user_enabled = advertising;
#ifdef MOEPCB_NEARBY
    Nearby_ScanEnable(advertising);
#endif
    ble_diag_stage((advertising != FALSE) ? MOEPCB_BLE_STAGE_STARTED
                                          : MOEPCB_BLE_STAGE_ADV_USER_OFF);
    return 0;
}

uint8_t MoEPCB_BleWchAdvertisingEnabled(void)
{
    return g_adv_user_enabled;
}

uint8_t MoEPCB_BleWchTxSubscribed(void)
{
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_PERIPHERAL)
    if (g_peripheral_conn_handle == 0U)
    {
        return 0U;
    }
    return (GATTServApp_ReadCharCfg(g_peripheral_conn_handle,
                                    g_att_tx_cccd) ==
            GATT_CLIENT_CFG_NOTIFY)
               ? 1U
               : 0U;
#else
    return 0U;
#endif
}

#ifdef MOEPCB_BLE_EXTERNAL_PA
static void ble_external_pa_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    /*
     * Cirno's AT2401C is wired as an external RF front end. Its TXEN/RXEN
     * controls are on PA12/PA11 respectively. USB D+/D- use PB7/PB6 on this
     * board, so the PA controls can be enabled in the combined USB+BLE image.
     *
     * Reference: WCH BLE V1.4 PA control API and BLE_UART example family,
     * https://github.com/openwch/ch32v20x
     */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    gpio.GPIO_Pin = GPIO_Pin_11 | GPIO_Pin_12;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);

    /* Start with both external front-end paths disabled. */
    GPIOA->BCR = GPIO_Pin_11 | GPIO_Pin_12;

    g_pa_lna_control.txEnableGPIO = (uint32_t)&GPIOA->BSHR;
    g_pa_lna_control.txDisableGPIO = (uint32_t)&GPIOA->BCR;
    g_pa_lna_control.tx_pin = GPIO_Pin_12;
    g_pa_lna_control.rxEnableGPIO = (uint32_t)&GPIOA->BSHR;
    g_pa_lna_control.rxDisableGPIO = (uint32_t)&GPIOA->BCR;
    g_pa_lna_control.rx_pin = GPIO_Pin_11;
    BLE_PAControlInit(&g_pa_lna_control);

    /* Calibrate RF registers after the role and PA control path exist. */
    BLE_RegInit();
}
#endif

int MoEPCB_BleWchRuntimeInit(void)
{
    bleConfig_t config;
    uint8_t mac[6];
    uint8_t index;
    bStatus_t status;

    ble_diag_stage(MOEPCB_BLE_STAGE_ENTER);
    g_LLE_IRQLibHandlerLocation = (uint32_t)LLE_IRQLibHandler;
    for (index = 0U; index < sizeof(mac); index++)
    {
        mac[index] = 0U;
    }
    FLASH_GetMACAddress(mac);
    tmos_memset(&config, 0, sizeof(config));
    config.MEMAddr = (uint32_t)g_ble_mem_buf;
    config.MEMLen = BLE_MEMHEAP_SIZE;
    config.BufMaxLen = BLE_BUFF_MAX_LEN;
    config.BufNumber = BLE_BUFF_NUM;
    config.TxNumEvent = BLE_TX_NUM_EVENT;
    config.TxPower = BLE_TX_POWER;
    config.ClockFrequency = BLE_CLOCK_FREQUENCY;
    config.ClockAccuracy = BLE_CLOCK_ACCURACY;
    config.ConnectNumber = (BLE_PERIPHERAL_MAX_CONNECTION & 3U) |
                           ((BLE_CENTRAL_MAX_CONNECTION & 3U) << 2U);
    for (index = 0U; index < sizeof(mac); index++)
    {
        config.MacAddr[index] = mac[index];
    }
    OSC->HSE_CAL_CTRL &= ~(0x07UL << 28U);
    OSC->HSE_CAL_CTRL |= (0x03UL << 28U) | (3UL << 24U);
    status = BLE_LibInit(&config);
    if (status != SUCCESS)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_LIB_FAIL, (int32_t)status);
        return -1;
    }
    ble_diag_stage(MOEPCB_BLE_STAGE_LIB_OK);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_CRC, ENABLE);
    NVIC_EnableIRQ(BB_IRQn);
    NVIC_EnableIRQ(LLE_IRQn);
    g_ble_task_id = TMOS_ProcessEventRegister(ble_task);
    if (g_ble_task_id == INVALID_TASK_ID)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_TASK_FAIL, (int32_t)g_ble_task_id);
        return -1;
    }
    if (ble_time_init() != 0)
    {
        ble_diag_fail(MOEPCB_BLE_STAGE_TIME_FAIL, -1);
        return -1;
    }
    if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_PERIPHERAL)
    {
        MoEPCB_BleTransportSetNotifyBackend(ble_notify_backend);
        g_peripheral_callbacks.pfnStateChange = ble_state_changed;
        g_peripheral_callbacks.pfnRssiRead = ble_rssi_read;
        g_peripheral_callbacks.pfnParamUpdate = ble_param_update;
        status = GAPRole_PeripheralInit();
        if (status != SUCCESS)
        {
            ble_diag_fail(MOEPCB_BLE_STAGE_ROLE_FAIL, (int32_t)status);
            return -1;
        }
#ifdef MOEPCB_BLE_PEERSCAN
        /* Observe target only, and the placement is load-bearing: the Central
         * role has to be initialized *after* this call claims the shared
         * `gapRole_TaskID` (so GAPRole_CentralInit() skips the stack service
         * registrations instead of repeating them) and *before* the Peripheral
         * role is started, because GAPRole_RegisterCentralTaskID() only
         * promotes to Peripheral+Central (profileRole 12) when that slot is
         * already taken, and because the start call hands profileRole to
         * GAP_DeviceInit(). Called in the other order the scan is configured
         * but the dual-mode init never happens. A failure here only disables
         * the scan; the DAP/advertising path stays up and the status is in
         * the 0x16 readout. */
        MoEPCB_BlePeerScanRoleInit();
#endif
        /* Match the WCH Peripheral/BLE_UART example: register the broadcaster
         * callback before loading advertising data and starting the role. */
        GAPRole_BroadcasterSetCB(&g_broadcaster_callbacks);
#ifdef MOEPCB_BLE_EXTERNAL_PA
        ble_external_pa_init();
#endif
        (void)MoEPCB_BleProfileDeviceName(mac, sizeof(mac), g_device_name,
                                          sizeof(g_device_name));
        (void)MoEPCB_BleProfileBuildAdvData(g_adv_data, sizeof(g_adv_data),
                                             &g_adv_data_len);
#ifdef MOEPCB_NEARBY
        Nearby_Init(mac, g_adv_data);
        Nearby_Encode(g_adv_data, 0);
        g_adv_data_len = 31;
        adv_busy = 0;
        beacon_due = 0;
#endif
        (void)MoEPCB_BleProfileBuildScanRespData(g_device_name,
                                                 g_scan_rsp_data,
                                                 sizeof(g_scan_rsp_data),
                                                 &g_scan_rsp_data_len);
#ifdef MOEPCB_NEARBY
        nearby_rsp_base_len = g_scan_rsp_data_len;
        {
            uint8_t *tail = &g_scan_rsp_data[nearby_rsp_base_len];
            Nearby_BuildRspTail(tail);
            g_scan_rsp_data_len += 10U;
        }
#endif
        {
            uint8_t advertising = TRUE;
            uint16_t min_interval = 8U;
            uint16_t max_interval = 20U;
            status = GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED,
                                          sizeof(advertising), &advertising);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_ADV_ENABLE_FAIL, (int32_t)status);
                return -1;
            }
            status = GAPRole_SetParameter(GAPROLE_ADVERT_DATA, g_adv_data_len,
                                          g_adv_data);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_ADV_DATA_FAIL, (int32_t)status);
                return -1;
            }
            status = GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA,
                                          g_scan_rsp_data_len,
                                          g_scan_rsp_data);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_SCAN_RSP_FAIL, (int32_t)status);
                return -1;
            }
            status = GAPRole_SetParameter(GAPROLE_MIN_CONN_INTERVAL,
                                          sizeof(min_interval), &min_interval);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_MIN_INT_FAIL, (int32_t)status);
                return -1;
            }
            status = GAPRole_SetParameter(GAPROLE_MAX_CONN_INTERVAL,
                                          sizeof(max_interval), &max_interval);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_MAX_INT_FAIL, (int32_t)status);
                return -1;
            }
            status = GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN,
                                       BLE_ADV_INTERVAL);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_GAPPARAM_FAIL, (int32_t)status);
                return -1;
            }
            status = GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX,
                                       BLE_ADV_INTERVAL);
            if (status != SUCCESS)
            {
                ble_diag_fail(MOEPCB_BLE_STAGE_GAPPARAM_FAIL, (int32_t)status);
                return -1;
            }
        }
        if (ble_register_nus() != 0)
        {
            return -1;
        }
        status = GGS_SetParameter(GGS_DEVICE_NAME_ATT,
                                  (uint8_t)(sizeof(g_device_name) - 1U),
                                  (uint8_t *)g_device_name);
        if (status != SUCCESS)
        {
            ble_diag_fail(MOEPCB_BLE_STAGE_GGS_FAIL, (int32_t)status);
            return -1;
        }
        /* Match the WCH Peripheral example: start the GAP role from its TMOS
         * task after initialization, rather than calling it inline while the
         * USB+BLE runtime is still bringing up its other peripherals. */
        status = tmos_set_event(g_ble_task_id, BLE_START_DEVICE_EVENT);
        if (status != SUCCESS)
        {
            ble_diag_fail(MOEPCB_BLE_STAGE_EVENT_FAIL, (int32_t)status);
            return -1;
        }
#ifdef MOEPCB_BLE_PEERSCAN
        /* Observe target only: add peer scanning on top of the Peripheral role,
         * so this image advertises (and can hold a NUS link) while it also
         * receives peer advertisements. Read the result with
         * `ble_diag_read.py --observe`. */
        (void)MoEPCB_BlePeerScanStart();
#endif
        ble_diag_stage(MOEPCB_BLE_STAGE_QUEUED);
        return 0;
    }
    if (GAPRole_CentralInit() != SUCCESS)
    {
        return -1;
    }
#ifdef MOEPCB_BLE_EXTERNAL_PA
    /* The AT2401C front end is wired the same way in both roles; without this
     * the Central image would transmit through a disabled PA and receive with
     * the LNA off.  BLE_RegInit() inside also calibrates the RF registers once
     * the role exists. */
    ble_external_pa_init();
#endif
    /* The bring-up asks for advertising (Peripheral branch above); the intent
     * word has to agree with it, or the first link-terminated event would read
     * "the user switched it off" and leave the board silent. This is the
     * power-up value, and it is also what a re-init after an error resolves
     * to. */
    g_adv_user_enabled = 1U;
    /* Central role binding: GATT client, scan/connect/NUS discovery.  It owns
     * its own TMOS task, so g_ble_task_id is only used by the Peripheral
     * path above. */
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    if (MoEPCB_BleCentralRuntimeInit() != 0)
    {
        return -1;
    }
#endif
    return g_ble_task_id == INVALID_TASK_ID ? -1 : 0;
}

void MoEPCB_BleWchRuntimeService(void)
{
    TMOS_SystemProcess();
#ifdef MOEPCB_NEARBY
    uint32_t now = LED_Animation_SyncMillis();
    uint8_t enabled = g_adv_user_enabled && !MoEPCB_BleTransportConnected() &&
                      g_ble_diag_stage == MOEPCB_BLE_STAGE_STARTED;
    Nearby_Service(now, enabled);
    /* WCH GAP_UpdateAdvertisingData owns the buffer through UPDATE_DONE.
     * Never restart advertising just to update a timestamp or scan response. */
    if (enabled && !adv_busy && nearby.rsp_dirty &&
        g_scan_rsp_data_len > nearby_rsp_base_len) {
        Nearby_BuildRspTail(&g_scan_rsp_data[nearby_rsp_base_len]);
        nearby.rsp_dirty = 0;
        if (GAP_UpdateAdvertisingData(g_ble_task_id, FALSE, g_scan_rsp_data_len,
                                      g_scan_rsp_data) == SUCCESS)
            adv_busy = 1;
        else nearby.errors++;
    } else if (enabled && !adv_busy && (int32_t)(now - beacon_due) >= 0) {
        beacon_due = now + 10;
        Nearby_Encode(beacon, now);
        if (GAP_UpdateAdvertisingData(g_ble_task_id, TRUE, sizeof(beacon), beacon) == SUCCESS)
            adv_busy = 1;
        else nearby.errors++;
    }
#endif
}
