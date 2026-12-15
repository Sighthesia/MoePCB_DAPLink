/*
 * WCH V1.4 Central-role binding.  See moepcb_ble_central_runtime.h for the
 * sequencing and the readout.
 *
 * The project-owned state machine (moepcb_ble_central.c) decides *whether* a
 * step is done; this file only performs the radio/GATT calls and reports
 * results through its seams.  Keeping the split means the state machine stays
 * host-testable and this file stays a thin translation of the vendor example.
 *
 * Reference: openwch/ch32v20x V1.4 CentPeri/Central examples
 * (vendor/ch32v20x/EVT/EXAM/BLE/{CentPeri,Central}/APP/central.c).
 */
#include "ch32v20x.h"
#include "wchble.h"

#include "moepcb_ble_adv.h"
#include "moepcb_partner.h"
#include "moepcb_ble_central.h"
#include "moepcb_ble_central_runtime.h"

#include <stddef.h>
#include "moepcb_ble_config.h"
#include "moepcb_ble_peer.h"
#include "moepcb_ble_transport.h"

#define CENTRAL_START_EVENT          0x0001U
#define CENTRAL_SCAN_RETRY_EVENT     0x0002U
#define CENTRAL_LINK_TIMEOUT_EVENT   0x0004U
#define CENTRAL_SVC_DISCOVERY_EVENT  0x0008U
#define CENTRAL_RSSI_EVENT           0x0010U

/* Scan duration is in 625 us units; the stack posts GAP_DEVICE_DISCOVERY_EVENT
 * when it elapses and the event handler re-arms it.  1600 = 1 s, the same
 * cadence the peer-scan image uses. */
#define CENTRAL_SCAN_DURATION        1600U
/* One-shot fallback for the case the stack never forwards init-done to this
 * task.  The peer-scan experiment measured exactly that on hardware: the
 * fallback timer, not init-done, opened discovery.  500 ticks ~= 0.31 s. */
#define CENTRAL_SCAN_FALLBACK_TICKS  500U
/* 3200 ticks = 2 s to establish a link after a matched advertisement. */
#define CENTRAL_LINK_TIMEOUT_TICKS   3200U
/* Give the peer's ATT server a moment before the first GATT request. */
#define CENTRAL_SVC_DELAY_TICKS      800U
#define CENTRAL_RSSI_PERIOD_TICKS    1600U
/* 23 is the default ATT MTU and the largest this stack can carry with
 * BLE_BUFF_MAX_LEN 27 (the runtime's HCI buffer).  Requesting more would only
 * be clamped; keeping the number explicit means the negotiated value is a
 * measurement, not an assumption. */
#define CENTRAL_MTU_REQUEST          23U
/* ATT "attribute not found" error code; the WCH header only names a subset. */
#define CENTRAL_ATT_ERR_NOT_FOUND    0x0AU

/* NUS service UUID in the byte order the WCH stack advertises and compares
 * (little-endian 128-bit).  Same array as moepcb_ble_wch_runtime.c; the two
 * must agree, and the host-side UUID string lives in moepcb_ble_config.h. */
static const uint8_t k_nus_service_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
};
static const uint8_t k_nus_rx_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x02U, 0x00U, 0x40U, 0x6EU,
};
static const uint8_t k_nus_tx_uuid[ATT_UUID_SIZE] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x03U, 0x00U, 0x40U, 0x6EU,
};

static tmosTaskID g_task_id = INVALID_TASK_ID;
static gapCentralRoleCB_t g_role_callbacks;
static gapBondCBs_t g_bond_callbacks;
static uint16_t g_conn_handle = GAP_CONNHANDLE_INIT;
static uint16_t g_svc_start;
static uint16_t g_svc_end;
static uint16_t g_rx_handle;
static uint16_t g_tx_handle;
static uint16_t g_cccd_handle;
static uint8_t g_cccd_write_pending;
static int8_t g_rssi;
static volatile uint32_t g_diag[MOEPCB_BLE_CENTRAL_RUNTIME_DIAG_COUNT];

