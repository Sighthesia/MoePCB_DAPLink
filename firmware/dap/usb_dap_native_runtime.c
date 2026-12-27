/* usb_dap_native_runtime.c - CMSIS-DAP runtime adapter over the native USBFS probe
 *
 * USB transport: firmware/dap/usb_hid_probe_device.c (WCH CompatibilityHID USBFS
 * driver, https://github.com/openwch/ch32v20x) and usb_hid_probe_desc.c are reused
 * verbatim for the device identity, endpoints, DMA and interrupt state machine.
 * CMSIS-DAP core: ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 *
 * Data flow:
 *   EP1 OUT (interrupt)  --ISR--> request ring  --main--> DAP_ExecuteCommand
 *   EP0 SET_REPORT       --ISR--> control slot  --main--> DAP_ExecuteCommand
 *   DAP response         --main--> response ring --main--> EP2 IN (when free)
 *   EP0 GET_REPORT       <--ISR-- control response slot
 *
 * Only fast memcpy/queue operations run in the USB ISR. Every CMSIS-DAP command
 * is executed from the main loop.
 */
#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "usb_dap_native_runtime.h"
#include "DAP_config.h"
#include "DAP.h"
#include "led_animation.h"
#include <string.h>

/* At least two slots each so a response can be in flight while the next request
 * is being executed. Four gives headroom for command bursts. */
#define DAP_RT_SLOTS 4

#define DAP_RT_BARRIER() __asm volatile ("" ::: "memory")

typedef struct
{
    volatile uint8_t  head;
    volatile uint8_t  tail;
    volatile uint8_t  len[DAP_RT_SLOTS];
    uint8_t           data[DAP_RT_SLOTS][DAP_PACKET_SIZE];
} dap_rt_ring_t;

static dap_rt_ring_t          dap_rt_req;
static dap_rt_ring_t          dap_rt_resp;

/* EP0 control-transfer exchange (single outstanding request) */
static uint8_t                dap_rt_ctrl_req[DAP_PACKET_SIZE];
static volatile uint8_t       dap_rt_ctrl_req_len;
static volatile uint8_t       dap_rt_ctrl_req_ready;
static uint8_t                dap_rt_ctrl_resp[DAP_PACKET_SIZE];
static volatile uint16_t      dap_rt_ctrl_resp_len;

static volatile uint32_t      dap_rt_req_dropped;
static volatile uint32_t      dap_rt_resp_dropped;
static volatile uint32_t      dap_rt_ctrl_dropped;
static volatile uint32_t      dap_rt_generation;
static volatile uint8_t       dap_rt_reset_pending;

/* ---- single-producer/single-consumer ring buffer ------------------------ */

static uint8_t dap_rt_ring_push(dap_rt_ring_t *r, const uint8_t *data, uint16_t len)
{
    uint8_t head = r->head;
    uint8_t next = (uint8_t)((head + 1U) % DAP_RT_SLOTS);

    if (next == r->tail)
    {
        return 0; /* full */
    }
    if (len > DAP_PACKET_SIZE)
    {
        len = DAP_PACKET_SIZE;
    }
    r->len[head] = (uint8_t)len;
    memcpy(r->data[head], data, len);
    DAP_RT_BARRIER();
    r->head = next;
    return 1;
}

static uint8_t dap_rt_ring_pop(dap_rt_ring_t *r, uint8_t *out, uint16_t *len)
{
    uint8_t tail = r->tail;

    if (tail == r->head)
    {
        return 0; /* empty */
    }
    DAP_RT_BARRIER();
    *len = r->len[tail];
    memcpy(out, r->data[tail], *len);
    DAP_RT_BARRIER();
    r->tail = (uint8_t)((tail + 1U) % DAP_RT_SLOTS);
    return 1;
}

/* ---- weak-hook overrides called from the USB ISR ------------------------ */

