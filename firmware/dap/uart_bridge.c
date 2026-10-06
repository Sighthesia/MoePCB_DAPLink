/* uart_bridge.c - USART1 <-> CDC-ACM byte bridge
 *
 * See uart_bridge.h for the netlist evidence behind the pin choice.
 *
 * Ownership split, the same one the rest of this firmware uses:
 *   USART1_IRQHandler   is the only writer of the RX ring and the only reader of
 *                       the TX ring, and it never blocks;
 *   UART_Bridge_Service is the only reader of the RX ring and the only writer of
 *                       the TX ring.
 * So each ring has exactly one producer and one consumer, neither re-entrant,
 * and no critical section is needed. The 16-bit head/tail indices are read into
 * locals and published with a single write, so the worst case is a stale
 * counter read and never a half-written buffer.
 *
 * Nothing here waits on anything. Every loop below runs until one of its three
 * conditions fails -- no room, no data, or nothing accepted -- and returns.
 */
#ifdef REIMU_CDC_VCP

#include "ch32v20x.h"
#include "usb_cdc_acm.h"
#include "uart_bridge.h"
#ifdef REIMU_CDC_DIAG
#include "vcp_diag.h"
#endif
#ifdef REIMU_CDC_PUSH_TEST
#include "vcp_push_test.h"
#endif
#ifdef REIMU_CDC_TXE_PROBE
#include "vcp_txe_probe.h"

/* Counters for dap/vcp_txe_probe.c. Plain uint32_t, written only from the ISR and
 * read only from the main loop. That is a deliberate exception to the
 * single-producer rule the rings follow: these are diagnostics, and a torn read
 * costs one odd number in a report rather than a corrupted byte stream. The ring
 * itself keeps the strict discipline. */
static volatile uint32_t probe_isr_count;
static volatile uint32_t probe_drained;
static volatile uint32_t probe_err_returns;
#endif
#include <string.h>

#define BARRIER()  __asm volatile ("" ::: "memory")

/* 512 bytes each. Larger than the CDC rings so the UART side can absorb a full
 * USB packet plus a UART frame while the main loop is inside a SWD transfer,
 * which at 100 kHz can hold the loop for tens of microseconds. */
#define BRIDGE_RING_SIZE  512U
#define BRIDGE_RING_MASK  (BRIDGE_RING_SIZE - 1U)

/* Chunk size for the copy through a stack block. One full-speed packet. */
#define BRIDGE_CHUNK      64U

/* ---- target -> host ------------------------------------------------------ */

/* Producer: USART1_IRQHandler. Consumer: UART_Bridge_Service. */
static uint8_t           rx_ring[BRIDGE_RING_SIZE];
static volatile uint16_t rx_head;
static volatile uint16_t rx_tail;

/* ---- host -> target ------------------------------------------------------ */

/* Producer: UART_Bridge_Service. Consumer: USART1_IRQHandler (TXE). */
static uint8_t           tx_ring[BRIDGE_RING_SIZE];
static volatile uint16_t tx_head;
static volatile uint16_t tx_tail;

static volatile uint32_t rx_overrun;  /* byte arrived with no room left    */
static volatile uint32_t tx_starved;  /* pass ended with bytes still here  */

/* Line coding the USART is actually running with. Kept separate from the CDC
 * layer's copy so a change is only announced to the rest of the system after
 * the USART has really been reconfigured. */
static CDC_LINE_CODING   active_coding = {
    115200UL, 0U, 0U, 8U
};

/* ======================================================================== */

