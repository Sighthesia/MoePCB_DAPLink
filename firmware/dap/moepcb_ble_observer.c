/*
 * Observer (scan-only) WCH V1.4 role binding. See moepcb_ble_observer.h for the
 * co-existence question this answers and the USB readout it publishes.
 *
 * Sequence mirrors the vendor EVT Observer example
 * (vendor/ch32v20x/EVT/EXAM/BLE/Observer/APP/observer.c): register a TMOS task,
 * GAPRole_ObserverInit(), a queued start event that runs
 * GAPRole_ObserverStartDevice(), and a GAP_DEVICE_INIT_DONE_EVENT that opens the
 * first discovery. Unlike the vendor example this keeps counters and the last
 * result instead of a device list, so the readout fits one USB packet and the
 * RAM cost stays negligible.
 */
#include "ch32v20x.h"
#include "wchble.h"

#include "moepcb_ble_observer.h"

#define MOEPCB_BLE_OBS_START_EVENT 0x0001U

/* Discovery duration is in 625 us units; 1600 = 1 s. The vendor example uses
 * 4800 (3 s) and re-arms discovery from the completion event, which is also
 * what happens below so scanning never silently stops. */
#define MOEPCB_BLE_OBS_SCAN_DURATION 1600U
#define MOEPCB_BLE_OBS_DISCOVERY_MODE DEVDISC_MODE_ALL
#define MOEPCB_BLE_OBS_ACTIVE_SCAN TRUE
#define MOEPCB_BLE_OBS_WHITE_LIST FALSE
/* Only feeds the stack's own result list; the readout keeps the last event. */
#define MOEPCB_BLE_OBS_MAX_SCAN_RES 4U

static tmosTaskID g_obs_task_id = INVALID_TASK_ID;
static gapRoleObserverCB_t g_obs_callbacks;
static volatile uint32_t g_obs_diag[MOEPCB_BLE_OBSERVER_DIAG_COUNT];

uint32_t MoEPCB_BleObserverDiag(uint8_t index)
{
    return index < MOEPCB_BLE_OBSERVER_DIAG_COUNT ? g_obs_diag[index] : 0U;
}

uint32_t MoEPCB_BleObserverCount(void)
{
    return g_obs_diag[MOEPCB_BLE_OBS_DEVICE_INFO_EVENTS];
}

int8_t MoEPCB_BleObserverLastRssi(void)
{
    /* Stored as a plain uint8 so the readout word stays comparable; the
     * signed value is restored here (and by the host decoder). */
    return (int8_t)(uint8_t)g_obs_diag[MOEPCB_BLE_OBS_LAST_RSSI];
}

static bStatus_t obs_start_discovery(void)
{
    return GAPRole_ObserverStartDiscovery(MOEPCB_BLE_OBS_DISCOVERY_MODE,
                                          MOEPCB_BLE_OBS_ACTIVE_SCAN,
                                          MOEPCB_BLE_OBS_WHITE_LIST);
}

/*
 * GAP/role callback. Runs in the TMOS context, so it only reads the event and
 * writes the counters; pEvent->deviceInfo.pEvtData is valid only for the
 * duration of the callback and is copied out field by field.
 */
