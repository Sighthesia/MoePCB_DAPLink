/* vcp_txe_probe.c - is the TXE interrupt firing, and is it draining?
 *
 * The register readout (dap/vcp_diag.c) established that everything the software
 * can see about USART1 is correct:
 *
 *     PA9 cfg 0x0B   AF push-pull      PA10 cfg 0x04  floating input
 *     CTLR1 0x202C    UE | TE | RE | RXNEIE
 *     STATR 0x00C0    TXE set -- the transmitter is empty and ready
 *     BRR   0x41      ~115 kbaud
 *
 * and yet selftest, which unconditionally fills the TX ring with a marker and
 * arms TXE, produces no waveform on PA9 and no bytes at the host. So the drain
 * is the suspect. But "the drain is the suspect" is a hypothesis with two very
 * different faults hiding inside it, and the existing images cannot tell them
 * apart:
 *
 *   A. the interrupt never fires at all  -> NVIC, the vector slot, or the
 *      peripheral's interrupt enable;
 *   B. it fires and does not drain       -> USART1_IRQHandler's control flow.
 *
 * B has a specific candidate worth naming. The error branch reads DATAR and STATR
 * and then *returns*, skipping the TXE branch entirely. With PA9 soldered to PA10,
 * anything the probe transmits arrives straight back at its own receiver, so
 * framing/overrun/noise errors are the expected steady state rather than an
 * exceptional one -- and every one of those returns leaves the TX ring one byte
 * further from empty. That is a mechanism, not a measurement, so it is exactly
 * what this image exists to check.
 *
 * This image answers A and B in one report:
 *
 *   isr_count      how many times USART1_IRQHandler ran at all
 *   tx_head/tx_tail  the ring's own opinion about how much is still in it
 *   drained        how many bytes were actually written to DATAR
 *   err_returns    how many entries left through the error branch
 *
 * Read that:
 *   isr_count 0            -> A. The interrupt is not being delivered.
 *   isr_count > 0, drained 0, ring full   -> B via the error-return path.
 *   isr_count > 0, drained > 0            -> the drain works; look at the pin
 *                                             and the wire instead.
 *
 * PA9 needs nothing attached for this. Everything reported here is firmware's own
 * view of itself.
 *
 * REIMU_CDC_TXE_PROBE only. Nothing else links this file.
 */
#ifdef REIMU_CDC_TXE_PROBE

#include "ch32v20x.h"
#include "usb_cdc_acm.h"
#include "vcp_txe_probe.h"

/* Where the report lands on the host is fixed by tools/vcp_txe_read.py. */
#define TXE_HEAD0 0x54U
#define TXE_HEAD1 0x58U
#define TXE_HEAD2 0x45U
#define TXE_HEAD3 0x50U   /* "TXEP" */

/* Three bytes, deliberately: the payload is 13 fields (rep[4]..rep[16]) and
 * rep[] is 20 bytes, so 4 head + 13 payload + 3 tail is what the array actually
 * holds. A four-byte tail was written first and made the record 21 bytes, one
 * more than rep[] -- caught by tools/vcp_txe_read.py checking this layout
 * against the source before it opens the port. */
#define TXE_TAIL0 0x54U
#define TXE_TAIL1 0x58U
#define TXE_TAIL2 0x45U

/* Same marker selftest uses, so the wire carries a recognisable pattern if any
 * of it does get out. */
static const uint8_t marker[8] = {
    0xA5, 0x5A, 0xC3, 0x3C, 0x69, 0x96, 0x5A, 0xA5
};

static uint32_t passes;

static void build_report(uint8_t *rep, uint32_t isr_count, uint32_t drained,
                         uint32_t err_returns, uint16_t head, uint16_t tail)
{
    rep[0]  = TXE_HEAD0;
    rep[1]  = TXE_HEAD1;
    rep[2]  = TXE_HEAD2;
    rep[3]  = TXE_HEAD3;
    rep[4]  = (uint8_t)(head & 0xFFU);
    rep[5]  = (uint8_t)(head >> 8);
    rep[6]  = (uint8_t)(tail & 0xFFU);
    rep[7]  = (uint8_t)(tail >> 8);
    rep[8]  = (uint8_t)(isr_count & 0xFFU);
    rep[9]  = (uint8_t)(isr_count >> 8);
    rep[10] = (uint8_t)(drained & 0xFFU);
    rep[11] = (uint8_t)(drained >> 8);
    rep[12] = (uint8_t)(err_returns & 0xFFU);
    rep[13] = (uint8_t)(err_returns >> 8);
    rep[14] = (uint8_t)(USART1->CTLR1 & 0xFFU);
    rep[15] = (uint8_t)((USART1->CTLR1 >> 8) & 0xFFU);
    rep[16] = (uint8_t)(USART1->STATR & 0xFFU);
    rep[17] = TXE_TAIL0;
    rep[18] = TXE_TAIL1;
    rep[19] = TXE_TAIL2;
}

