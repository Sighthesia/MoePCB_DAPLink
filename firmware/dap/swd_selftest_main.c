/* swd_selftest_main.c - power-up SWD activity generator, no host involved
 *
 * Answers one question on the bench: when a logic analyzer shows nothing on the
 * SWD pads, is the probe not driving the pins, or is the analyzer not looking at
 * the right pins? This image removes the host from the picture entirely -- no
 * USB, no hidraw, no CMSIS-DAP request from a PC -- so the only variables left
 * are the wiring and the analyzer. It also A/B tests the two candidate SWD pin
 * pairs (see DAP_config.h), which is what tells a pin-mapping mistake apart
 * from a broken wire.
 *
 * Three signals leave the board, all repeating forever, so the analyzer can be
 * armed at any moment and no trigger has to catch the reset edge:
 *
 *   1. control   PA2 and PA13, a free-running square of roughly 0.5 kHz. This is
 *                the WS2812 data wire, the one signal in this test that shares
 *                no path with SWD. Analyzer sees it => the analyzer setup, its
 *                probes and its ground clip are all good, and any "nothing on
 *                SWD" that follows is real. Analyzer does not see it => stop,
 *                the problem is the analyzer side, not the board.
 *   2. signature SWDIO, 32 clocks carrying A5 5A A5 A5. Proves the probe is
 *                driving DIO and that the pad is not open.
 *   3. ack       the three turnaround clocks right behind the signature belong
 *                to a real DP IDCODE read, so they show whether a target answers
 *                (1,0,0) or the line is floating (1,1,1).
 *
 * Frame layout, counted in SWCLK cycles. Data is sampled on the rising edge,
 * exactly like CMSIS-DAP does it (SW_WRITE_BIT sets DIO while the clock is low):
 *
 *   +0               64  line reset, SWDIO high   ID_DAP_SWJ_Sequence
 *   +64              32  A5 5A A5 A5              ID_DAP_SWD_Sequence
 *   +96               8  DP read request 0x0E     ID_DAP_Transfer
 *   +104              1  turnaround, DIO released
 *   +105..+107        3  ACK: 1,0,0 = target OK, 1,1,1 = no target
 *   +108..          32+ IDCODE data + parity, then 32 back-off clocks
 *
 * The ACK offset (+105) is the contract with firmware/tools/swd_selftest_check.py;
 * if the frame layout above ever changes, change the offset there with it.
 *
 * One trap worth writing down: the two shifters do not agree. The signature goes
 * out through SWD_Sequence byte by byte, LSB first inside each byte, while the
 * data phase goes out through SWD_Transfer as one 32-bit word, LSB first with no
 * byte boundaries. A5 and 5A read the same either way, so the signature hides
 * this; the IDCODE does not.
 *
 * Build: make swd-selftest (PA5/PA7) or make swd-selftest-netlist (PB13/PB15).
 * SWDCLOCK sets the SWD clock, default 100 kHz so a slow analyzer still gets
 * ten samples per clock.
 *
 * CMSIS-DAP core: ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 */
#include "ch32v20x.h"
#include "DAP_config.h"
#include "DAP.h"

/* SysTick-based microsecond delay from firmware/dap/dap_util.c */
void Delay_Us(uint32_t n);

#ifndef SWD_SELFTEST_CLOCK
#define SWD_SELFTEST_CLOCK 100000U
#endif

/* Half period of the control square. One DAP frame plus this delay is the
 * control period, about 600 us, so the square lands near 1.6 kHz.
 *
 * That rate is chosen to survive the worst realistic mistake. An analyzer stuck
 * at its 20 kHz default still gets twelve samples per half period, so the
 * control channel stays measurable and the one-sided verdict survives; a slower
 * square would look like "nothing there" on exactly the analyzer this test
 * exists to clear. */
#ifndef SWD_SELFTEST_CTL_US
#define SWD_SELFTEST_CTL_US 100U
#endif

/* The control square goes out on both pins the WS2812 data line is claimed to
 * use: PA2 by measurement, PA13 by the cirno netlist (U2.48). Driving both means
 * the test does not have to know which one the strip is really on -- the probe
 * goes wherever the wire goes. */
#define CTL_PINS (GPIO_Pin_2 | GPIO_Pin_13)

