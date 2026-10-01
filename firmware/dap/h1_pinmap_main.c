/* h1_pinmap_main.c - one square wave per H1 pin, so the pin map is measured
 *
 * Answers a question the netlist cannot: of the twelve pads on the SWD header,
 * which physical pad actually carries which signal? Every pin number used in
 * this project so far -- H1.7 = CLK_O, H1.9 = DIO_O, H1.11 = DIR_O -- came out
 * of Netlist_CirnoMoePCB_..._2026-09-27.txt by reading pin assignments off a
 * list. Reading a netlist tells you what the designer intended; it says nothing
 * about which end of the part you are holding. That gap has cost more than one
 * wrong conclusion, including twice blaming hardware for what was a miscounted
 * pin.
 *
 * So this image drives all eight signal-carrying pads at eight different
 * frequencies and does nothing else. No USB, no host, no CMSIS-DAP core, no LED
 * strip, no touch, no time-of-day clock: the only thing running is a GPIO
 * square wave, so a pad that shows a frequency is proven continuous from the
 * MCU pin through its series resistor to the header, and a pad that shows the
 * wrong frequency is a pin-number error in the table below rather than a
 * hardware fault. Those two cases are exactly the two this is meant to tell
 * apart, and only the second one is the project's fault.
 *
 * Frequencies are exact multiples of the 100 kHz tick, so the scope reads them
 * as round numbers rather than approximate ones:
 *
 *   H1 pad   net      MCU pin   half period   frequency
 *     2      R6       PA9          400 ticks     125 Hz
 *     4      R7       PA10         200 ticks     250 Hz
 *     6      R11      PA8          100 ticks     500 Hz
 *     7      R10      PB13          50 ticks      1 kHz    (CLK_O)
 *     8      R13      PC10          40 ticks    1250 Hz
 *     9      R12      PB15          25 ticks      2 kHz    (DIO_O)
 *    10      R15      PC11          20 ticks    2500 Hz
 *    11      R14      PA3           10 ticks      5 kHz    (DIR_O)
 *
 * SWCLK and SWDIO are included deliberately. Their continuity had been argued
 * from a static-level test, and driving them here puts a clean, unmistakable
 * waveform on both -- a stronger result than a static level, and one that costs
 * nothing extra since there is no DAP core in this image to conflict with.
 *
 * The other four pads are DC by design and act as the control: H1.1 = 5V
 * through F2, H1.3 = 3V3 through F4, H1.5 and H1.12 = GND. If a pad that should
 * carry a square wave instead reads a flat DC level, that pad's series resistor
 * or trace is open. If a DC pad shows a square wave, the pad numbers here are
 * wrong. A pad showing nothing at all -- not even DC -- is a bad probe
 * connection, which is the failure mode that has been mistaken for real results
 * repeatedly, so check the ground clip before reading anything into it.
 *
 * Timebase: WCH's QingKe V4 SysTick is the STK peripheral, and STK_CTLR bit 3
 * (STRE) has to be set or the up-counter runs past CMP instead of wrapping,
 * latching CNTIF exactly once and stalling the poll on the first tick. STK_CTLR
 * bit 2 (STCLK) left at 0 makes the timebase HCLK/8. This is the same recipe
 * firmware/dap/led_animation.c uses; rewriting CMP on a running counter does not
 * restart it, but nothing here rewrites CMP after start.
 * SDK reference: https://github.com/openwch/ch32v20x
 * Register reference: QingKe V4 Microprocessor Manual, System Timer chapter.
 *
 * Build: make h1-pinmap      Flash: wchisp flash firmware/build/cirno_h1_pinmap.bin
 * Procedure and reading guide: firmware/tools/H1_PINMAP.md
 */
#include "ch32v20x.h"

#define PINMAP_STRE (1U << 3) /* STK_CTLR: auto-reload, required or CNTIF latches once */
#define PINMAP_STE  (1U << 0) /* STK_CTLR: counter enable */

