/*
 * MoEPCB payload-only variant of the WCH Broadcaster application task.
 *
 * This keeps the official Broadcaster task/event flow while replacing only
 * advertData and scanRspData with the MoEPCB payload. Reference:
 * https://github.com/openwch/ch32v20x
 */
#include "CONFIG.h"
#include "broadcaster.h"

#define MOEPCB_BROADCASTER_TASK_ID_INVALID 0xFFU

static uint8_t g_task_id = MOEPCB_BROADCASTER_TASK_ID_INVALID;

static uint8_t g_scan_rsp_data[] = {
    0x0CU,
    GAP_ADTYPE_LOCAL_NAME_COMPLETE,
    'M', 'o', 'E', 'P', 'C', 'B', '-', '4', 'E', 'E', '0',
};

static uint8_t g_advert_data[] = {
    0x02U, GAP_ADTYPE_FLAGS,
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    0x11U, GAP_ADTYPE_128BIT_MORE,
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
    0x07U, GAP_ADTYPE_LOCAL_NAME_SHORT,
    'M', 'o', 'E', 'P', 'C', 'B',
};

static void process_tmos_message(tmos_event_hdr_t *message)
{
    (void)message;
}

static void state_notification(gapRole_States_t state)
{
    (void)state;
}

static gapRolesBroadcasterCBs_t g_callbacks = {
    state_notification,
    NULL,
};

static uint16_t process_event(uint8_t task_id, uint16_t events)
{
    uint8_t *message;

    (void)task_id;
    if ((events & SYS_EVENT_MSG) != 0U)
    {
        if ((message = tmos_msg_receive(g_task_id)) != NULL)
        {
            process_tmos_message((tmos_event_hdr_t *)message);
            tmos_msg_deallocate(message);
        }
        return (uint16_t)(events ^ SYS_EVENT_MSG);
    }
    if ((events & SBP_START_DEVICE_EVT) != 0U)
    {
        (void)GAPRole_BroadcasterStartDevice(&g_callbacks);
        return (uint16_t)(events ^ SBP_START_DEVICE_EVT);
    }
    return 0U;
}

void MoEPCB_Broadcaster_Init(void)
{
    uint8_t advertising = TRUE;
    /* The full name is in scan response; this event type makes the payload
     * scannable while keeping the diagnostic broadcaster non-connectable. */
    uint8_t event_type = GAP_ADTYPE_ADV_SCAN_IND;
    uint16_t advertising_interval = 160U;

    g_task_id = TMOS_ProcessEventRegister(process_event);
    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(advertising),
                         &advertising);
    GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, sizeof(event_type),
                         &event_type);
    GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, sizeof(g_scan_rsp_data),
                         g_scan_rsp_data);
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, sizeof(g_advert_data),
                         g_advert_data);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, advertising_interval);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, advertising_interval);
    if (g_task_id != MOEPCB_BROADCASTER_TASK_ID_INVALID)
    {
        tmos_set_event(g_task_id, SBP_START_DEVICE_EVT);
    }
}