uint8_t USB_HID_Probe_OnEp1Out(const uint8_t *buf, uint16_t len)
{
    if (dap_rt_reset_pending)
    {
        return 1;
    }
    if (len != 0U && buf[0] == ID_DAP_TransferAbort)
    {
        /* CMSIS-DAP defines this as an out-of-band command. It must reach the
         * active SWD loop immediately instead of waiting behind the ring. */
        DAP_TransferAbort = 1U;
        return 1;
    }
    if (dap_rt_ring_push(&dap_rt_req, buf, len) == 0)
    {
        dap_rt_req_dropped++; /* queue full: drop, EP1 is re-armed regardless */
    }
    return 1; /* report consumed in place, driver re-arms EP1 at buffer start */
}

void USB_HID_Probe_OnBusReset(void)
{
    /* The hook runs from USBFS_IRQHandler. Only publish small scalar state
     * here; the main loop owns the ring memory and performs the cleanup. */
    DAP_TransferAbort = 1U;
    dap_rt_generation++;
    dap_rt_reset_pending = 1U;
}

void USB_HID_Probe_OnSetupReport(const uint8_t *buf, uint16_t len)
{
    if (dap_rt_reset_pending)
    {
        return;
    }
    if (len != 0U && buf[0] == ID_DAP_TransferAbort)
    {
        DAP_TransferAbort = 1U;
        dap_rt_ctrl_resp_len = 0;
        return;
    }

    /* Keep the single control slot stable until the main loop copies it. */
    if (dap_rt_ctrl_req_ready)
    {
        dap_rt_ctrl_dropped++;
        return;
    }
    if (len > DAP_PACKET_SIZE)
    {
        len = DAP_PACKET_SIZE;
    }
    memcpy(dap_rt_ctrl_req, buf, len);
    dap_rt_ctrl_req_len = (uint8_t)len;
    DAP_RT_BARRIER();
    dap_rt_ctrl_req_ready = 1;
}

uint16_t USB_HID_Probe_OnGetReport(uint8_t *buf, uint16_t max_len)
{
    uint16_t len;

    if (dap_rt_ctrl_resp_len == 0)
    {
        return 0; /* no response yet: fall back to the probe report buffer */
    }
    len = dap_rt_ctrl_resp_len;
    if (len > max_len)
    {
        len = max_len;
    }
    memcpy(buf, dap_rt_ctrl_resp, len);
    dap_rt_ctrl_resp_len = 0;
    return len;
}

/* ---- EP2 IN transmit ---------------------------------------------------- */