static uint16_t central_task_event(uint8_t task_id, uint16_t events);
static void central_event_cb(gapRoleEvent_t *pEvent);
static void central_rssi_cb(uint16_t conn_handle, int8_t rssi);
static void central_hci_mtu_cb(uint16_t conn_handle, uint16_t max_tx,
                               uint16_t max_rx);
static void central_passcode_cb(uint8_t *device_addr, uint16_t conn_handle,
                                uint8_t ui_inputs, uint8_t ui_outputs);
static void central_pair_state_cb(uint16_t conn_handle, uint8_t state,
                                  uint8_t status);
static void central_process_gatt(gattMsgEvent_t *pMsg);
static void central_start_scan(void);
static void central_start_service_discovery(void);
static void central_fail_link(void);
static int central_write_backend(uint16_t handle, const uint8_t *data,
                                 uint16_t len);

static void diag_init(void)
{
    uint8_t index;

    for (index = 0U; index < MOEPCB_BLE_CENTRAL_RUNTIME_DIAG_COUNT; index++)
    {
        g_diag[index] = 0U;
    }
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_TASK] =
        MOEPCB_BLE_CENTRAL_RUNTIME_NOT_ATTEMPTED;
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_START] =
        MOEPCB_BLE_CENTRAL_RUNTIME_NOT_ATTEMPTED;
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_SCAN] =
        MOEPCB_BLE_CENTRAL_RUNTIME_NOT_ATTEMPTED;
}

uint32_t MoEPCB_BleCentralRuntimeDiag(uint8_t index)
{
    if (index == MOEPCB_BLE_CENTRAL_DIAG_STATE)
    {
        /* Live value: the state machine is the owner and can change between
         * events, so a cached copy in the array would age. */
        return (uint32_t)MoEPCB_BleCentralState();
    }
    return index < MOEPCB_BLE_CENTRAL_RUNTIME_DIAG_COUNT ? g_diag[index] : 0U;
}

int8_t MoEPCB_BleCentralRuntimeRssi(void)
{
    return g_rssi;
}

static void central_note_mtu(uint16_t conn_handle, uint16_t mtu)
{
    if (mtu < 23U)
    {
        mtu = 23U;
    }
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_MTU] = mtu;
    MoEPCB_BleCentralOnMtuExchanged(conn_handle,
                                    (uint16_t)(mtu > 3U ? mtu - 3U : 20U));
}

/*
 * Abort a live link whose discovery failed.  The project state machine enters
 * ERROR with the retry gate armed and deliberately refuses to rescan while a
 * link is still up, so the binding has to drop the link; the terminate event
 * then calls Start() and opens discovery again.
 */
static void central_fail_link(void)
{
    if (g_conn_handle != GAP_CONNHANDLE_INIT)
    {
        (void)GAPRole_TerminateLink(g_conn_handle);
    }
}

static void central_start_scan(void)
{
    bStatus_t status;

    if (MoEPCB_BleCentralState() != MOEPCB_BLE_CENTRAL_SCANNING)
    {
        return;
    }
    status = GAPRole_CentralStartDiscovery(DEVDISC_MODE_ALL, TRUE, FALSE);
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_SCAN] = (uint32_t)status;
}

static void central_restart_scan(void)
{
    (void)MoEPCB_BleCentralStart();
    central_start_scan();
}

static void central_establish_link(void)
{
    uint8_t addr[MOEPCB_BLE_PEER_ADDR_LEN];
    uint8_t addr_type;
    bStatus_t status;

    if (MoEPCB_BlePeerGetAddr(addr) != 0)
    {
        central_restart_scan();
        return;
    }
    addr_type = MoEPCB_BlePeerAddrType();
    status = GAPRole_CentralEstablishLink(FALSE, FALSE, addr_type, addr);
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_CONNECT_TRIES]++;
    if (status != SUCCESS)
    {
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_CONNECT_FAILED]++;
        central_restart_scan();
        return;
    }
    (void)tmos_start_task(g_task_id, CENTRAL_LINK_TIMEOUT_EVENT,
                          CENTRAL_LINK_TIMEOUT_TICKS);
}