/* One 10 us tick at HCLK/8. 96 MHz / 8 = 12 MHz, so 12e6 * 10e-6 = 120 ticks.
 * Half-period tick counts below are chosen so every frequency lands on a round
 * number: f = 1 / (2 * ticks * 10 us) = 50000 / ticks. */
#define PINMAP_TICKS_10US  (SystemCoreClock / 800000UL)

typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;     /* GPIO_Pin_x */
    uint16_t pad;     /* physical H1 pad, printed so a miscount is visible */
    uint32_t ticks;   /* SysTick ticks per half period */
    uint32_t left;    /* countdown to the next toggle */
    uint8_t state;
} pinmap_pin_t;

/* Ordered by physical pad number so the printed table reads top to bottom. The
 * net column is the netlist's own naming, kept verbatim so a disagreement with
 * the netlist is visible instead of silently normalised away. */
static pinmap_pin_t pins[] = {
    { GPIOA, GPIO_Pin_9,   2, 400, 0, 0 }, /* R6  */
    { GPIOA, GPIO_Pin_10,  4, 200, 0, 0 }, /* R7  */
    { GPIOA, GPIO_Pin_8,   6, 100, 0, 0 }, /* R11 */
    { GPIOB, GPIO_Pin_13,  7,  50, 0, 0 }, /* R10 = CLK_O  */
    { GPIOC, GPIO_Pin_10,  8,  40, 0, 0 }, /* R13 */
    { GPIOB, GPIO_Pin_15,  9,  25, 0, 0 }, /* R12 = DIO_O  */
    { GPIOC, GPIO_Pin_11, 10,  20, 0, 0 }, /* R15 */
    { GPIOA, GPIO_Pin_3,  11,  10, 0, 0 }, /* R14 = DIR_O  */
};

#define PINMAP_COUNT ((uint8_t)(sizeof(pins) / sizeof(pins[0])))

static void Pinmap_TickStart(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = PINMAP_TICKS_10US - 1U;
    SysTick->CTLR = PINMAP_STRE | PINMAP_STE;
}

/* Returns 1 once per 10 us tick. STK_SR.CNTIF is cleared by writing 0, which is
 * why this reads the whole register rather than testing the bit. */
static uint8_t Pinmap_Tick10us(void)
{
    if ((SysTick->SR & 1U) == 0U) {
        return 0U;
    }
    SysTick->SR = 0;
    return 1U;
}

static void Pinmap_Advance(void)
{
    uint8_t i;

    for (i = 0; i < PINMAP_COUNT; i++) {
        pinmap_pin_t *p = &pins[i];

        if (p->left == 0U) {
            p->left = p->ticks;
        }
        p->left--;

        if (p->left == 0U) {
            p->state = (uint8_t)(p->state ^ 1U);
            if (p->state != 0U) {
                GPIO_SetBits(p->port, p->pin);
            } else {
                GPIO_ResetBits(p->port, p->pin);
            }
        }
    }
}

int main(void)
{
    GPIO_InitTypeDef init;
    uint8_t i;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC, ENABLE);

    /* All eight pads start at a known low level so an unconnected pad reads
     * 0 V rather than floating, and a pad stuck at a level is visible as one. */
    init.GPIO_Pin = GPIO_Pin_All;
    init.GPIO_Mode = GPIO_Mode_Out_PP;
    init.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &init);
    GPIO_Init(GPIOB, &init);
    GPIO_Init(GPIOC, &init);

    GPIO_ResetBits(GPIOA, GPIO_Pin_All);
    GPIO_ResetBits(GPIOB, GPIO_Pin_All);
    GPIO_ResetBits(GPIOC, GPIO_Pin_All);

    for (i = 0; i < PINMAP_COUNT; i++) {
        pins[i].left = pins[i].ticks;
    }

    Pinmap_TickStart();

    for (;;) {
        if (Pinmap_Tick10us() != 0U) {
            Pinmap_Advance();
        }
    }
}