static void dap_rt_send_pending(void)
{
    uint8_t  resp[DAP_PACKET_SIZE];
    uint16_t len;

    if (USBFS_Endp_Busy[DEF_UEP2])
    {
        return; /* previous response still in flight */
    }
    if (dap_rt_ring_pop(&dap_rt_resp, resp, &len) == 0)
    {
        return;
    }

    memcpy(USBFS_EP2_Buf, resp, len);
    USBFS_Endp_Busy[DEF_UEP2] = 1;
    USBFSD->UEP2_TX_LEN = len;
    USBFSD->UEP2_TX_CTRL = (USBFSD->UEP2_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;
}

/* ---- main-loop service -------------------------------------------------- */

/* Feed the strip what the probe is actually doing.
 *
 * The classification lives here rather than in the LED module so that
 * led_animation.c stays free of any DAP protocol dependency. A session event
 * gets its own signal because the host fires ID_DAP_Info dozens of times while
 * enumerating, and treating each one as an event would machine-gun the
 * display; routine traffic just winds the strip up.
 *
 * Exported, not static: the CMSIS-DAP v2 bulk transport
 * (firmware/dap/usb_dap_v2.c) sits in front of the same DAP_ExecuteCommand()
 * and must not classify traffic a second time. It lives in the runtime
 * adapter rather than in the v2 file because this is a property of the probe
 * session, not of a transport -- and because that keeps the v1 path free of
 * any dependency on the v2 module. */
void DAP_Activity_Note(const uint8_t *request, uint16_t length)
{
    /* Sampling the display or its BLE/config state must leave it untouched. */
    if (length >= 2U && request[0] == ID_DAP_Vendor0)
    {
        switch (request[1])
        {
            case 0x15U: case 0x1AU: case 0x1BU: case 0x1DU: case 0x1EU:
            case 0x20U: case 0x21U: case 0x22U: case 0x23U: case 0x24U:
            case 0x25U: case 0x26U: case 0x27U: case 0x28U: case 0x11U:
                return;
        }
    }
    switch (request[0])
    {
        case ID_DAP_Info:
        case ID_DAP_Connect:
        case ID_DAP_Disconnect:
        case ID_DAP_ResetTarget:
            LED_Activity_Event();
            break;
        default:
            LED_Activity_Talk();
            break;
    }
}

void DAP_Native_Runtime_Service(void)
{
    uint8_t  req[DAP_PACKET_SIZE];
    uint8_t  resp[DAP_PACKET_SIZE];
    uint16_t len;
    uint32_t ret;
    uint16_t out_len;
    uint8_t  ctrl_req[DAP_PACKET_SIZE];
    uint32_t generation;

    if (!USBFS_DevEnumStatus)
    {
        return;
    }

    if (dap_rt_reset_pending)
    {
        uint32_t reset_generation = dap_rt_generation;

        /* Hooks reject new reports while this flag is set, so resetting the
         * scalar queue state cannot race an ISR producer. Data bytes need not
         * be cleared because head/tail and the length flags make them stale. */
        dap_rt_req.head = 0U;
        dap_rt_req.tail = 0U;
        dap_rt_resp.head = 0U;
        dap_rt_resp.tail = 0U;
        dap_rt_ctrl_req_len = 0;
        dap_rt_ctrl_req_ready = 0;
        dap_rt_ctrl_resp_len = 0;

        if (reset_generation == dap_rt_generation)
        {
            dap_rt_reset_pending = 0U;
        }
        return;
    }

    /* Control SET_REPORT request first, since the matching GET_REPORT usually
     * follows immediately and reads the control response slot. */
    if (dap_rt_ctrl_req_ready)
    {
        generation = dap_rt_generation;
        uint8_t rlen = dap_rt_ctrl_req_len;
        if (rlen > DAP_PACKET_SIZE)
        {
            rlen = DAP_PACKET_SIZE;
        }
        /* Keep ready set while copying so an ISR cannot replace this request. */
        memcpy(ctrl_req, dap_rt_ctrl_req, rlen);
        dap_rt_ctrl_req_ready = 0;
        DAP_Activity_Note(ctrl_req, rlen);
        ret = DAP_ExecuteCommand(ctrl_req, dap_rt_ctrl_resp);
        out_len = (uint16_t)(ret & 0xFFFFU);
        if (out_len > DAP_PACKET_SIZE)
        {
            out_len = DAP_PACKET_SIZE;
        }
        if (generation == dap_rt_generation && USBFS_DevEnumStatus)
        {
            DAP_RT_BARRIER();
            dap_rt_ctrl_resp_len = out_len;
        }
    }

    /* Interrupt EP1 OUT requests. */
    if (dap_rt_ring_pop(&dap_rt_req, req, &len))
    {
        generation = dap_rt_generation;
        DAP_Activity_Note(req, len);
        ret = DAP_ExecuteCommand(req, resp);
        out_len = (uint16_t)(ret & 0xFFFFU);
        if (out_len > DAP_PACKET_SIZE)
        {
            out_len = DAP_PACKET_SIZE;
        }
        if (generation == dap_rt_generation && USBFS_DevEnumStatus &&
            dap_rt_ring_push(&dap_rt_resp, resp, out_len) == 0)
        {
            dap_rt_resp_dropped++;
        }
    }

    dap_rt_send_pending();
}

uint32_t DAP_Native_Runtime_GetDroppedRequests(void)
{
    return dap_rt_req_dropped;
}

/* 响应队列满导致的丢弃。改 DAP_PACKET_COUNT 时要和请求侧的一起看：
 * 请求侧非零 = 主机发太快；响应侧非零 = 本板处理或 EP2 发送跟不上。
 * 只要有一个非零，声明的流水线深度就超过了实际能力。 */
uint32_t DAP_Native_Runtime_GetDroppedResponses(void)
{
    return dap_rt_resp_dropped;
}