/*
 * Parse one scan report.  The advertisement carries the NUS UUID and the
 * shortened "MoEPCB" name, which is enough for both filters the peer module
 * applies; the scan response carries the full name and is not required.
 */
static void central_handle_adv(const gapDeviceInfoEvent_t *info)
{
    char name[MOEPCB_BLE_DEVICE_NAME_LEN];
    uint8_t has_name;

    if ((info == NULL) || (info->pEvtData == NULL) || (info->dataLen == 0U))
    {
        return;
    }
    if (!MoEPCB_BleAdvHasServiceUuid(info->pEvtData, info->dataLen,
                                     k_nus_service_uuid))
    {
        return;
    }
    has_name = MoEPCB_BleAdvCopyName(info->pEvtData, info->dataLen, name,
                                     sizeof(name));
    if ((has_name == 0U) ||
        (!MoEPCB_BlePeerMatchScan(1, name)))
    {
        return;
    }
    if (MoEPCB_BleCentralState() != MOEPCB_BLE_CENTRAL_SCANNING)
    {
        return;
    }
#ifdef MOEPCB_FIXED_PEER
    if (!MoEPCB_PartnerMatches(info->addrType, info->addr)) return;
#endif
    MoEPCB_BleCentralOnScanResult(info->addrType, info->addr, 1, name);
    if (MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING)
    {
        /* Do not establish from inside the scan-result callback: the vendor
         * examples start the link from GAP_DEVICE_DISCOVERY_EVENT, after the
         * scan window completes.  Starting it here was measured on hardware
         * (2026-12-09) as 42/42 create-link failures while the same address
         * kept matching, i.e. the call was accepted but never connected. */
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_MATCHES]++;
    }
}

static void central_event_cb(gapRoleEvent_t *pEvent)
{
    if (pEvent == NULL)
    {
        return;
    }

    switch (pEvent->gap.opcode)
    {
    case GAP_DEVICE_INIT_DONE_EVENT:
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_INIT_DONE]++;
        central_start_scan();
        break;

    case GAP_DEVICE_INFO_EVENT:
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_DEVICE_INFO]++;
        central_handle_adv(&pEvent->deviceInfo);
        break;

    case GAP_DEVICE_DISCOVERY_EVENT:
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_DISCOVERY]++;
        if (MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING)
        {
            /* The scan window is over; now the vendor-supported moment to
             * create the link. */
            central_establish_link();
        }
        else if (MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING)
        {
            central_start_scan();
        }
        break;

    case GAP_LINK_ESTABLISHED_EVENT:
        (void)tmos_stop_task(g_task_id, CENTRAL_LINK_TIMEOUT_EVENT);
        if (pEvent->gap.hdr.status != SUCCESS)
        {
            g_diag[MOEPCB_BLE_CENTRAL_DIAG_CONNECT_FAILED]++;
            /* Last create-link failure status.  The NOTIFY slot is otherwise
             * the notification count; a nonzero value here means the most
             * recent failure happened before any NUS traffic could flow, and
             * the host readout labels it accordingly. */
            g_diag[MOEPCB_BLE_CENTRAL_DIAG_NOTIFY] = pEvent->gap.hdr.status;
            central_restart_scan();
            break;
        }
        g_conn_handle = pEvent->linkCmpl.connectionHandle;
#ifdef MOEPCB_FIXED_PEER
        if (!MoEPCB_PartnerMatches(pEvent->linkCmpl.devAddrType, pEvent->linkCmpl.devAddr)) {
            (void)GAPRole_TerminateLink(g_conn_handle);
            break;
        }