static void uart_apply_coding(const CDC_LINE_CODING *cfg)
{
    USART_InitTypeDef init;

    /* Everything the host can ask for that this USART cannot do is rejected
     * here, BEFORE USART_DeInit(). Deinitialising first and bailing out
     * afterwards would leave TE/RE off and CTLR1 at zero: a silent port that
     * looks configured to the terminal. Failing early keeps the previous,
     * working settings in place instead. */
    if (cfg->bDataBits != 8U)
    {
        return; /* only 8-bit frames; 16 would need the hardware's 9th bit and
                 * a 9-bit frame has no meaning on a 100R header pair */
    }

    USART_StructInit(&init);
    init.USART_BaudRate            = cfg->dwDTERate;
    init.USART_HardwareFlowControl = 0U; /* no CTS/RTS wire exists on H1 */
    init.USART_WordLength          = USART_WordLength_8b;

    switch (cfg->bCharFormat)
    {
        case 0U: init.USART_StopBits = USART_StopBits_1; break;
        case 1U: init.USART_StopBits = USART_StopBits_1_5; break;
        case 2U: init.USART_StopBits = USART_StopBits_2; break;
        default: return;
    }

    switch (cfg->bParityType)
    {
        case 0U: init.USART_Parity = USART_Parity_No; break;
        case 1U: init.USART_Parity = USART_Parity_Odd; break;
        case 2U: init.USART_Parity = USART_Parity_Even; break;
        default: return; /* mark and space have no encoding in this USART */
    }

    init.USART_Mode = USART_Mode_Tx | USART_Mode_Rx;

    USART_DeInit(USART1);
    USART_Init(USART1, &init);
    /* USART_DeInit() is a whole-peripheral reset -- an RCC reset pulse, not a
     * register write -- so it clears CTLR1 and with it RXNEIE. Re-arm receive
     * every time, or the bridge goes permanently deaf the first time the host
     * changes the baud rate. This is the only place receive is enabled, so the
     * init path cannot forget it either. */
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
    active_coding = *cfg;
}

/* ======================================================================== */

void UART_Bridge_Init(void)
{
    GPIO_InitTypeDef gpio;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);
    /* AFIO is deliberately NOT enabled or written here. PA9/PA10 are USART1's
     * default mapping, which needs no remap, and the SDK's GPIO_PinRemapConfig()
     * is not safe to call in this firmware: its PCFR1 path executes
     * `tmpreg |= ~DBGAFR_SWJCFG_MASK`, which ORs garbage into every AFIO bit
     * outside the SWJ mask before writing the register back. Those are the bits
     * this probe's SWD path depends on, and the archive shows a previous AFIO
     * change was already hard to attribute. Leave the reset state alone.
     * (DAP_config.h enables the AFIO *clock* for the SWD pins regardless; this
     * comment is about not writing the registers.) */

    /* PA9 = USART1_TX: alternate function push-pull, 50 MHz. PA10 =
     * USART1_RX: floating input.
     *
     * Neither is a reset default -- both come up as 0x0, a high-Z analog
     * input, and it is these two calls that turn the pair into a UART. That
     * matters more than it looks: a pin left high-Z reads near 0 V on a
     * DC-coupled scope, which is indistinguishable from a transmitter that is
     * enabled but stuck. (An earlier version of this comment claimed 0x8 was
     * the resulting nibble; GPIO_Init() actually ORs the speed enum into MODE
     * and writes 0x0B. See dap/vcp_diag.c.) */
    gpio.GPIO_Pin   = GPIO_Pin_9;
    gpio.GPIO_Mode  = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &gpio);

    gpio.GPIO_Pin  = GPIO_Pin_10;
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &gpio);

    uart_apply_coding(&active_coding);
    /* Receive is armed inside uart_apply_coding(); TXE stays off until there is
     * something to send, because enabling it here would make the interrupt fire
     * on every main-loop pass for the life of the firmware. */
    NVIC_EnableIRQ(USART1_IRQn);
    USART_Cmd(USART1, ENABLE);
}

/* ---- interrupt ---------------------------------------------------------- */