/* Board heartbeat LED on PA3. Pin 22 is the LED net in the netlist but the part
 * is not in the bill of materials, so whether it lights is not something to rely
 * on. A blinking LED is a much stronger "this image is running" statement than
 * the strip's colour, which the control square has already turned into a
 * meaningless stream, so drive it as a plain GPIO and let it be seen or not. */
#define HEARTBEAT_PIN GPIO_Pin_3

/* --- one frame of CMSIS-DAP traffic, as the host would send it ------------ */

static const uint8_t step_connect[] = {
    ID_DAP_Connect, DAP_PORT_SWD
};

/* Probe clock; the analyzer needs at least ten samples per cycle. */
static const uint8_t step_clock[] = {
    ID_DAP_SWJ_Clock,
    (uint8_t)(SWD_SELFTEST_CLOCK & 0xFFU),
    (uint8_t)((SWD_SELFTEST_CLOCK >> 8) & 0xFFU),
    (uint8_t)((SWD_SELFTEST_CLOCK >> 16) & 0xFFU),
    (uint8_t)((SWD_SELFTEST_CLOCK >> 24) & 0xFFU)
};

static const uint8_t step_conf[] = {
    ID_DAP_SWD_Configure, 0x00
};

/* 64 all-one clocks: the SWD line reset, and an unmistakable DIO-high burst. */
static const uint8_t step_reset[] = {
    ID_DAP_SWJ_Sequence, 64,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

/* The signature. One output sequence, 32 clocks, so the analyzer only has to
 * look for one run of 32 bits and cannot mistake it for real traffic. */
static const uint8_t step_signature[] = {
    ID_DAP_SWD_Sequence, 0x01, 0x20, 0xA5, 0x5A, 0xA5, 0x5A
};

/* DP read of IDCODE: DAP index 0, one transfer, request 0x0E =
 * APnDP=0 RnW=1 A2=1 A3=1. No trailing data, RnW reads do not take any. */
static const uint8_t step_idcode[] = {
    ID_DAP_Transfer, 0x00, 0x01, 0x0E
};

typedef struct
{
    const uint8_t *request;
    uint8_t        length;
} swd_selftest_step_t;

static const swd_selftest_step_t swd_selftest_frame[] = {
    { step_connect,   (uint8_t)sizeof step_connect },
    { step_clock,     (uint8_t)sizeof step_clock },
    { step_conf,      (uint8_t)sizeof step_conf },
    { step_reset,     (uint8_t)sizeof step_reset },
    { step_signature, (uint8_t)sizeof step_signature },
    { step_idcode,    (uint8_t)sizeof step_idcode }
};

#define SWD_SELFTEST_FRAME_STEPS \
    ((uint8_t)(sizeof swd_selftest_frame / sizeof swd_selftest_frame[0]))

/* --- control channel ----------------------------------------------------- */

static void ctl_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_ResetBits(GPIOA, CTL_PINS);
    gpio.GPIO_Pin   = CTL_PINS;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);

    GPIO_ResetBits(GPIOA, HEARTBEAT_PIN);
    gpio.GPIO_Pin = HEARTBEAT_PIN;
    GPIO_Init(GPIOA, &gpio);
}

static void ctl_toggle(void)
{
    /* This GPIO has no write-1-to-toggle register, so flip the bits by hand. */
    if (GPIOA->OUTDR & CTL_PINS)
    {
        GPIOA->BCR = CTL_PINS;
    }
    else
    {
        GPIOA->BSHR = CTL_PINS;
    }
}

static void heartbeat(void)
{
    if (GPIOA->OUTDR & HEARTBEAT_PIN)
    {
        GPIOA->BCR = HEARTBEAT_PIN;
    }
    else
    {
        GPIOA->BSHR = HEARTBEAT_PIN;
    }
}

int main(void)
{
    uint8_t response[DAP_PACKET_SIZE];
    uint8_t step;

    SystemCoreClockUpdate();
    DAP_Setup();

    /* DAP_Setup() left PA2 as the WS2812 output; take both candidates over. */
    ctl_init();

    for (;;)
    {
        /* Flipped on the first clock of the frame, where the timing is driven
         * straight from the GPIO write, so the blink is as rock solid as the
         * SWD clock itself. */
        heartbeat();
        for (step = 0U; step < SWD_SELFTEST_FRAME_STEPS; ++step)
        {
            (void)DAP_ExecuteCommand(swd_selftest_frame[step].request, response);
        }

        ctl_toggle();
        Delay_Us(SWD_SELFTEST_CTL_US);
    }
}
