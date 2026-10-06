/* vcp_diag.c - one-shot USB CDC diagnostic report for the serial bridge
 *
 * Why this exists
 * ---------------
 * The bisection narrowed the failure to the USART1 half: the bypass image echoes
 * 9/10, so the CDC side is sound, while the image that only runs USART1 returns
 * nothing. That leaves four candidates and an oscilloscope would normally be the
 * next move -- pin mux, peripheral enable, transmit interrupt, or the wire.
 *
 * Every one of those leaves a different trace, and three of them leave a trace
 * the host can already read. So instead of asking for a scope session, the
 * firmware writes down what it can see and sends it up the one channel already
 * proven to work:
 *
 *   - the GPIO configuration nibble of PA9 and PA10, so "was PA9 ever put into
 *     alternate-function mode" is answered rather than assumed;
 *   - USART1's CTLR1 and STATR, so "is the peripheral even enabled" and "is the
 *     transmitter empty" are read instead of inferred;
 *   - a drive-and-read-back test: PA9 is driven low, then high, as a plain GPIO
 *     and PA10 is sampled after each. A wire that carries and a PA10 that follows
 *     prove the short is really there and that these are the pins the netlist
 *     says. PA9 is restored to alternate-function push-pull afterwards.
 *
 * The drive test is the important one, because it separates the two families of
 * cause without any instrument: if PA10 follows PA9, the pin pair and the wiring
 * are innocent and the fault is inside the USART1 setup; if PA10 does not move,
 * the short or the pin identities are wrong and no amount of USART1 debugging
 * will help.
 *
 * REIMU_CDC_VCP_DIAG only. Nothing else links this file.
 */
#ifdef REIMU_CDC_DIAG

#include "ch32v20x.h"
#include "usb_cdc_acm.h"
#include "vcp_diag.h"

#define DIAG_MAGIC0 0x56U
#define DIAG_MAGIC1 0x43U
#define DIAG_MAGIC2 0x50U   /* "VCP" */
#define DIAG_MAGIC3 0x44U   /* "D"  */

/* PA9 and PA10 both live in CFGHR: pins 8..15 map to it with pin number minus
 * eight as the index. PA9 -> shift 4, PA10 -> shift 8. Getting this wrong would
 * make the report describe some other pin, which is worse than reporting nothing
 * because it would look like an answer. */
#define PA9_CFG_SHIFT   4U
#define PA10_CFG_SHIFT  8U

static uint8_t  report[20];

/* Rate limiting is by main-loop passes, not by a clock.
 *
 * The first version of this file called LED_Animation_Millis() and compared
 * against a deadline, which made the whole report depend on the LED frame clock
 * still ticking. It does not have to be: the main loop here is a tight spin, so
 * N passes is a bounded interval on any clock and needs no timer at all. The
 * dependency was not just untidy -- it is exactly the kind of coupling that
 * turns "the report stopped arriving" into a question about SysTick instead of a
 * question about USART1.
 *
 * The count is a plain non-volatile: only this function touches it, and it runs
 * from one context. */
#define DIAG_PASSES_PER_REPORT  2000U

static uint32_t passes;

static uint8_t nibble_at(uint32_t cfg, unsigned shift)
{
    return (uint8_t)((cfg >> shift) & 0x0FU);
}

/* Drive PA9 as a plain push-pull GPIO, sample PA10, put PA9 back. The pin is
 * left exactly as alternate-function push-pull at 50 MHz, which is what
 * UART_Bridge_Init() established. */