void USART1_IRQHandler(void)
{
    uint32_t stat;

    stat = USART1->STATR;

#ifdef REIMU_CDC_TXE_PROBE
    probe_isr_count++;
#endif

    /* ORE/FE/NE/PE latch in STAT and clear on a DAT read followed by a STAT
     * read. This has to precede the RXNE branch: leaving an error latched
     * keeps the interrupt asserted and RXNE would never be serviced again.
     *
     * Note this returns without touching TXE. With PA9 soldered to PA10 the
     * probe hears itself, so a framing/overrun/noise error is the steady state
     * rather than an exception -- and each of these returns is a TX ring byte
     * that will not be handed to DATAR on this pass. Whether that is what is
     * actually starving the ring is exactly what REIMU_CDC_TXE_PROBE measures;
     * until it does, this comment records a mechanism and not a verdict. */
    if ((stat & (USART_STATR_ORE | USART_STATR_FE | USART_STATR_NE | USART_STATR_PE)) != 0U)
    {
        (void)USART1->DATAR;

        /* Clear them with the SDK's own write -- the form the SDK uses in
         * USART_ClearITPendingBit (STATR = ~itmask). Reading DATAR and then
         * STATR was used before, but with PA9 soldered to PA10 the RX path
         * hears its own transmit errors, and the error bits re-latched every
         * entry; that kept every ISR entry in this branch and STARVING the TXE
         * branch of its onlychance to run. TXE IE stays enabled and TXE stays
         * set, so the CPU looped: enter ISR -> error branch returns -> TXE
         * asserts again -> enter ISR -> ... -- main loop starved, no bytes.
         * Adding the write clears the latch so the next entry can take the
         * TXE branch. (This is a mechanism hypothesis; REIMU_CDC_TXEFIX turns
         * on the corrected clear and shows it on real hardware.) */
        USART1->STATR = (uint16_t)~(USART_STATR_ORE | USART_STATR_FE |
                                    USART_STATR_NE | USART_STATR_PE);
#ifdef REIMU_CDC_TXE_PROBE
        probe_err_returns++;
#endif
#ifndef REIMU_CDC_TXEFIX_FALLTHROUGH
        return;
#endif
    }

    if ((stat & USART_STATR_RXNE) != 0U)
    {
        uint8_t  byte = (uint8_t)USART1->DATAR;
        uint16_t head = rx_head;
        uint16_t room = (uint16_t)(BRIDGE_RING_SIZE - 1U
                                   - ((head - rx_tail) & BRIDGE_RING_MASK));

        if (room != 0U)
        {
            rx_ring[head] = byte;
            BARRIER();
            rx_head = (uint16_t)((head + 1U) & BRIDGE_RING_MASK);
        }
        else
        {
            rx_overrun++;
        }
    }

    if ((stat & USART_STATR_TXE) != 0U)
    {
        uint16_t tail = tx_tail;

        if (tail != tx_head)
        {
            USART1->DATAR = tx_ring[tail];
            BARRIER();
            tx_tail = (uint16_t)((tail + 1U) & BRIDGE_RING_MASK);
#ifdef REIMU_CDC_TXE_PROBE
            probe_drained++;
#endif
        }
        else
        {
            USART_ITConfig(USART1, USART_IT_TXE, DISABLE);
        }
    }
}

#ifdef REIMU_CDC_TXE_PROBE
void Bridge_Probe_Counters(uint32_t *isr_count, uint32_t *drained,
                          uint32_t *err_returns, uint16_t *head, uint16_t *tail)
{
    *isr_count   = probe_isr_count;
    *drained     = probe_drained;
    *err_returns = probe_err_returns;
    *head        = tx_head;
    *tail        = tx_tail;
}

void Bridge_Probe_Push(uint8_t byte)
{
    uint16_t head = tx_head;

    if ((uint16_t)(BRIDGE_RING_SIZE - 1U
                   - ((head - tx_tail) & BRIDGE_RING_MASK)) != 0U)
    {
        tx_ring[head] = byte;
        BARRIER();
        tx_head = (uint16_t)((head + 1U) & BRIDGE_RING_MASK);
    }
}
#endif

/* ---- main loop ---------------------------------------------------------- */

/* host -> USART1. Moves whatever the CDC layer has buffered into the TX ring,
 * then arms TXE if any is now waiting. */
