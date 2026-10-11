/* usb_cdc_acm.c - USB CDC-ACM (virtual serial port) class layer
 *
 * See usb_cdc_acm.h for the interface/endpoint budget and for why this follows
 * the SDK's SimulateCDC-HID example rather than CherryDAP's UART transport.
 *
 * Structure, following usb_dap_v2.c next door:
 *   - the interrupt handler only ever calls OnEp5Out() and OnBusReset(), and
 *     OnEp5Out() only copies into a ring and bumps a head index;
 *   - everything that touches endpoint hardware (arming EP6, building the EP7
 *     notification) happens in Service() from the main loop, which is also the
 *     only place the bridge runs, so no ring is ever read and written
 *     concurrently.
 *
 * The EP0 class-request hooks are called from inside USBFS_IRQHandler_C and
 * therefore also run in interrupt context. They only touch scalars and a
 * seven-byte struct, so nothing there can block.
 */
#ifdef REIMU_CDC_VCP

#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_desc.h"
#include "usb_cdc_acm.h"
#include <string.h>

#if (DEF_USB_EP5_FS_SIZE != DEF_USB_EP6_FS_SIZE)
#error "the CDC data pair must present the same wMaxPacketSize on both directions"
#endif

/* Ring depth. 512 bytes is 16 full-speed packets: enough that a burst from the
 * host or from the target survives a trip through the main loop without
 * wrapping, small enough that two of them plus the 2 kB stack and the existing
 * 1.25 kB of USB buffers stay comfortably inside the 32 KiB Link.ld window that
 * UEPn_DMA's 16-bit decode requires. */
#define USB_CDC_RING_SIZE  512U
#define USB_CDC_RING_MASK  (USB_CDC_RING_SIZE - 1U)

#define BARRIER()  __asm volatile ("" ::: "memory")

/* ---- host -> bridge (EP5 OUT) -------------------------------------------- */

/* Written only by USB_CDC_OnEp5Out(), i.e. from the USB interrupt. Read only
 * by USB_CDC_RxTake(), i.e. from the main loop. */
static uint8_t           cdc_rx[USB_CDC_RING_SIZE];
static volatile uint16_t cdc_rx_head;
static volatile uint16_t cdc_rx_tail;

/* ---- bridge -> host (EP6 IN) --------------------------------------------- */

/* Both ends are the main loop: USB_CDC_PushTx() appends, USB_CDC_Service()
 * drains into the endpoint buffer. */
static uint8_t           cdc_tx[USB_CDC_RING_SIZE];
static uint16_t          cdc_tx_head;
static uint16_t          cdc_tx_tail;

/* ---- modem / line coding state ------------------------------------------- */

static CDC_LINE_CODING   cdc_line_coding = {
    115200UL,  /* dwDTERate */
    0U,         /* bCharFormat: 1 stop bit */
    0U,         /* bParityType: none */
    8U,         /* bDataBits */
};
static volatile uint32_t cdc_line_coding_generation;

static volatile uint8_t  cdc_dtr;
static volatile uint8_t  cdc_rts;

/* ---- bus reset bookkeeping ----------------------------------------------- */

/* Same split usb_dap_v2.c uses: the interrupt publishes a generation counter,
 * the main loop notices the mismatch and re-arms itself. The alternative --
 * having the interrupt clear the rings -- would race the drain in Service(). */
static volatile uint32_t cdc_generation;
static volatile uint8_t  cdc_reset_pending;

static uint32_t          cdc_dropped;   /* EP5 bytes refused, ring was full  */

/* ---- in-flight IN transfers -------------------------------------------------
 *
 * A bulk IN to a host that has not opened the port is NAKed forever and never
 * completes, so USBFS_Endp_Busy[] must not be taken as proof that the host saw
 * anything. The tail of the TX ring therefore moves only on a real completion
 * (USB_CDC_OnEp6In, from the IN interrupt), and a transfer still armed after
 * CDC_IN_RETRY_PASSES service calls is re-staged from the same head bytes.
 *
 * Without this the port wedges permanently the first time the bridge has
 * something to say while no host is listening -- which is the normal state
 * between "probe powered" and "terminal opened". It is also what made the two
 * push-on-its-own bisection images look dead while the write-echo one worked.
 */