static uint8_t drive_probe(uint32_t level)
{
    uint32_t save = GPIOA->CFGHR;
    uint8_t  seen;

    /* Plain push-pull is CNF=0b00, MODE=0b11 -> 0x3, matching DAP_vendor.c's
     * ref_drive_low/high so the two diagnostics drive the pin identically.
     *
     * Note this is NOT the encoding GPIO_Init() produces for
     * GPIO_Mode_AF_PP. That one is Mode(0x18) with bit 4 set, so GPIO_Init
     * computes (Mode & 0x0F) | GPIO_Speed = 0x08 | 0x03 = 0x0B. Alternate
     * function push-pull therefore reads back as **0xB**, not 0x8, and the
     * decode below must expect that. */
    GPIOA->CFGHR = (save & ~(0xFUL << PA9_CFG_SHIFT)) | (0x3UL << PA9_CFG_SHIFT);
    if (level)
    {
        GPIOA->BSHR = GPIO_Pin_9;
    }
    else
    {
        GPIOA->BCR = GPIO_Pin_9;
    }
    /* Let the pin settle: the R6/R6 network plus header lead is tens of ohms and
     * the load is CMOS input, so this is generous rather than tuned. */
    for (volatile uint32_t n = 0; n < 20000U; n++)
    {
    }
    seen = (uint8_t)((GPIOA->INDR & GPIO_Pin_10) ? 1U : 0U);

    GPIOA->CFGHR = save;
    return seen;
}

void VCP_Diag_Run(void)
{
    if (++passes < DIAG_PASSES_PER_REPORT)
    {
        return;
    }
    passes = 0U;

    report[0] = DIAG_MAGIC0;
    report[1] = DIAG_MAGIC1;
    report[2] = DIAG_MAGIC2;
    report[3] = DIAG_MAGIC3;

    report[4]  = nibble_at(GPIOA->CFGHR, PA9_CFG_SHIFT);
    report[5]  = nibble_at(GPIOA->CFGHR, PA10_CFG_SHIFT);
    report[6]  = (uint8_t)((GPIOA->INDR & GPIO_Pin_9)  ? 1U : 0U);
    report[7]  = (uint8_t)((GPIOA->INDR & GPIO_Pin_10) ? 1U : 0U);
    report[8]  = (uint8_t)(USART1->CTLR1 & 0x00FFU);
    report[9]  = (uint8_t)((USART1->CTLR1 >> 8) & 0x00FFU);
    report[10] = (uint8_t)(USART1->STATR & 0x00FFU);
    report[11] = (uint8_t)((USART1->STATR >> 8) & 0x00FFU);
    /* BRR is the baud divider itself, and it is worth more than a spare status
     * register: a zero or nonsensical divider would mean USART_Init() ran against
     * a clock it could not read, which is exactly the kind of fault that makes a
     * transmitter emit nothing. */
    report[12] = (uint8_t)(USART1->BRR & 0x00FFU);

    /* Drive test last: it perturbs PA9, so anything sampling the pins above must
     * happen before it.
     *
     * REIMU_CDC_DIAG_NO_DRIVE compiles it out. That is not tidiness: with the
     * test present the whole report stops arriving -- 0 bytes at the host,
     * measured -- while an image that only pushes its own buffer
     * (dap/vcp_push_test.c) delivers hundreds of frames over the identical ring
     * and endpoint. drive_probe() is the one thing diag does that the working
     * image does not, and it read-modify-writes the entire CFGHR register, so
     * it was the prime suspect. Without it the register readout alone still
     * answers the question diag exists to answer: whether GPIOA's clock came up
     * and CFGHR took the write. */
#ifdef REIMU_CDC_DIAG_NO_DRIVE
    report[13] = 0xFFU;   /* not measured in this build */
    report[14] = 0xFFU;
#else
    report[13] = drive_probe(0U);   /* PA9 low  -> PA10 should read 0 */
    report[14] = drive_probe(1U);   /* PA9 high -> PA10 should read 1 */
#endif

    report[15] = DIAG_MAGIC0;
    report[16] = DIAG_MAGIC1;
    report[17] = DIAG_MAGIC2;
    report[18] = 'E';
    report[19] = 'N';

    (void)USB_CDC_PushTx(report, sizeof(report));
}

#endif /* REIMU_CDC_DIAG */