static void bridge_pump_to_target(void)
{
    uint8_t  block[BRIDGE_CHUNK];

    for (;;)
    {
        uint16_t head = tx_head;
        uint16_t room = (uint16_t)(BRIDGE_RING_SIZE - 1U
                                   - ((head - tx_tail) & BRIDGE_RING_MASK));
        uint16_t got;
        uint16_t first;

        if (room == 0U)
        {
            break;
        }
        got = USB_CDC_RxTake(block, (room < (uint16_t)sizeof(block)) ? room
                                                                   : (uint16_t)sizeof(block));
        if (got == 0U)
        {
            break;
        }

        /* One slot is kept free so head == tail never reads as "full". The
         * write may wrap, hence the two-part copy. */
        first = (uint16_t)(BRIDGE_RING_SIZE - head);
        if (first > got)
        {
            first = got;
        }
        memcpy(&tx_ring[head], block, first);
        if (got > first)
        {
            memcpy(&tx_ring[0], &block[first], (size_t)(got - first));
        }
        BARRIER();
        tx_head = (uint16_t)((head + got) & BRIDGE_RING_MASK);
    }

    if (((USART1->CTLR1 & USART_CTLR1_TXEIE) == 0U)
        && ((tx_head - tx_tail) & BRIDGE_RING_MASK) != 0U)
    {
        USART_ITConfig(USART1, USART_IT_TXE, ENABLE);
    }
}

/* USART1 -> host. Pushes the RX ring at the CDC layer as fast as EP6 will
 * take it; anything left stays queued for the next pass. */
static void bridge_pump_to_host(void)
{
    for (;;)
    {
        uint16_t tail  = rx_tail;
        uint16_t avail;
        uint16_t first;
        uint16_t taken;

        BARRIER();
        avail = (uint16_t)((rx_head - tail) & BRIDGE_RING_MASK);
        if (avail == 0U)
        {
            break;
        }

        /* Clamp to one chunk: USB_CDC_PushTx() takes a plain contiguous buffer,
         * so passing it a wrapped ring needs the split below anyway. */
        first = (uint16_t)(BRIDGE_RING_SIZE - tail);
        if (first > (uint16_t)BRIDGE_CHUNK)
        {
            first = (uint16_t)BRIDGE_CHUNK;
        }
        if (first > avail)
        {
            first = avail;
        }

        taken = USB_CDC_PushTx(&rx_ring[tail], first);
        BARRIER();
        rx_tail = (uint16_t)((tail + taken) & BRIDGE_RING_MASK);

        if (taken < first)
        {
            /* EP6 accepted nothing this pass. Stop immediately: retrying would
             * spin on a host that is not draining, which is exactly the stall
             * this whole layer exists to avoid. */
            break;
        }
    }

    if (((rx_head - rx_tail) & BRIDGE_RING_MASK) != 0U)
    {
        tx_starved++;
    }
}

/* True when nothing of ours is still heading for the header: the TX ring is
 * empty, so the last byte has been handed to the USART's shift register. */
static uint8_t bridge_tx_idle(void)
{
    BARRIER();
    return (uint8_t)(tx_head == tx_tail);
}