#define CDC_IN_RETRY_PASSES  64U   /* main-loop passes; each is microseconds */

static volatile uint16_t ep6_inflight;   /* bytes sitting in EP6 awaiting ACK */
static uint32_t          ep6_waits;
static volatile uint16_t ep7_inflight;
static uint32_t          ep7_waits;

/* ---- EP7 notification ---------------------------------------------------- */

static uint8_t  cdc_notify_pending;
static uint8_t  cdc_notify_buf[CDC_NOTIFY_PACKET_SIZE];

/* ======================================================================== */
/* application side                                                         */
/* ======================================================================== */

uint16_t USB_CDC_PushTx(const uint8_t *buf, uint16_t len)
{
    uint16_t used;
    uint16_t room;
    uint16_t first;

    if (len == 0U)
    {
        return 0U;
    }

    /* One slot is kept free so head == tail can never mean "full". */
    used = (uint16_t)((cdc_tx_head - cdc_tx_tail) & USB_CDC_RING_MASK);
    room = (uint16_t)(USB_CDC_RING_SIZE - 1U - used);
    if (len > room)
    {
        len = room;
    }
    if (len == 0U)
    {
        return 0U; /* caller retries on the next pass; never blocks here */
    }

    first = (uint16_t)(USB_CDC_RING_SIZE - cdc_tx_head);
    if (first > len)
    {
        first = len;
    }
    memcpy(&cdc_tx[cdc_tx_head], buf, first);
    if (len > first)
    {
        memcpy(&cdc_tx[0], &buf[first], (size_t)(len - first));
    }
    cdc_tx_head = (uint16_t)((cdc_tx_head + len) & USB_CDC_RING_MASK);
    return len;
}

uint16_t USB_CDC_RxTake(uint8_t *buf, uint16_t max_len)
{
    uint16_t avail;
    uint16_t first;

    if (buf == NULL || max_len == 0U)
    {
        return 0U;
    }

    BARRIER();
    avail = (uint16_t)((cdc_rx_head - cdc_rx_tail) & USB_CDC_RING_MASK);
    if (avail == 0U)
    {
        return 0U;
    }
    if (avail > max_len)
    {
        avail = max_len;
    }

    first = (uint16_t)(USB_CDC_RING_SIZE - cdc_rx_tail);
    if (first > avail)
    {
        first = avail;
    }
    memcpy(buf, &cdc_rx[cdc_rx_tail], first);
    if (avail > first)
    {
        memcpy(&buf[first], &cdc_rx[0], (size_t)(avail - first));
    }
    cdc_rx_tail = (uint16_t)((cdc_rx_tail + avail) & USB_CDC_RING_MASK);
    return avail;
}

uint8_t USB_CDC_IsTxDrained(void)
{
    BARRIER();
    return (uint8_t)((cdc_tx_head == cdc_tx_tail) && (USBFS_Endp_Busy[DEF_UEP6] == 0U));
}

uint8_t USB_CDC_GetDtr(void)
{
    return cdc_dtr;
}

uint8_t USB_CDC_GetRts(void)
{
    return cdc_rts;
}

void USB_CDC_GetLineCoding(CDC_LINE_CODING *cfg)
{
    if (cfg != NULL)
    {
        uint32_t generation;
        while (!USB_CDC_GetLineCodingSnapshot(cfg, &generation))
        {
        }
    }
}

