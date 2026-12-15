/*
 * Peer scan (Central-role discovery) binding for the WCH V1.4 runtime. See
 * moepcb_ble_peerscan.h for why the Central role and not the Observer role,
 * and for the ordering rules the runtime has to respect.
 *
 * Sequence mirrors the vendor EVT CentPeri example's central half
 * (vendor/ch32v20x/EVT/EXAM/BLE/CentPeri/APP/central.c): register a TMOS task,
 * GAPRole_CentralStartDevice() from a queued event, then open discovery from
 * GAP_DEVICE_INIT_DONE_EVENT and re-arm it on GAP_DEVICE_DISCOVERY_EVENT.
 * Unlike the vendor example this never establishes a link - it keeps counters
 * and the last advertisement instead of a device list, so the readout fits one
 * USB packet and the RAM cost stays negligible.
 */
#include "ch32v20x.h"
#include "wchble.h"

#include "moepcb_ble_peerscan.h"
#ifdef MOEPCB_NEARBY
#include "moepcb_nearby.h"
#include "led_animation.h"
static uint8_t scanning_enabled = 1;
#endif

#define MOEPCB_BLE_SCAN_START_EVENT 0x0001U
#define MOEPCB_BLE_SCAN_RETRY_EVENT 0x0002U

/* Discovery duration is in 625 us units; 1600 = 1 s. The vendor example uses
 * 4800 (3 s) and re-arms discovery from the completion event, which is also
 * what happens below so scanning never silently stops. */
#define MOEPCB_BLE_SCAN_DURATION 1600U
#define MOEPCB_BLE_SCAN_DISCOVERY_MODE DEVDISC_MODE_ALL
#define MOEPCB_BLE_SCAN_ACTIVE_SCAN TRUE
#define MOEPCB_BLE_SCAN_WHITE_LIST FALSE
/* Only feeds the stack's own result list; the readout keeps the last event. */
#define MOEPCB_BLE_SCAN_MAX_SCAN_RES 4U
/* One-shot fallback, measured to be the *live* path rather than a safety net:
 * on hardware (2026-10-18) `init_done_events` stayed 0 for a whole session
 * while `discovery_events` advanced at exactly 1.00/s, so the device-init-done
 * event is never forwarded to this task and the scan below is what opens
 * discovery in practice. Keep it before/independent of that event; removing it
 * would silently stop scanning. Timeout is in TMOS ticks (625 us), so 500 is
 * ~0.31 s - late enough for the Peripheral role's own device init.
 * The value is only a starting point: discovery is re-armed from its own
 * completion event, which is what keeps the scan running. */
#define MOEPCB_BLE_SCAN_RETRY_MS 500U

static tmosTaskID g_scan_task_id = INVALID_TASK_ID;
static gapCentralRoleCB_t g_scan_callbacks;
static volatile uint32_t g_scan_diag[MOEPCB_BLE_PEERSCAN_DIAG_COUNT];

uint32_t MoEPCB_BlePeerScanDiag(uint8_t index)
{
    return index < MOEPCB_BLE_PEERSCAN_DIAG_COUNT ? g_scan_diag[index] : 0U;
}

uint32_t MoEPCB_BlePeerScanCount(void)
{
    return g_scan_diag[MOEPCB_BLE_SCAN_DEVICE_INFO_EVENTS];
}

int8_t MoEPCB_BlePeerScanLastRssi(void)
{
    /* Stored as a plain uint8 so the readout word stays comparable; the
     * signed value is restored here (and by the host decoder). */
    return (int8_t)(uint8_t)g_scan_diag[MOEPCB_BLE_SCAN_LAST_RSSI];
}

/*
 * The stack may dispatch the Central role's RSSI/length-change callbacks even
 * though this module only scans and never reads an RSSI or holds a link.
 * Filling them with no-ops (instead of NULL) keeps that dispatch from jumping
 * through a null pointer.
 */
static void scan_rssi_unused(uint16_t connHandle, int8_t rssi)
{
    (void)connHandle;
    (void)rssi;
}

