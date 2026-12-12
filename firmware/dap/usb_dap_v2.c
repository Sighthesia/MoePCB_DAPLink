/* usb_dap_v2.c - CMSIS-DAP v2 (bulk) transport for the native USBFS probe
 *
 * Interface 1 of the composite device. Interface 0 (EP1 OUT / EP2 IN, HID) is
 * the untouched CMSIS-DAP v1 path; this file adds the bulk path, and both
 * transports end up in the same DAP_ExecuteCommand().
 *
 * Wire format: a bulk interface carrying the *bare* CMSIS-DAP command and
 * reply, with byte 0 of the reply echoing the command id. No framing header of
 * any kind. Verified against pyocd 0.45.1 on 2026-09-30:
 *   pyocd/probe/pydapaccess/interface/pyusb_v2_backend.py  write()  -> ep_out.write(data)
 *   pyocd/probe/pydapaccess/cmsis_dap_core.py                dap_info() -> cmd = [DAP_INFO, id]
 * and the reply is validated with `resp[0] != DAP_INFO`. OpenOCD's cmsis-dap
 * driver does the same thing.
 *
 * DAPLink (https://github.com/ARMmbed/DAPLink) puts a 4-byte header in front of
 * the payload on this interface. That is a DAPLink extension, not the
 * CMSIS-DAP v2 standard, and framing this interface that way makes it actively
 * harmful here: pyocd prefers v2 over v1 whenever a probe offers both
 * (dap_access_cmsis_dap.py _get_interfaces, unless cmsis_dap.prefer_v1 is set),
 * so a header-framed v2 interface gets selected and then answers nothing at
 * all. Raw framing is what the standard hosts speak.
 *
 * How many bytes one transfer carries is up to the host: it asks
 * DAP_Info(ID_DAP_INFO_PACKET_SIZE) and then never sends more than that. That
 * answer is DAP_PACKET_SIZE (see DAP_config.h), which is also the endpoint's
 * wMaxPacketSize, so exactly one USB packet is exactly one DAP command and the
 * ISR needs no reassembly -- just a copy out of USBFS_EP3_Buf before the next
 * packet lands on top of it. The #error below is what keeps that true if
 * somebody ever raises either number.
 */
#ifdef REIMU_DAP_V2

#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_dap_v2.h"
#include "usb_dap_native_runtime.h"
#include "DAP_config.h"
#include "DAP.h"
#include <string.h>

#if (DAP_PACKET_SIZE != DEF_USB_EP3_FS_SIZE)
#error "one bulk packet must be one DAP command: DAP_PACKET_SIZE has to equal the endpoint wMaxPacketSize"
#endif

#define V2_BARRIER()  __asm volatile ("" ::: "memory")

/* EP3 command slot. Written by USB_DAP_V2_OnEp3Out (ISR), consumed by
 * USB_DAP_V2_Service (main loop). */
static uint8_t           v2_rx[DAP_PACKET_SIZE];
static volatile uint16_t v2_rx_len;
static volatile uint8_t  v2_rx_ready;

/* EP4 reply staging. Kept separate from USBFS_EP4_Buf because a reply may be
 * built while the previous one is still on the bus, and the driver owns its
 * endpoint buffer until the IN interrupt says otherwise. */
static uint8_t           v2_tx[DAP_PACKET_SIZE];
static volatile uint16_t v2_tx_len;

static volatile uint32_t v2_dropped;
static volatile uint32_t v2_generation;
static volatile uint8_t  v2_reset_pending;

/* ---- EP3 OUT: receive one command, called from the USB ISR ---------------- */