void UART_Bridge_Service(void)
{
    CDC_LINE_CODING want;

#if defined(REIMU_CDC_DIAG)
    /* The self-report image touches neither the rings nor the UART: it only reads
     * registers and briefly drives PA9 as a GPIO to see whether PA10 follows. */
    VCP_Diag_Run();
    return;
#elif defined(REIMU_CDC_PUSH_TEST)
    /* Pushes on a timer instead of in answer to a host write. Everything else --
     * the ring, the endpoint, USB_CDC_Service() -- is the ordinary path, so this
     * image is the one variable that separates "pushing works" from "echoing
     * works". */
    VCP_Push_Test_Run();
    return;
#elif defined(REIMU_CDC_TXE_PROBE)
    /* Keeps the TX ring fed and reports whether the interrupt is draining it.
     * Needs nothing attached to PA9: every number is firmware's own count. */
    VCP_Txe_Probe_Run();
    return;
#elif defined(REIMU_CDC_BYPASS_UART) || defined(REIMU_CDC_UART_SELFTEST)
    /* Both bisection images share one rule: whatever reaches the host came out
     * of the USART1 pin pair, never out of the host's own write. That is what
     * makes them worth running -- the CDC side has already been shown to work,
     * so anything the host sees came through PA9 and PA10 and the wire. */
#if defined(REIMU_CDC_UART_SELFTEST)
    /* Transmit a repeating marker and forward every received byte. This needs no
     * oscilloscope: if the pin pair carries anything at all, the marker comes
     * back out of the host's read. Silence then means USART1 or the wire, and
     * the two are still not separated -- but the port is known to work, so the
     * search has collapsed to three things. */
    static const uint8_t marker[16] = {
        0xA5, 0x5A, 0xC3, 0x3C, 0x69, 0x96, 0x5A, 0xA5,
        0xC3, 0x3C, 0x69, 0x96, 0xA5, 0x5A, 0xC3, 0x3C,
    };
    static uint16_t phase;
    uint16_t room;

    for (;;)
    {
        room = (uint16_t)(BRIDGE_RING_SIZE - 1U
                          - ((tx_head - tx_tail) & BRIDGE_RING_MASK));
        if (room == 0U)
        {
            break;
        }
        tx_ring[tx_head] = marker[phase];
        phase = (uint16_t)((phase + 1U) & 0x0FU);
        BARRIER();
        tx_head = (uint16_t)((tx_head + 1U) & BRIDGE_RING_MASK);
    }
    if ((USART1->CTLR1 & USART_CTLR1_TXEIE) == 0U)
    {
        USART_ITConfig(USART1, USART_IT_TXE, ENABLE);
    }
    bridge_pump_to_host();
    return;
#else
    /* Bisection image only -- never in the shipping vcp target.
     *
     * This is the half of the bridge that has nothing to do with the MCU's UART
     * pins: it takes what the host wrote and hands it straight back, without ever
     * touching USART1. A pass proves the whole CDC side -- SET_LINE_CODING, EP5
     * OUT, the class-layer RX ring, EP6 IN, the TX ring, the host's read -- and
     * therefore localises any silence to the USART1 half: the peripheral, the
     * GPIO configuration, the pin mux, or the wiring.
     *
     * A fail points the other way, at the CDC layer, and makes the UART
     * irrelevant. Either way one flash splits a nine-stage path in half.
     *
     * Same rationale as the usb-dap-debug-* bisection images, and the same
     * caution: the result says nothing about the other half. */
    static uint8_t  bypass[64];
    uint16_t        got;
    uint16_t        sent;

    got = USB_CDC_RxTake(bypass, sizeof(bypass));
    sent = USB_CDC_PushTx(bypass, got);
    (void)sent;
    return;
#endif /* REIMU_CDC_UART_SELFTEST */
#else
    /* A coding change re-initialises the USART, which truncates whatever frame
     * is in the shift register. So it is only applied in a gap in the outgoing
     * stream -- and for the same reason the change is not *taken* until it can
     * be applied: consuming it and then deferring would lose it, because the
     * flag is cleared on take. Waiting for the USB side to drain instead would
     * be the wrong gate entirely; those bytes have their own framing and do not
     * care what the header's baud rate becomes.
     *
     * If the host keeps typing faster than the bridge drains, the change simply
     * applies on the first quiet pass. */
    if (bridge_tx_idle() && USB_CDC_TakeLineCodingChange(&want))
    {
        uart_apply_coding(&want);
    }

    bridge_pump_to_target();
    bridge_pump_to_host();
#endif
}

uint32_t UART_Bridge_GetRxOverrun(void)
{
    return rx_overrun;
}

uint32_t UART_Bridge_GetTxDropped(void)
{
    return tx_starved;
}

#endif /* REIMU_CDC_VCP */