static void scan_mtu_unused(uint16_t connHandle, uint16_t maxTx, uint16_t maxRx)
{
    (void)connHandle;
    (void)maxTx;
    (void)maxRx;
}

static bStatus_t scan_start_discovery(void)
{
#ifdef MOEPCB_NEARBY
    if (!scanning_enabled) return SUCCESS;
#endif
    return GAPRole_CentralStartDiscovery(MOEPCB_BLE_SCAN_DISCOVERY_MODE,
                                         MOEPCB_BLE_SCAN_ACTIVE_SCAN,
                                         MOEPCB_BLE_SCAN_WHITE_LIST);
}

/*
 * GAP/role callback. Runs in the TMOS context, so it only reads the event and
 * writes the counters; pEvent->deviceInfo.pEvtData is valid only for the
 * duration of the callback and is copied out field by field.
 */
static void scan_event(gapRoleEvent_t *pEvent)
{
    uint8_t index;

    switch (pEvent->gap.opcode)
    {
    case GAP_DEVICE_INIT_DONE_EVENT:
        g_scan_diag[MOEPCB_BLE_SCAN_INIT_DONE_EVENTS]++;
        g_scan_diag[MOEPCB_BLE_SCAN_DISC_START_STATUS] =
            (uint32_t)scan_start_discovery();
        break;

    case GAP_DEVICE_INFO_EVENT:
    {
        const gapDeviceInfoEvent_t *info = &pEvent->deviceInfo;
        uint8_t copy_len = info->dataLen > 8U ? 8U : info->dataLen;
        uint32_t addr_low = 0U;
        uint32_t addr_high = 0U;
        uint32_t data_low = 0U;
        uint32_t data_high = 0U;

        g_scan_diag[MOEPCB_BLE_SCAN_DEVICE_INFO_EVENTS]++;
#ifdef MOEPCB_NEARBY
        if (scanning_enabled && info->addrType == 0 &&
            info->eventType == GAP_ADRPT_ADV_IND)
            Nearby_Report(info->addr, info->pEvtData, info->dataLen, LED_Animation_SyncMillis());
        else if (scanning_enabled && info->addrType == 0 &&
                 info->eventType == GAP_ADRPT_SCAN_RSP)
            Nearby_RspReport(info->addr, info->pEvtData, info->dataLen, LED_Animation_SyncMillis());
#endif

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

        g_scan_diag[MOEPCB_BLE_SCAN_LAST_RSSI] = (uint32_t)(uint8_t)info->rssi;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_ADDR_TYPE] = info->addrType;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_ADDR_LOW] = addr_low;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_ADDR_HIGH] = addr_high;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_DATA_LEN] = info->dataLen;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_DATA_LOW] = data_low;
        g_scan_diag[MOEPCB_BLE_SCAN_LAST_DATA_HIGH] = data_high;
        break;
    }

    case GAP_DEVICE_DISCOVERY_EVENT:
        /* The stack stops discovery when the duration elapses; re-arm it here
         * the way the vendor example does. */
        g_scan_diag[MOEPCB_BLE_SCAN_DISCOVERY_EVENTS]++;
        g_scan_diag[MOEPCB_BLE_SCAN_DISC_START_STATUS] =
            (uint32_t)scan_start_discovery();
        break;

    default:
        g_scan_diag[MOEPCB_BLE_SCAN_OTHER_EVENTS]++;
        break;
    }
}