void USB_DAP_V2_OnEp3Out(const uint8_t *buf, uint16_t len)
{
    /* CMSIS-DAP calls ID_DAP_TransferAbort out of band: it has to reach the SWD
     * loop that is running right now on the other interface instead of waiting
     * its turn. DAP_ProcessCommand() would answer ID_DAP_Invalid to it and no
     * host expects a reply, so the packet is dropped here, exactly as the v1
     * path drops it. */
    if (len != 0U && buf[0] == ID_DAP_TransferAbort)
    {
        DAP_TransferAbort = 1U;
        v2_dropped++;
        return;
    }
    if (v2_rx_ready)
    {
        /* The main loop has not consumed the previous command yet. Dropping is
         * the right answer: v2 is request/response, so a host has at most one
         * command in flight, and if it sent a second one it is either confused
         * or has already been given up on. */
        v2_dropped++;
        return;
    }
    if (len == 0U || len > (uint16_t)DAP_PACKET_SIZE)
    {
        v2_dropped++;
        return;
    }

    memcpy(v2_rx, buf, len);
    v2_rx_len = len;
    V2_BARRIER();
    v2_rx_ready = 1U;
}

void USB_DAP_V2_OnBusReset(void)
{
    /* Runs from USBFS_IRQHandler. Publish scalars only; USB_DAP_V2_Service()
     * wipes the buffers, the same split the v1 runtime adapter uses. */
    DAP_TransferAbort = 1U;
    v2_generation++;
    v2_reset_pending = 1U;
}

/* ---- EP4 IN: hand one reply to the driver ------------------------------- */

/* Deliberately not USBFS_Endp_DataUp(): that helper is shared verbatim with the
 * daplink target, which has no v2 interface, so the one thing only this image
 * needs is done here instead. The v1 EP2 path copies into USBFS_EP2_Buf by hand
 * for the same reason. */
static void v2_send(void)
{
    if (v2_tx_len == 0U || USBFS_Endp_Busy[DEF_UEP4])
    {
        return; /* nothing queued, or the previous reply is still in flight */
    }
    if (v2_reset_pending)
    {
        /* A bus reset rewinds the IN toggle and clears USBFS_Endp_Busy[], so
         * the endpoint is no longer the one the host is listening on. Service()
         * checks this too; making the function self-contained costs nothing. */
        return;
    }

    memcpy(USBFS_EP4_Buf, v2_tx, v2_tx_len);
    USBFSD->UEP4_TX_LEN = v2_tx_len;
    USBFSD->UEP4_TX_CTRL = (USBFSD->UEP4_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;
    USBFS_Endp_Busy[DEF_UEP4] = 1;
    v2_tx_len = 0U;
}

/* ---- main-loop service -------------------------------------------------- */

void USB_DAP_V2_Service(void)
{
    uint8_t  req[DAP_PACKET_SIZE];
    uint16_t len;
    uint32_t ret;
    uint32_t generation;

    if (v2_reset_pending)
    {
        uint32_t reset_generation = v2_generation;

        /* OnEp3Out refuses new packets while this flag is set, so the scalar
         * state can be cleared without racing the ISR. The bytes need no
         * wiping: v2_rx_len makes whatever is left over unreachable. */
        v2_rx_len = 0U;
        v2_rx_ready = 0U;
        v2_tx_len = 0U;

        if (reset_generation == v2_generation)
        {
            v2_reset_pending = 0U;
        }
        return;
    }

    if (!v2_rx_ready)
    {
        v2_send();
        return;
    }

    len = v2_rx_len;
    memcpy(req, v2_rx, len);
    /* Keep ready set while the request is being copied so the ISR cannot
     * replace it, then publish the empty slot in one go. */
    V2_BARRIER();
    v2_rx_len = 0U;
    v2_rx_ready = 0U;

    generation = v2_generation;
    DAP_Activity_Note(req, len);
    ret = DAP_ExecuteCommand(req, v2_tx);
    len = (uint16_t)(ret & 0xFFFFU);
    if (len > (uint16_t)DAP_PACKET_SIZE)
    {
        /* DAP_PACKET_SIZE is what DAP_Info(0x04) advertises, so a longer answer
         * cannot be framed. The v1 path applies the same clamp. */
        len = (uint16_t)DAP_PACKET_SIZE;
    }

    if (generation != v2_generation)
    {
        /* A bus reset landed while the SWD access was running. The host is gone
         * and has re-enumerated; do not answer on the new session. */
        v2_dropped++;
        return;
    }

    v2_tx_len = len;
    v2_send();
}

uint32_t USB_DAP_V2_GetDroppedPackets(void)
{
    return v2_dropped;
}

#endif /* REIMU_DAP_V2 */