void VCP_Txe_Probe_Run(void)
{
    /* 4 head + 13 payload (rep[4]..rep[16]) + 3 tail = 20 */
    uint8_t rep[20];
    uint32_t isr_count;
    uint32_t drained;
    uint32_t err_returns;
    uint16_t head, tail;
    static uint32_t prearm_passes;
    static uint8_t  armed;

#ifdef REIMU_CDC_TXE_HOST_TRIGGER
    /* Host-triggered control experiment. The ordinary probe used a timed
     * pre-arm window, but that still left a race between reset, enumeration and
     * the host opening ttyACM. Here the host first observes reports with TXEIE
     * clear, then writes TXE_TRIGGER_BYTE; only that write arms TXE. */
    if (!armed)
    {
        uint8_t trigger;

        if (USB_CDC_RxTake(&trigger, 1U) != 0U &&
            trigger == TXE_TRIGGER_BYTE)
        {
            /* Put one byte in the ring, but let the next main-loop pass arm the
             * interrupt. This leaves a reportable boundary between "received
             * trigger" and "TXE enabled". */
            Bridge_Probe_Push(marker[0]);
            armed = 1U;
        }

        if (!armed)
        {
            if (++prearm_passes < BRIDGE_PROBE_PASSES)
            {
                return;
            }
            prearm_passes = 0U;
            Bridge_Probe_Counters(&isr_count, &drained, &err_returns, &head, &tail);
            build_report(rep, isr_count, drained, err_returns, head, tail);
            (void)USB_CDC_PushTx(rep, sizeof(rep));
            return;
        }
    }
#endif

    /* Report BEFORE arming TXE, and keep doing it, so the host sees numbers from
     * a period in which the interrupt was known not to be running.
     *
     * The first version built and sent the report after arming instead, which
     * made the whole image unable to answer the question it was built for: if
     * enabling TXE wedges the CPU -- a live hypothesis, since TXE is the single
     * variable separating this image from the two that do report (push_test and
     * diagnd, 494 frames and 937 reports, neither ever arms TXE) -- then zero
     * bytes arrive and the silence would have been read as "USART1 is dead"
     * instead of "the probe wedged itself". A measurement that cannot survive its
     * own hypothesis is not a measurement.
     *
     * The second version sent the four control reports on four consecutive
     * passes, which is about 48 ms after reset (pass rate measured from
     * push_test: ~165000 passes/s). The host does not open the port until
     * seconds later, so EP6 had nobody draining it, all four were discarded, and
     * the image produced zero bytes for the same reason as before. Measured
     * 0 bytes with the corrected ordering in place, which is what sent me
     * looking at the timing rather than at the firmware.
     *
     * So the control phase is now rate-limited like every other report and runs
     * for BRIDGE_PROBE_PREARM_PASSES rather than BRIDGE_PROBE_PREARM_REPORTS --
     * long enough that it is still going when the host connects. */
    if (!armed)
    {
#ifndef REIMU_CDC_TXE_HOST_TRIGGER
        if (++prearm_passes >= BRIDGE_PROBE_PREARM_PASSES)
        {
            armed = 1U;
            return;
        }
        if ((prearm_passes % BRIDGE_PROBE_PASSES) != 0U)
        {
            return;
        }
        Bridge_Probe_Counters(&isr_count, &drained, &err_returns, &head, &tail);
        build_report(rep, isr_count, drained, err_returns, head, tail);
        (void)USB_CDC_PushTx(rep, sizeof(rep));
        return;
#endif
    }

    /* Now arm, and keep the report going. From here on every number in it is
     * post-arm. */
    Bridge_Probe_Counters(&isr_count, &drained, &err_returns, &head, &tail);

    /* Arm TXE only when the ring actually holds something, so the interrupt is
     * never left enabled against an empty ring.
     *
     * REIMU_CDC_TXE_NOARM compiles this out. It exists because "enables TXE and
     * then goes silent" has appeared on every txe_probe build while the two
     * never-arm images (push_test, diagnd) both report fine, and the association
     * is strong enough to investigate but not to conclude from: the arming could
     * be the cause, or a coincidence of a shared bug elsewhere. This build keeps
     * the identical report path and ISR instrumentation and removes only the
     * arming, so a 0-byte result here clears the arming of suspicion. */
#ifndef REIMU_CDC_TXE_NOARM
    if (((head - tail) & BRIDGE_PROBE_RING_MASK) != 0U)
    {
        if ((USART1->CTLR1 & USART_CTLR1_TXEIE) == 0U)
        {
            USART_ITConfig(USART1, USART_IT_TXE, ENABLE);
        }
    }
#endif

#ifndef REIMU_CDC_TXE_HOST_TRIGGER
    /* Timed probe only: refill to keep the interrupt under sustained load.
     * The host-triggered variant deliberately does not refill. It puts exactly
     * one byte in the ring, so a second report can answer whether one TXE event
     * drains one byte and disables TXEIE, without a concurrent producer making
     * head/tail snapshots ambiguous. */
    if (((head - tail) & BRIDGE_PROBE_RING_MASK) < BRIDGE_PROBE_RING_MASK)
    {
        uint8_t idx = (uint8_t)(drained & 0x07U);
        Bridge_Probe_Push(marker[idx]);
    }
#endif

    if (++passes < BRIDGE_PROBE_PASSES)
    {
        return;
    }
    passes = 0U;

    build_report(rep, isr_count, drained, err_returns, head, tail);
    (void)USB_CDC_PushTx(rep, sizeof(rep));
}

#endif /* REIMU_CDC_TXE_PROBE */