static uint16_t scan_task(uint8_t task_id, uint16_t events)
{
    (void)task_id;

    if ((events & MOEPCB_BLE_SCAN_START_EVENT) != 0U)
    {
        g_scan_diag[MOEPCB_BLE_SCAN_DEVICE_START_STATUS] =
            (uint32_t)GAPRole_CentralStartDevice(g_scan_task_id, NULL,
                                                 &g_scan_callbacks);
        /* Armed regardless of the start result: the fallback below is what
         * makes "no advertisements" distinguishable from "discovery never
         * started". */
        (void)tmos_start_task(g_scan_task_id, MOEPCB_BLE_SCAN_RETRY_EVENT,
                              MOEPCB_BLE_SCAN_RETRY_MS);
        events ^= MOEPCB_BLE_SCAN_START_EVENT;
    }
    if ((events & MOEPCB_BLE_SCAN_RETRY_EVENT) != 0U)
    {
        if (g_scan_diag[MOEPCB_BLE_SCAN_DISC_START_STATUS] ==
            MOEPCB_BLE_SCAN_NOT_ATTEMPTED)
        {
            g_scan_diag[MOEPCB_BLE_SCAN_DISC_START_STATUS] =
                (uint32_t)scan_start_discovery();
        }
        events ^= MOEPCB_BLE_SCAN_RETRY_EVENT;
    }
    if ((events & SYS_EVENT_MSG) != 0U)
    {
        uint8_t *message;

        while ((message = tmos_msg_receive(g_scan_task_id)) != NULL)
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

void MoEPCB_BlePeerScanRoleInit(void)
{
    uint8_t index;

    /* Counters and "last peer" fields start at zero (nothing seen yet); the
     * status words start as not-attempted so a step that is never reached
     * cannot be read as SUCCESS. */
    for (index = 0U; index < MOEPCB_BLE_PEERSCAN_DIAG_COUNT; index++)
    {
        g_scan_diag[index] = 0U;
    }
    g_scan_diag[MOEPCB_BLE_SCAN_DEVICE_START_STATUS] =
        MOEPCB_BLE_SCAN_NOT_ATTEMPTED;
    g_scan_diag[MOEPCB_BLE_SCAN_QUEUE_STATUS] = MOEPCB_BLE_SCAN_NOT_ATTEMPTED;
    g_scan_diag[MOEPCB_BLE_SCAN_DISC_START_STATUS] =
        MOEPCB_BLE_SCAN_NOT_ATTEMPTED;
    g_scan_diag[MOEPCB_BLE_SCAN_INIT_STATUS] =
        (uint32_t)GAPRole_CentralInit();
}

int MoEPCB_BlePeerScanStart(void)
{
    uint8_t scan_res = MOEPCB_BLE_SCAN_MAX_SCAN_RES;
#ifdef MOEPCB_NEARBY
    scan_res = 0;
    (void)GAP_SetParamValue(TGAP_FILTER_ADV_REPORTS, FALSE);
#endif
    bStatus_t status;

    if (g_scan_diag[MOEPCB_BLE_SCAN_INIT_STATUS] != SUCCESS)
    {
        return -1;
    }
    g_scan_task_id = TMOS_ProcessEventRegister(scan_task);
    if (g_scan_task_id == INVALID_TASK_ID)
    {
        g_scan_diag[MOEPCB_BLE_SCAN_QUEUE_STATUS] = MOEPCB_BLE_SCAN_NO_TMOS_TASK;
        return -1;
    }
    g_scan_callbacks.rssiCB = scan_rssi_unused;
    g_scan_callbacks.eventCB = scan_event;
    g_scan_callbacks.ChangCB = scan_mtu_unused;
    (void)GAPRole_SetParameter(GAPROLE_MAX_SCAN_RES, sizeof(scan_res), &scan_res);
    (void)GAP_SetParamValue(TGAP_DISC_SCAN, MOEPCB_BLE_SCAN_DURATION);
    /* Same reason as the Peripheral role: start the role from its own TMOS
     * event instead of inline while the runtime is still bringing up USB. */
    status = tmos_set_event(g_scan_task_id, MOEPCB_BLE_SCAN_START_EVENT);
    g_scan_diag[MOEPCB_BLE_SCAN_QUEUE_STATUS] = (uint32_t)status;
    return status == SUCCESS ? 0 : -1;
}

#ifdef MOEPCB_NEARBY
void Nearby_ScanEnable(uint8_t enabled)
{
    scanning_enabled = enabled;
    if (enabled) (void)scan_start_discovery();
    else (void)GAPRole_CentralCancelDiscovery();
}
#endif
