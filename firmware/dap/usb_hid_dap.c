/* usb_hid_dap.c - glue between WCH USBFS device stack and CMSIS-DAP core
 * USB device driver based on openwch/ch32v20x EVT CompatibilityHID
 * https://github.com/openwch/ch32v20x
 * CMSIS-DAP core from ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 */
#include "ch32v20x_usbfs_device.h"
#include "usb_hid_dap.h"
#include "DAP_config.h"
#include "DAP.h"
#include <string.h>

/* request/response buffers, 64-byte HID reports (DAP_PACKET_SIZE) */
static uint8_t dap_request[DAP_PACKET_SIZE];
static uint8_t dap_response[DAP_PACKET_SIZE];

/* last Set_Report payload for GET_REPORT (some hosts use control pipe) */
static uint8_t dap_ctrl_report[DEF_USBD_UEP0_SIZE];
static uint16_t dap_ctrl_report_len;

/* ---- control transfer path (EP0) ---- */

void DAP_HID_SetReport(const uint8_t *buf, uint16_t len)
{
    if (len > sizeof(dap_ctrl_report)) len = sizeof(dap_ctrl_report);
    memcpy(dap_ctrl_report, buf, len);
    dap_ctrl_report_len = len;

    if (len != 0U && buf[0] == ID_DAP_TransferAbort)
    {
        /* TransferAbort is asynchronous and must not wait behind a command
         * currently running from the main loop. */
        DAP_TransferAbort = 1U;
        dap_ctrl_report_len = 0;
        return;
    }

    /* treat Set_Report as a DAP command: run it and stash response for
     * the following Get_Report (OpenOCD compatible control-transfer mode) */
    DAP_ExecuteCommand(buf, dap_ctrl_report);
    dap_ctrl_report_len = DAP_PACKET_SIZE;
}

uint16_t DAP_HID_GetReport(uint8_t *buf, uint16_t max_len)
{
    uint16_t len = dap_ctrl_report_len;
    if (len > max_len) len = max_len;
    memcpy(buf, dap_ctrl_report, len);
    dap_ctrl_report_len = 0;
    return len;
}

/* ---- interrupt endpoint path (EP1 OUT -> EP2 IN) ---- */

void DAP_HID_Service(void)
{
    if (!DAP_HID_RxReady) return;
    if (USBFS_Endp_Busy[DEF_UEP2]) return;

    uint16_t len = DAP_HID_RxLen;
    DAP_HID_RxReady = 0;
    if (len > DAP_PACKET_SIZE) len = DAP_PACKET_SIZE;

    memcpy(dap_request, USBFS_EP1_Buf, len);

    uint32_t resp = DAP_ExecuteCommand(dap_request, dap_response);
    uint16_t resp_len = (uint16_t)(resp & 0xFFFF);

    if (resp_len > DAP_PACKET_SIZE) resp_len = DAP_PACKET_SIZE;
    memcpy(USBFS_EP2_Buf, dap_response, resp_len);
    USBFS_Endp_Busy[DEF_UEP2] = 1;
    USBFSD->UEP2_TX_LEN = resp_len;
    USBFSD->UEP2_TX_CTRL = (USBFSD->UEP2_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;

    /* re-arm EP1 OUT */
    USBFSD->UEP1_RX_CTRL = (USBFSD->UEP1_RX_CTRL & ~USBFS_UEP_R_RES_MASK) | USBFS_UEP_R_RES_ACK;
}