#endif
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_CONNECTED]++;
        MoEPCB_BleCentralOnConnected(g_conn_handle);
        {
            attExchangeMTUReq_t request;
            request.clientRxMTU = CENTRAL_MTU_REQUEST;
            (void)GATT_ExchangeMTU(g_conn_handle, &request, g_task_id);
        }
        (void)tmos_start_task(g_task_id, CENTRAL_SVC_DISCOVERY_EVENT,
                              CENTRAL_SVC_DELAY_TICKS);
        (void)tmos_start_task(g_task_id, CENTRAL_RSSI_EVENT,
                              CENTRAL_RSSI_PERIOD_TICKS);
        break;

    case GAP_LINK_TERMINATED_EVENT:
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_TERMINATED]++;
        (void)tmos_stop_task(g_task_id, CENTRAL_RSSI_EVENT);
        (void)tmos_stop_task(g_task_id, CENTRAL_SVC_DISCOVERY_EVENT);
        MoEPCB_BleCentralOnDisconnected(pEvent->linkTerminate.connectionHandle);
        g_conn_handle = GAP_CONNHANDLE_INIT;
        g_cccd_write_pending = 0U;
        g_rx_handle = 0U;
        g_tx_handle = 0U;
        g_cccd_handle = 0U;
        central_restart_scan();
        break;

    case GAP_LINK_PARAM_UPDATE_EVENT:
        break;

    default:
        break;
    }
}

static void central_rssi_cb(uint16_t conn_handle, int8_t rssi)
{
    if (conn_handle == g_conn_handle)
    {
        g_rssi = rssi;
    }
}

static void central_hci_mtu_cb(uint16_t conn_handle, uint16_t max_tx,
                               uint16_t max_rx)
{
    (void)conn_handle;
    (void)max_tx;
    (void)max_rx;
}

static void central_passcode_cb(uint8_t *device_addr, uint16_t conn_handle,
                                uint8_t ui_inputs, uint8_t ui_outputs)
{
    (void)device_addr;
    (void)ui_inputs;
    (void)ui_outputs;
    /* Pairing is disabled below, so this is unreachable in practice; answer
     * the request instead of leaving the stack waiting if it is ever enabled. */
    (void)GAPBondMgr_PasscodeRsp(conn_handle, SUCCESS, 0U);
}

static void central_pair_state_cb(uint16_t conn_handle, uint8_t state,
                                  uint8_t status)
{
    (void)conn_handle;
    (void)state;
    (void)status;
}

static uint8_t uuid_equals(const uint8_t *a, const uint8_t *b)
{
    uint8_t i;

    for (i = 0U; i < ATT_UUID_SIZE; i++)
    {
        if (a[i] != b[i])
        {
            return 0U;
        }
    }
    return 1U;
}

/* Characteristic declaration: handle(2) properties(1) value handle(2) UUID. */
static void central_parse_characteristics(const attReadByTypeRsp_t *rsp)
{
    uint16_t pair_len;
    uint16_t index;

    if ((rsp == NULL) || (rsp->pDataList == NULL))
    {
        return;
    }
    pair_len = rsp->len;
    if (pair_len < 7U)
    {
        return;
    }
    for (index = 0U; index < rsp->numPairs; index++)
    {
        const uint8_t *entry = &rsp->pDataList[(uint32_t)index * pair_len];
        uint16_t value_handle = BUILD_UINT16(entry[3], entry[4]);
        uint8_t uuid_len = (uint8_t)(pair_len - 5U);
        const uint8_t *uuid = &entry[5];

        if ((uuid_len == ATT_UUID_SIZE) &&
            uuid_equals(uuid, k_nus_rx_uuid))
        {
            g_rx_handle = value_handle;
        }
        else if ((uuid_len == ATT_UUID_SIZE) &&
                 uuid_equals(uuid, k_nus_tx_uuid))
        {
            g_tx_handle = value_handle;
        }
        else if (uuid_len == ATT_BT_UUID_SIZE)
        {
            uint16_t uuid16 = BUILD_UINT16(uuid[0], uuid[1]);
            if (uuid16 == 0x4002U)
            {
                g_rx_handle = value_handle;
            }
            else if (uuid16 == 0x4003U)
            {
                g_tx_handle = value_handle;
            }
        }
    }
}