/* ISR writer / main-loop seqlock snapshot. */
uint8_t USB_CDC_GetLineCodingSnapshot(CDC_LINE_CODING *cfg,
                                      uint32_t *generation)
{
    uint32_t before;
    uint32_t after;

    if (cfg == NULL || generation == NULL)
    {
        return 0U;
    }
    do
    {
        before = cdc_line_coding_generation;
        if ((before & 1U) != 0U)
        {
            continue;
        }
        BARRIER();
        *cfg = cdc_line_coding;
        BARRIER();
        after = cdc_line_coding_generation;
    }
    while (!USB_CDC_LineCodingGenerationStable(before, after));
    *generation = after;
    return 1U;
}

/* ======================================================================== */
/* interrupt-context hooks                                                  */
/* ======================================================================== */

void USB_CDC_OnEp5Out(const uint8_t *buf, uint16_t len)
{
    uint16_t head = cdc_rx_head;
    uint16_t used;
    uint16_t room;
    uint16_t first;

    if (len == 0U)
    {
        return;
    }

    used = (uint16_t)((head - cdc_rx_tail) & USB_CDC_RING_MASK);
    room = (uint16_t)(USB_CDC_RING_SIZE - 1U - used);

    /* Overflow policy: keep the oldest bytes, drop the newest, count them. A
     * terminal is the only thing feeding this ring, and it retransmits nothing;
     * discarding the tail of a burst loses the characters after the burst while
     * preserving what was already typed, which is the more useful failure. */
    if (len > room)
    {
        cdc_dropped += (uint32_t)(len - room);
        len = room;
    }
    if (len == 0U)
    {
        return;
    }

    first = (uint16_t)(USB_CDC_RING_SIZE - head);
    if (first > len)
    {
        first = len;
    }
    memcpy(&cdc_rx[head], buf, first);
    if (len > first)
    {
        memcpy(&cdc_rx[0], &buf[first], (size_t)(len - first));
    }
    BARRIER();
    cdc_rx_head = (uint16_t)((head + len) & USB_CDC_RING_MASK);
}

uint16_t USB_CDC_OnSetupClass(uint8_t *reply, uint16_t max_len)
{
    switch (USBFS_SetupReqCode)
    {
        case CDC_GET_LINE_CODING:
        {
            CDC_LINE_CODING coding;
            uint32_t generation;

            if (max_len < CDC_LINE_CODING_SIZE)
            {
                return CDC_SETUP_STALL;
            }
            while (!USB_CDC_GetLineCodingSnapshot(&coding, &generation))
            {
            }
            reply[0] = (uint8_t)(coding.dwDTERate);
            reply[1] = (uint8_t)(coding.dwDTERate >> 8);
            reply[2] = (uint8_t)(coding.dwDTERate >> 16);
            reply[3] = (uint8_t)(coding.dwDTERate >> 24);
            reply[4] = coding.bCharFormat;
            reply[5] = coding.bParityType;
            reply[6] = coding.bDataBits;
            return CDC_LINE_CODING_SIZE;
        }

        case CDC_SET_LINE_CODING:
            /* The seven payload bytes arrive in the OUT data stage, not here. */
            return 0U;

        case CDC_SET_CONTROL_LINE_STATE:
            cdc_dtr = (uint8_t)((USBFS_SetupReqValue & CDC_CONTROL_DTR) ? 1U : 0U);
            cdc_rts = (uint8_t)((USBFS_SetupReqValue & CDC_CONTROL_RTS) ? 1U : 0U);
            /* The host asked to be told, and every terminal does this the
             * moment the port is opened. Republish so a program waiting on
             * DTR before sending its first command unblocks. */
            cdc_notify_pending = 1U;
            return 0U;

        case CDC_SEND_BREAK:
            /* Accepted and ignored: this bridge has no half-duplex direction
             * to hold in reset. STALLing would make hosts that probe for
             * break support report the port as broken. */
            return 0U;

        default:
            break;
    }

    return CDC_SETUP_STALL;
}