static void obs_event(gapRoleEvent_t *pEvent)
{
    uint8_t index;

    switch (pEvent->gap.opcode)
    {
    case GAP_DEVICE_INIT_DONE_EVENT:
        g_obs_diag[MOEPCB_BLE_OBS_INIT_DONE_EVENTS]++;
        g_obs_diag[MOEPCB_BLE_OBS_DISC_START_STATUS] = (uint32_t)obs_start_discovery();
        break;

    case GAP_DEVICE_INFO_EVENT:
    {
        const gapDeviceInfoEvent_t *info = &pEvent->deviceInfo;
        uint8_t copy_len = info->dataLen > 8U ? 8U : info->dataLen;
        uint32_t addr_low = 0U;
        uint32_t addr_high = 0U;
        uint32_t data_low = 0U;
        uint32_t data_high = 0U;

        g_obs_diag[MOEPCB_BLE_OBS_DEVICE_INFO_EVENTS]++;

        for (index = 0U; index < 4U; index++)
        {
            addr_low |= (uint32_t)info->addr[index] << (8U * index);
        }
        addr_high = (uint32_t)info->addr[4] | ((uint32_t)info->addr[5] << 8U);
        for (index = 0U; (index < copy_len) && (index < 4U); index++)
        {
            data_low |= (uint32_t)info->pEvtData[index] << (8U * index);
        }
        for (; index < copy_len; index++)
        {
            data_high |= (uint32_t)info->pEvtData[index] << (8U * (index - 4U));
        }

        g_obs_diag[MOEPCB_BLE_OBS_LAST_RSSI] = (uint32_t)(uint8_t)info->rssi;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_ADDR_TYPE] = info->addrType;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_ADDR_LOW] = addr_low;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_ADDR_HIGH] = addr_high;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_DATA_LEN] = info->dataLen;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_DATA_LOW] = data_low;
        g_obs_diag[MOEPCB_BLE_OBS_LAST_DATA_HIGH] = data_high;
        break;
    }

    case GAP_DEVICE_DISCOVERY_EVENT:
        /* The stack stops discovery when the duration elapses; re-arm it here
         * the way the vendor example does. */
        g_obs_diag[MOEPCB_BLE_OBS_DISCOVERY_EVENTS]++;
        g_obs_diag[MOEPCB_BLE_OBS_DISC_START_STATUS] = (uint32_t)obs_start_discovery();
        break;

    default:
        g_obs_diag[MOEPCB_BLE_OBS_OTHER_EVENTS]++;
        break;
    }
}

static uint16_t obs_task(uint8_t task_id, uint16_t events)
{
    (void)task_id;

    if ((events & MOEPCB_BLE_OBS_START_EVENT) != 0U)
    {
        g_obs_diag[MOEPCB_BLE_OBS_DEVICE_START_STATUS] =
            (uint32_t)GAPRole_ObserverStartDevice(&g_obs_callbacks);
        events ^= MOEPCB_BLE_OBS_START_EVENT;
    }
    if ((events & SYS_EVENT_MSG) != 0U)
    {
        uint8_t *message;

        while ((message = tmos_msg_receive(g_obs_task_id)) != NULL)
        {
            /* Nothing here consumes GAP messages: the role callback above
             * already saw every event it needs. Drain so the queue cannot
             * fill up and stall the stack. */
            tmos_msg_deallocate(message);
        }
        events ^= SYS_EVENT_MSG;
    }
    return events;
}

int MoEPCB_BleObserverStart(void)
{
    uint8_t scan_res = MOEPCB_BLE_OBS_MAX_SCAN_RES;
    bStatus_t status;

    /* Same order as the vendor example's main(): the role is initialized
     * first, then the app task is registered. */
    status = GAPRole_ObserverInit();
    g_obs_diag[MOEPCB_BLE_OBS_INIT_STATUS] = (uint32_t)status;
    if (status != SUCCESS)
    {
        return -1;
    }
    g_obs_task_id = TMOS_ProcessEventRegister(obs_task);
    if (g_obs_task_id == INVALID_TASK_ID)
    {
        g_obs_diag[MOEPCB_BLE_OBS_QUEUE_STATUS] = 0xFFFFFFFFUL;
        return -1;
    }
    g_obs_callbacks.eventCB = obs_event;
    (void)GAPRole_SetParameter(GAPROLE_MAX_SCAN_RES, sizeof(scan_res), &scan_res);
    (void)GAP_SetParamValue(TGAP_DISC_SCAN, MOEPCB_BLE_OBS_SCAN_DURATION);
    /* Same reason as the Peripheral role: start the role from its own TMOS
     * event instead of inline while the runtime is still bringing up USB. */
    status = tmos_set_event(g_obs_task_id, MOEPCB_BLE_OBS_START_EVENT);
    g_obs_diag[MOEPCB_BLE_OBS_QUEUE_STATUS] = (uint32_t)status;
    return status == SUCCESS ? 0 : -1;
}