/* Find-information pair list: handle(2) UUID(2). */
static uint16_t central_find_cccd(const attFindInfoRsp_t *rsp)
{
    uint16_t index;

    if ((rsp == NULL) || (rsp->pInfo == NULL) || (rsp->format != 0x01U))
    {
        return 0U;
    }
    for (index = 0U; index < rsp->numInfo; index++)
    {
        const uint8_t *pair = &rsp->pInfo[(uint32_t)index * 4U];
        uint16_t uuid = BUILD_UINT16(pair[2], pair[3]);

        if (uuid == GATT_CLIENT_CHAR_CFG_UUID)
        {
            return BUILD_UINT16(pair[0], pair[1]);
        }
    }
    return 0U;
}

static void central_write_cccd(void)
{
    attWriteReq_t request;
    uint8_t *value;
    uint16_t cccd = GATT_CLIENT_CFG_NOTIFY;

    if ((g_conn_handle == GAP_CONNHANDLE_INIT) || (g_cccd_handle == 0U))
    {
        return;
    }
    value = (uint8_t *)GATT_bm_alloc(g_conn_handle, ATT_WRITE_REQ,
                                     sizeof(cccd), NULL, 0U);
    if (value == NULL)
    {
        MoEPCB_BleCentralOnCccdWriteComplete(g_conn_handle,
                                             ATT_ERR_INSUFFICIENT_RESOURCES);
        central_fail_link();
        return;
    }
    value[0] = LO_UINT16(cccd);
    value[1] = HI_UINT16(cccd);
    request.handle = g_cccd_handle;
    request.len = sizeof(cccd);
    request.pValue = value;
    request.sig = FALSE;
    request.cmd = FALSE;

    g_cccd_write_pending = 1U;
    if (GATT_WriteCharValue(g_conn_handle, &request, g_task_id) != SUCCESS)
    {
        g_cccd_write_pending = 0U;
        GATT_bm_free((gattMsg_t *)&request, ATT_WRITE_REQ);
        MoEPCB_BleCentralOnCccdWriteComplete(g_conn_handle,
                                             ATT_ERR_UNSUPPORTED_REQ);
        central_fail_link();
    }
}

static void central_start_service_discovery(void)
{
    bStatus_t status;

    if (g_conn_handle == GAP_CONNHANDLE_INIT)
    {
        return;
    }
    if (MoEPCB_BleCentralState() != MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES)
    {
        return;
    }
    g_svc_start = 0U;
    g_svc_end = 0U;
    g_rx_handle = 0U;
    g_tx_handle = 0U;
    g_cccd_handle = 0U;

    status = GATT_DiscPrimaryServiceByUUID(g_conn_handle,
                                           (uint8_t *)k_nus_service_uuid,
                                           ATT_UUID_SIZE, g_task_id);
    if (status != SUCCESS)
    {
        MoEPCB_BleCentralOnServicesDiscovered(g_conn_handle,
                                              CENTRAL_ATT_ERR_NOT_FOUND, 0U);
        central_fail_link();
    }
}