void USB_CDC_OnSetupOutData(void)
{
    CDC_LINE_CODING cfg;

    if (USBFS_SetupReqCode != CDC_SET_LINE_CODING)
    {
        return;
    }

    cfg.dwDTERate = (uint32_t)USBFS_EP0_Buf[0]
                  | ((uint32_t)USBFS_EP0_Buf[1] << 8)
                  | ((uint32_t)USBFS_EP0_Buf[2] << 16)
                  | ((uint32_t)USBFS_EP0_Buf[3] << 24);
    cfg.bCharFormat = USBFS_EP0_Buf[4];
    cfg.bParityType = USBFS_EP0_Buf[5];
    cfg.bDataBits   = USBFS_EP0_Buf[6];

    /* This hook runs after the EP0 OUT data stage was accepted, so it cannot
     * reliably retroactively STALL the control transfer. Reject unsupported
     * coding by preserving the previous accepted/active value; GET_LINE_CODING
     * continues to report that value. */
    if (!USB_CDC_LineCodingSupported(&cfg))
    {
        return;
    }

    cdc_line_coding_generation++;
    BARRIER();
    cdc_line_coding = cfg;
    BARRIER();
    cdc_line_coding_generation++;
}

void USB_CDC_OnBusReset(void)
{
    cdc_generation++;
    cdc_reset_pending = 1U;
    /* The modem lines are gone with the session that asserted them; leaving the
     * flags set would make the reconnected host look permanently attached. */
    cdc_dtr = 0U;
    cdc_rts = 0U;
}

/* ======================================================================== */
/* main-loop service                                                        */
/* ======================================================================== */

static void cdc_build_notify(void)
{
    /* SERIAL_STATE, PSTN1200 table 13. Data byte 0 is the modem status
     * register, byte 1 the line status register; both are 16550 layouts. This
     * device has no 16550 behind it: DCD/DSR echo the host's DTR/RTS (the
     * standard loopback-modem convention, "carrier present while attached"),
     * all error bits stay zero, and TXEMPTY reflects "everything queued has
     * been handed over". RTS was previously echoed at bit 6, which is the
     * OverRun error flag -- a permanently raised error to any host that
     * actually reads SERIAL_STATE, e.g. a programmer tool. */
    cdc_notify_buf[0] = 0x00U;                              /* bmRequestType, from device */
    cdc_notify_buf[1] = CDC_SERIAL_STATE_NOTIFY;
    cdc_notify_buf[2] = 0x00U;                              /* wValue  = 0 */
    cdc_notify_buf[3] = 0x00U;
    cdc_notify_buf[4] = (uint8_t)DEF_USB_CDC_IF_CONTROL;    /* wIndex  = control interface */
    cdc_notify_buf[5] = 0x00U;
    cdc_notify_buf[6] = (uint8_t)CDC_LINE_CODING_SIZE;      /* wLength = 2 ... */
    cdc_notify_buf[7] = 0x00U;                              /* ... of the 16550 pair */
    cdc_notify_buf[8] = (uint8_t)((cdc_dtr ? 0x01U : 0x00U)
                                | (cdc_rts ? 0x02U : 0x00U));
    cdc_notify_buf[9] = (uint8_t)(USB_CDC_IsTxDrained() ? 0x20U : 0x00U); /* TXEMPTY */
}