static void central_process_gatt(gattMsgEvent_t *pMsg)
{
    uint16_t handle;

    if (pMsg == NULL)
    {
        return;
    }
    handle = pMsg->connHandle;

    switch (pMsg->method)
    {
    case ATT_MTU_UPDATED_EVENT:
        central_note_mtu(handle, pMsg->msg.mtuEvt.MTU);
        break;

    case ATT_EXCHANGE_MTU_RSP:
    {
        uint16_t mtu = pMsg->msg.exchangeMTURsp.serverRxMTU;
        if (mtu > CENTRAL_MTU_REQUEST)
        {
            mtu = CENTRAL_MTU_REQUEST;
        }
        central_note_mtu(handle, mtu);
        break;
    }

    case ATT_ERROR_RSP:
    {
        uint8_t error = pMsg->msg.errorRsp.errCode;
        uint8_t request = pMsg->msg.errorRsp.reqOpcode;

        g_diag[MOEPCB_BLE_CENTRAL_DIAG_GATT_ERRORS]++;
        switch (request)
        {
        case ATT_EXCHANGE_MTU_REQ:
            central_note_mtu(handle, CENTRAL_MTU_REQUEST);
            break;
        case ATT_FIND_BY_TYPE_VALUE_REQ:
            MoEPCB_BleCentralOnServicesDiscovered(handle, error, 0U);
            central_fail_link();
            break;
        case ATT_READ_BY_TYPE_REQ:
            MoEPCB_BleCentralOnCharacteristicsDiscovered(handle, error, 0U, 0U);
            central_fail_link();
            break;
        case ATT_FIND_INFO_REQ:
            MoEPCB_BleCentralOnDescriptorsDiscovered(handle, error, 0U);
            central_fail_link();
            break;
        case ATT_WRITE_REQ:
            if (g_cccd_write_pending != 0U)
            {
                g_cccd_write_pending = 0U;
                MoEPCB_BleCentralOnCccdWriteComplete(handle, error);
                central_fail_link();
            }
            else
            {
                MoEPCB_BleCentralOnNotifyComplete(handle, error);
            }
            break;
        default:
            break;
        }
        break;
    }

    case ATT_FIND_BY_TYPE_VALUE_RSP:
    {
        const attFindByTypeValueRsp_t *rsp = &pMsg->msg.findByTypeValueRsp;

        if (rsp->numInfo > 0U)
        {
            g_svc_start = ATT_ATTR_HANDLE(rsp->pHandlesInfo, 0U);
            g_svc_end = ATT_GRP_END_HANDLE(rsp->pHandlesInfo, 0U);
        }
        if (pMsg->hdr.status == bleProcedureComplete)
        {
            MoEPCB_BleCentralOnServicesDiscovered(handle, 0U, g_svc_start);
            if (g_svc_start != 0U)
            {
                bStatus_t status = GATT_DiscAllChars(handle, g_svc_start,
                                                     g_svc_end, g_task_id);
                if (status != SUCCESS)
                {
                    MoEPCB_BleCentralOnCharacteristicsDiscovered(
                        handle, CENTRAL_ATT_ERR_NOT_FOUND, 0U, 0U);
                    central_fail_link();
                }
            }
            else
            {
                central_fail_link();
            }
        }
        break;
    }

    case ATT_READ_BY_TYPE_RSP:
        central_parse_characteristics(&pMsg->msg.readByTypeRsp);
        if (pMsg->hdr.status == bleProcedureComplete)
        {
            if ((g_rx_handle != 0U) && (g_tx_handle != 0U))
            {
                bStatus_t status;
                MoEPCB_BleCentralOnCharacteristicsDiscovered(
                    handle, 0U, g_rx_handle, g_tx_handle);
                status = GATT_DiscAllCharDescs(handle,
                                               (uint16_t)(g_tx_handle + 1U),
                                               g_svc_end, g_task_id);
                if (status != SUCCESS)
                {
                    MoEPCB_BleCentralOnDescriptorsDiscovered(
                        handle, CENTRAL_ATT_ERR_NOT_FOUND, 0U);
                    central_fail_link();
                }
            }
            else
            {
                MoEPCB_BleCentralOnCharacteristicsDiscovered(
                    handle, CENTRAL_ATT_ERR_NOT_FOUND, 0U, 0U);
                central_fail_link();
            }
        }
        break;

    case ATT_FIND_INFO_RSP:
        if (g_cccd_handle == 0U)
        {
            g_cccd_handle = central_find_cccd(&pMsg->msg.findInfoRsp);
        }
        if (pMsg->hdr.status == bleProcedureComplete)
        {
            MoEPCB_BleCentralOnDescriptorsDiscovered(handle, 0U, g_cccd_handle);
            if (g_cccd_handle != 0U)
            {
                central_write_cccd();
            }
            else
            {
                central_fail_link();
            }
        }
        break;

    case ATT_WRITE_RSP:
        if (g_cccd_write_pending != 0U)
        {
            g_cccd_write_pending = 0U;
            MoEPCB_BleCentralOnCccdWriteComplete(handle, 0U);
        }
        else
        {
            /* A completed NUS RX write: retire the transport chunk. */
            MoEPCB_BleCentralOnNotifyComplete(handle, 0U);
        }
        break;

    case ATT_HANDLE_VALUE_NOTI:
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_NOTIFY]++;
        (void)MoEPCB_BleCentralOnRxNotification(
            handle, pMsg->msg.handleValueNoti.pValue,
            pMsg->msg.handleValueNoti.len);
        break;

    case ATT_HANDLE_VALUE_IND:
        /* NUS TX is Notify, but confirm an indication rather than leaving the
         * peer's ATT server waiting if a future peer uses one. */
        (void)ATT_HandleValueCfm(handle);
        (void)MoEPCB_BleCentralOnRxNotification(
            handle, pMsg->msg.handleValueInd.pValue,
            pMsg->msg.handleValueInd.len);
        break;

    default:
        break;
    }

    GATT_bm_free(&pMsg->msg, pMsg->method);
}