static void cdc_service_ep7(void)
{
    if (cdc_notify_pending == 0U)
    {
        return;
    }
    if (USBFS_Endp_Busy[DEF_UEP7])
    {
        /* Same wedge as EP6: re-stage rather than trust the busy flag. Losing a
         * notification costs nothing, but wedging the endpoint would mean the
         * port never announces a DTR change again. */
        if (++ep7_waits < CDC_IN_RETRY_PASSES)
        {
            return;
        }
    }
    ep7_waits = 0U;

    cdc_build_notify();
    memcpy(USBFS_EP7_Buf, cdc_notify_buf, CDC_NOTIFY_PACKET_SIZE);
    USBFSD->UEP7_TX_LEN = CDC_NOTIFY_PACKET_SIZE;
    USBFSD->UEP7_TX_CTRL = (USBFSD->UEP7_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;
    USBFS_Endp_Busy[DEF_UEP7] = 1U;
    /* cdc_notify_pending is deliberately NOT cleared here: it clears on
     * completion, in USB_CDC_OnEp7In, so a NAKed notification is retried. */
}

static void cdc_service_ep6(void)
{
    uint16_t avail;
    uint16_t first;
    uint16_t tail;

    if (USBFS_Endp_Busy[DEF_UEP6])
    {
        if (++ep6_waits < CDC_IN_RETRY_PASSES)
        {
            return; /* still within the retry window; the host may yet ACK */
        }
        /* Fall through and re-stage the same head bytes. */
    }
    ep6_waits = 0U;

    BARRIER();
    tail = cdc_tx_tail;
    avail = (uint16_t)((cdc_tx_head - tail) & USB_CDC_RING_MASK);
    if (avail == 0U)
    {
        return;
    }
    if (avail > (uint16_t)DEF_USB_EP6_FS_SIZE)
    {
        avail = (uint16_t)DEF_USB_EP6_FS_SIZE;
    }

    first = (uint16_t)(USB_CDC_RING_SIZE - tail);
    if (first > avail)
    {
        first = avail;
    }
    memcpy(USBFS_EP6_Buf, &cdc_tx[tail], first);
    if (avail > first)
    {
        memcpy(&USBFS_EP6_Buf[first], &cdc_tx[0], (size_t)(avail - first));
    }

    /* The tail deliberately stays where it is. Moving it here is what made a
     * NAKed transfer lose its bytes *and* wedge the endpoint; OnEp6In advances it
     * once the host has actually taken them. */
    ep6_inflight = avail;
    USBFSD->UEP6_TX_LEN = avail;
    USBFSD->UEP6_TX_CTRL = (USBFSD->UEP6_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;
    USBFS_Endp_Busy[DEF_UEP6] = 1U;
}

/* ---- IN completion, from the USB interrupt --------------------------------- */

void USB_CDC_OnEp6In(void)
{
    /* The host took the bytes: now the ring may release them. */
    BARRIER();
    cdc_tx_tail = (uint16_t)((cdc_tx_tail + ep6_inflight) & USB_CDC_RING_MASK);
    ep6_inflight = 0U;
    ep6_waits = 0U;
    USBFS_Endp_Busy[DEF_UEP6] = 0U;
}

void USB_CDC_OnEp7In(void)
{
    cdc_notify_pending = 0U;
    ep7_inflight = 0U;
    ep7_waits = 0U;
    USBFS_Endp_Busy[DEF_UEP7] = 0U;
}

void USB_CDC_Service(void)
{
    uint32_t reset_generation;

    if (cdc_reset_pending)
    {
        reset_generation = cdc_generation;

        /* OnEp5Out keeps appending while this runs, but the tail is what makes
         * the old bytes reachable, so moving it to head is enough -- no wiping
         * needed and no window where the ISR could write a half-cleared ring. */
        cdc_rx_tail = cdc_rx_head;
        cdc_tx_head = cdc_tx_tail;
        cdc_notify_pending = 0U;
        /* A bus reset means anything armed on EP6/EP7 was never delivered, so
         * the retry counters and the in-flight lengths have to go back to zero.
         * Leaving them would make the next pass re-stage from a stale count. */
        ep6_inflight = 0U;
        ep6_waits = 0U;
        ep7_inflight = 0U;
        ep7_waits = 0U;

        if (reset_generation == cdc_generation)
        {
            cdc_reset_pending = 0U;
        }
        return;
    }

    cdc_service_ep7();
    cdc_service_ep6();
}

uint32_t USB_CDC_GetDroppedBytes(void)
{
    return cdc_dropped;
}

#endif /* REIMU_CDC_VCP */