/*
 * NUS RX write backend for the shared transport (Central = GATT client).
 * One ATT Write Request per chunk; the ATT_WRITE_RSP completes it, which is
 * what makes the transport's single-in-flight rule hold on this side too.
 * A failure here is reported to the caller as "busy/refused": the transport
 * keeps the chunk queued and retries on the next Service pass.
 */
static int central_write_backend(uint16_t handle, const uint8_t *data,
                                 uint16_t len)
{
    attWriteReq_t request;
    uint8_t *value;

    if ((!MoEPCB_BleCentralConnected()) || (handle != g_conn_handle) ||
        (data == NULL) || (len == 0U) || (g_rx_handle == 0U) ||
        (len > MOEPCB_BLE_ATT_MAX_PAYLOAD))
    {
        return -1;
    }
    value = (uint8_t *)GATT_bm_alloc(handle, ATT_WRITE_REQ, len, NULL, 0U);
    if (value == NULL)
    {
        return -1;
    }
    for (uint16_t index = 0U; index < len; index++)
    {
        value[index] = data[index];
    }
    request.handle = g_rx_handle;
    request.len = len;
    request.pValue = value;
    request.sig = FALSE;
    request.cmd = FALSE;
    if (GATT_WriteCharValue(handle, &request, g_task_id) != SUCCESS)
    {
        GATT_bm_free((gattMsg_t *)&request, ATT_WRITE_REQ);
        return -1;
    }
    return 0;
}

static uint16_t central_task_event(uint8_t task_id, uint16_t events)
{
    (void)task_id;

    if ((events & CENTRAL_START_EVENT) != 0U)
    {
        bStatus_t status = GAPRole_CentralStartDevice(g_task_id,
                                                      &g_bond_callbacks,
                                                      &g_role_callbacks);
        g_diag[MOEPCB_BLE_CENTRAL_DIAG_START] = (uint32_t)status;
        if (status == SUCCESS)
        {
            /* The peer-scan image proved init-done can stay silent on this
             * library; the fallback is what actually opens discovery. */
            (void)tmos_start_task(g_task_id, CENTRAL_SCAN_RETRY_EVENT,
                                  CENTRAL_SCAN_FALLBACK_TICKS);
        }
        events ^= CENTRAL_START_EVENT;
    }

    if ((events & CENTRAL_SCAN_RETRY_EVENT) != 0U)
    {
        if (g_diag[MOEPCB_BLE_CENTRAL_DIAG_SCAN] ==
            MOEPCB_BLE_CENTRAL_RUNTIME_NOT_ATTEMPTED)
        {
            central_start_scan();
        }
        events ^= CENTRAL_SCAN_RETRY_EVENT;
    }

    if ((events & CENTRAL_LINK_TIMEOUT_EVENT) != 0U)
    {
        if (MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING)
        {
            (void)GAPRole_TerminateLink(INVALID_CONNHANDLE);
            central_restart_scan();
        }
        events ^= CENTRAL_LINK_TIMEOUT_EVENT;
    }

    if ((events & CENTRAL_SVC_DISCOVERY_EVENT) != 0U)
    {
        central_start_service_discovery();
        events ^= CENTRAL_SVC_DISCOVERY_EVENT;
    }

    if ((events & CENTRAL_RSSI_EVENT) != 0U)
    {
        if (g_conn_handle != GAP_CONNHANDLE_INIT)
        {
            (void)GAPRole_ReadRssiCmd(g_conn_handle);
            (void)tmos_start_task(g_task_id, CENTRAL_RSSI_EVENT,
                                  CENTRAL_RSSI_PERIOD_TICKS);
        }
        events ^= CENTRAL_RSSI_EVENT;
    }

    if ((events & SYS_EVENT_MSG) != 0U)
    {
        uint8_t *message;

        while ((message = tmos_msg_receive(g_task_id)) != NULL)
        {
            tmos_event_hdr_t *header = (tmos_event_hdr_t *)message;

            if (header->event == GATT_MSG_EVENT)
            {
                central_process_gatt((gattMsgEvent_t *)message);
            }
            tmos_msg_deallocate(message);
        }
        events ^= SYS_EVENT_MSG;
    }

    return events;
}

int MoEPCB_BleCentralRuntimeInit(void)
{
    static const uint8_t device_name[] = "MoEPCB-Central";
    uint32_t passcode = 0U;
    uint8_t value;
    bStatus_t status;

    diag_init();
    g_role_callbacks.rssiCB = central_rssi_cb;
    g_role_callbacks.eventCB = central_event_cb;
    g_role_callbacks.ChangCB = central_hci_mtu_cb;
    g_bond_callbacks.passcodeCB = central_passcode_cb;
    g_bond_callbacks.pairStateCB = central_pair_state_cb;
    g_bond_callbacks.oobCB = NULL;

    g_task_id = TMOS_ProcessEventRegister(central_task_event);
    g_diag[MOEPCB_BLE_CENTRAL_DIAG_TASK] = (uint32_t)g_task_id;
    if (g_task_id == INVALID_TASK_ID)
    {
        return -1;
    }

    status = GATT_InitClient();
    if (status != SUCCESS)
    {
        return -1;
    }
    GATT_RegisterForInd((uint8_t)g_task_id);

    (void)GGS_AddService(GATT_ALL_SERVICES);
    (void)GATTServApp_AddService(GATT_ALL_SERVICES);
    (void)GGS_SetParameter(GGS_DEVICE_NAME_ATT,
                           (uint8_t)sizeof(device_name),
                           (uint8_t *)device_name);

    /* No pairing: the NUS characteristics carry no authentication
     * requirement and adding a passkey prompt would make a board-to-board
     * link depend on a human. */
    value = GAPBOND_PAIRING_MODE_NO_PAIRING;
    (void)GAPBondMgr_SetParameter(GAPBOND_CENT_PAIRING_MODE, sizeof(value),
                                  &value);
    value = FALSE;
    (void)GAPBondMgr_SetParameter(GAPBOND_CENT_MITM_PROTECTION, sizeof(value),
                                  &value);
    value = FALSE;
    (void)GAPBondMgr_SetParameter(GAPBOND_CENT_BONDING_ENABLED, sizeof(value),
                                  &value);
    (void)GAPBondMgr_SetParameter(GAPBOND_CENT_DEFAULT_PASSCODE,
                                  sizeof(passcode), &passcode);

    (void)GAP_SetParamValue(TGAP_DISC_SCAN, CENTRAL_SCAN_DURATION);
    (void)GAP_SetParamValue(TGAP_CONN_EST_INT_MIN, 12U);
    (void)GAP_SetParamValue(TGAP_CONN_EST_INT_MAX, 24U);
    (void)GAP_SetParamValue(TGAP_CONN_EST_SUPERV_TIMEOUT, 400U);

    MoEPCB_BleTransportSetNotifyBackend(central_write_backend);

    /* Project state: SCANNING so scan reports are accepted; the radio scan
     * itself is opened from the task events above. */
    (void)MoEPCB_BleCentralStart();

    status = tmos_set_event(g_task_id, CENTRAL_START_EVENT);
    return status == SUCCESS ? 0 : -1;
}
