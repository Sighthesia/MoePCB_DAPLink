/* touch_input.c - three capacitive pads: skirt PA4, chest PC4, head PC5
 *
 * How a reading is taken, per sample, verbatim in structure from ADCTouch:
 *
 *   1. the pad pin is an input with the internal pull-up on, which charges
 *      the pad's own capacitance
 *   2. the ADC is pointed at a 0 V node and a conversion runs, which leaves
 *      the ADC's sample-and-hold capacitor sitting at 0 V
 *   3. the pull-up is dropped, so the pin goes high-impedance and the pad
 *      keeps the charge from step 1
 *   4. a conversion on the pad runs; the sample-and-hold capacitor and the pad
 *      capacitance share the charge, and the reading rises with how much
 *      capacitance is on the pad -- so a finger raises it
 *
 * No TKey. TKey is a charge-transfer peripheral that needs a dedicated RC
 * network; this board only has 1 kR and bare copper foil, and the SDK's
 * TOUCHKEY example wants an external sampling capacitor. The requirement to
 * match the hardware is why this file exists instead.
 *
 * A touch is therefore a *delta* against a power-up baseline, not a voltage
 * level, which is why the reference records ADCTouch.read(pin, 500) in
 * setup() and compares with "read(pin, 20) - offset > 50" in loop().
 *
 * The semantic layer is the reference's 0002 Cirduino example, one for one:
 *   head  rising edge -> LED_Animation_AddBrightness()
 *   chest level       -> LED_Animation_SetAngry()
 *   skirt rising edge -> LED_Animation_Acknowledge() then NextPattern()
 * and the paradigm rule that a held touch fires once: a rising-edge flag is
 * only cleared once the pad is released again.
 *
 * Timing comes from LED_Animation_Millis() rather than a second timer, because
 * STK_CTLR's STRE bit has to stay exactly as the animation module set it (see
 * the pitfall list in .agents/skills/moepcb-led-patterns/references/
 * cirno-porting.md). The service period plus the two-confirm debounce means a
 * pad has to read firmly touched across two periods before it counts as
 * pressed, so noise straddling the threshold cannot machine-gun the pattern
 * selector.
 *
 * References:
 *   ADCTouch, martin2250, public domain
 *   https://github.com/martin2250/ADCTouch
 *   ADCTouchSensor (the STM32 recipe this file follows, including using a
 *   driven-low pin as the discharge reference), arpruss, MIT
 *   https://github.com/arpruss/adctouchsensor
 *   MoePCB, MIT, Copyright 2023 Mizuhasi Yukkie -- touch semantics and the
 *   read/offset/threshold scheme, examples 0002 Cirduino and 0005 Pachoulino
 *   https://github.com/MizuhasiYukkie/MoePCB
 *   CH32V20x SDK (ADC1, RCC_ADCCLKConfig, GPIO_Mode_IPU / GPIO_Mode_AIN)
 *   https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "led_animation.h"
#include "touch_input.h"

/* ---- hardware map, Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt -------------- */

/* Each pad is the MCU pin, a 1 kR series resistor, and a bare copper foil
 * single-node net with no external capacitor:
 *
 *   part    MCU pin  package  resistor  net    ADC channel
 *   skirt   PA4      U2.20    R2       TC_1   AIN4
 *   chest   PC4      U2.24    R26      TC_2   AIN14
 *   head    PC5      U2.25    R4       TC_3   AIN15
 *
 * PC2 and PC3 are single-pin open nets on this board and are not touch inputs
 * (that record is from the reimu branch, where they are). */
typedef struct
{
    GPIO_TypeDef *port;
    uint16_t pin;
    uint8_t channel;
    /* Per-pad windows. Measured on this board (2026-10-25): the head node is
     * slow enough that the 625 ns default window compresses its delta by
     * roughly an order of magnitude, while skirt and chest are fully settled.
     * A pad is therefore allowed its own sample time and charge time instead
     * of one global guess -- see TOUCH_ADC_SAMPLE_TIME_* below. */
    uint8_t sample_time;
    uint16_t charge_loops;
} Touch_Pad;

/* Step 2 needs a 0 V node for the sample-and-hold capacitor to be emptied
 * into, and this ADC has no internal ground channel (IN16 is the temperature
 * sensor, IN17 the internal reference). A driven-low pin is the honest
 * substitute, and this is how ADCTouchSensor's portable path does it.
 *
 * PA1 / AIN1 is a single-pin net on the cirno netlist (`PA1 ; U2.15`), so
 * nothing on the board is attached to it. It is pulled low only for the few
 * hundred nanoseconds of the discharge conversion and handed straight back to
 * GPIO_Mode_IN_FLOATING, so even a wrong netlist cannot leave the pin latched
 * to 0 V. If the board turns out to have something bridged onto PA1, this is
 * the one define to change. */
#define TOUCH_GROUND_GPIO    GPIOA
#define TOUCH_GROUND_PIN     GPIO_Pin_1
#define TOUCH_GROUND_CHANNEL ADC_Channel_1

/* ---- constants ------------------------------------------------------------ */

/* Samples per reading. This only averages noise, it does not set the scale:
 * the library's own docstring says the value does not change with the sample
 * count. The reference uses 500 for the power-up baseline and 20 at runtime,
 * and so does this. Runtime cost here is 3 pads x 20 samples x (2 conversions
 * x ~1.7 us + ~15 us fixed charge delay) = ~1.1 ms per 20 ms period, about
 * 6% of the loop. The charge delay dominates on purpose: it is what makes
 * the gain independent of interrupt load. */
#define TOUCH_CALIBRATION_SAMPLES 500U
#define TOUCH_RUNTIME_SAMPLES     20U

/* Touch threshold, as a rise over the baseline. The reference tests
 * "read(pin, 20) - offset > 50" against a 10-bit ADC, i.e. 4.9% of full
 * scale. What ADCTouch measures is a capacitance ratio, so it arrives as a
 * voltage and the count scales with full scale: 50 * 4096 / 1024 = 200 for a
 * 12-bit ADC.
 *
 * This is the one number in the firmware that cannot be settled from a
 * datasheet. It depends on how big the copper is, how long the trace is and
 * whether the probe is on a desk or in a hand, and the reference itself needs
 * a different calibration per board. Touch_Input_Baseline() /
 * Touch_Input_Raw() / Touch_Input_Delta() exist to read the real numbers off
 * this board and re-derive it.
 *
 * TOUCH_THRESHOLD is the default for all three pads; pass
 * -DTOUCH_THRESHOLD_SKIRT= / _CHEST= / _HEAD= to fit a pad whose foil
 * answers weaker or hotter than the other two. */
#ifndef TOUCH_THRESHOLD
#define TOUCH_THRESHOLD 200
#endif
#ifndef TOUCH_THRESHOLD_SKIRT
#define TOUCH_THRESHOLD_SKIRT TOUCH_THRESHOLD
#endif
#ifndef TOUCH_THRESHOLD_CHEST
#define TOUCH_THRESHOLD_CHEST TOUCH_THRESHOLD
#endif
/* Head measured 2026-10-25: 200..290 counts of |delta| when pressed, a static
 * noise floor of 13 counts max (sigma 4.5). 80 is six times the noise bound and
 * well under the lightest press that produced a reading; release lands at 60,
 * just above the 50-count baseline-tracking deadband, so tracking cannot eat a
 * press that is on its way in. */
#ifndef TOUCH_THRESHOLD_HEAD
#if defined(BOARD_REIMU)
/* Measured on Reimu 2026-12-30 with touch-telemetry: head (pad 2 / PC5 / TC_3)
 * held median delta -181 (min -1314), idle noise +/-31. 100 gives >3x noise
 * margin and release lands at 75 (above the 50-count tracking deadband). */
#define TOUCH_THRESHOLD_HEAD 100
#else
#define TOUCH_THRESHOLD_HEAD 80
#endif
#endif
#if defined(BOARD_REIMU)
#ifndef TOUCH_THRESHOLD_EXTRA
#define TOUCH_THRESHOLD_EXTRA TOUCH_THRESHOLD
#endif
#endif

/* Which sign of the delta a pad may fire on.
 *
 * Charge sharing makes a touched pad read *higher*, and that is the only
 * behaviour the original three pads showed. The head pad on this board is the
 * exception and it is not a marginal one: measured 2026-10-25 with
 * touch-telemetry, a firm head press held delta at -274 +- 33 for six seconds
 * while chest was dragged +32 and skirt +69, and a fifteen-second
 * light-to-firm sweep stayed between -127 and -289 the whole way. A press the
 * board reads as negative can never cross a `delta > threshold` test, so the
 * head only ever fired while the finger was light enough to stay on the
 * positive side of the crossing -- which is exactly the "brightness is hard to
 * change" report.
 *
 * TOUCH_POLARITY_EITHER compares |delta| and accepts both signs, so a light
 * press (positive) and a firm one (negative) both make. Kept per pad because
 * chest and skirt are strongly positive (1123 and 0 at a light chest press,
 * 1436 and 1645 at a firm one) and there is no reason to give them the extra
 * acceptance. Defaults are unchanged: every pad stays positive-only until a
 * pad is measured otherwise. */
#define TOUCH_POLARITY_POSITIVE 0U
#define TOUCH_POLARITY_EITHER   1U
#ifndef TOUCH_POLARITY_SKIRT
#define TOUCH_POLARITY_SKIRT TOUCH_POLARITY_POSITIVE
#endif
#ifndef TOUCH_POLARITY_CHEST
#define TOUCH_POLARITY_CHEST TOUCH_POLARITY_POSITIVE
#endif
#ifndef TOUCH_POLARITY_HEAD
#if defined(BOARD_REIMU)
/* Measured on Reimu 2026-12-30 with touch-telemetry: holding head (PC5 / TC_3)
 * produced median delta -181 (min -1314, max +575). Accept both signs. */
#define TOUCH_POLARITY_HEAD TOUCH_POLARITY_EITHER
#else
/* Measured 2026-10-25 (docs/BENCH_LOG.md): a firm head press holds delta at
 * -274 +- 33 for as long as the finger stays, and a light-to-firm sweep never
 * leaves -127..-289. Positive-only detection cannot see that at all. */
#define TOUCH_POLARITY_HEAD TOUCH_POLARITY_EITHER
#endif
#endif
#if defined(BOARD_REIMU)
#ifndef TOUCH_POLARITY_EXTRA
#define TOUCH_POLARITY_EXTRA TOUCH_POLARITY_POSITIVE
#endif
#endif

/* Release below three quarters of each pad's own threshold. The reference has
 * no hysteresis at all, which on a noisy threshold makes a held touch flicker
 * across it and cycle the pattern several times per second. One quarter of a
 * step of margin is enough to stop that and is small enough that a real touch
 * still registers. Compiled into touch_release[] in Touch_Input_Init(). */
#define TOUCH_HYSTERESIS_NUM 3U
#define TOUCH_HYSTERESIS_DEN 4U

/* Debounce: consecutive confirming polls needed to flip a pad. One 20 ms
 * period alone cannot tell finger bounce or threshold noise from a second
 * tap, which is what used to machine-gun the pattern selector and the
 * brightness stepper. Two periods cost 40 ms of press latency, invisible
 * next to a human finger. */
#define TOUCH_MAKE_CONFIRM  2U
#define TOUCH_BREAK_CONFIRM 2U

/* Baseline tracking deadband: while a pad reads inside +/- this of its
 * baseline it counts as untouched and the baseline creeps 1 LSB per poll
 * toward the reading. A real touch lands hundreds of counts in one poll, so
 * 1 LSB per 20 ms can never chase a finger -- it only follows temperature,
 * supply and humidity drift that would otherwise walk the delta out of the
 * threshold window over minutes. Must stay well under the release point. */
#define TOUCH_TRACK_DEADBAND 50

/* Stuck-active re-anchor: polls a pad may read continuously active before its
 * reading is taken as the new untouched level. 3000 polls at 20 ms is 60 s;
 * nobody holds a touch that long on purpose, while drift can pin a pad
 * active forever (chest anger latched on, head/skirt dead because the rising
 * edge never comes again). Re-anchoring trades a 60 s+ hold releasing itself
 * for the probe recovering on its own instead of needing a power cycle. */
#define TOUCH_STUCK_POLLS 3000U

/* Post-action blanking: milliseconds after a brightness or pattern change
 * during which no pad may start a new make. Both actions step the whole
 * strip's current (brightness up to 3x per step, acknowledge clears the
 * strip for 60 ms plus the backlight), and the resulting supply transient
 * lands inside the next polls' readings. A hard head press was observed to
 * switch the pattern along with the brightness through exactly this path.
 * Release/break still runs while blanked, so a quick tap never latches. */
#define TOUCH_ACTION_BLANK_MS 150U

/* 20 ms, the reference's loop period rounded to this board's frame rate. */
#define TOUCH_SERVICE_PERIOD_MS 20U
#define TOUCH_CHARGE_HOLD_MS    800U
#define TOUCH_CHARGE_RAMP_MS    1000U
#define TOUCH_CHARGE_GAUGE_MAX  39U /* CIRNO_ACTIVITY_RELEASE_GAUGE - 1 */

/* Dominance: when more than one pad is over its threshold, the pad that leads
 * by this ratio may still fire, and every other pad is held. The pressed pad
 * carries a finger directly on its foil -- hundreds of counts -- while supply
 * slosh and body coupling move the neighbours within tens of counts of each
 * other, so a real press leads clearly. Requiring the leader to lead is what
 * stops a hard press from firing two actions in one poll; requiring only a
 * clear lead, rather than an absolute single candidate, is what keeps a pad
 * usable when a press unavoidably lifts its neighbour over the line too.
 *
 * History: the original rule was "two or more pads over threshold blocks every
 * make". A head press that also pushed the chest over therefore produced no
 * brightness step at all, while a softer press on the same pad worked -- which
 * reads on the bench as "the head touch is hard or impossible to trigger". */
#ifndef TOUCH_DOMINANCE_NUM
#define TOUCH_DOMINANCE_NUM 3U
#endif
#ifndef TOUCH_DOMINANCE_DEN
#define TOUCH_DOMINANCE_DEN 2U
#endif

/* Sample time and clock. ADCCLK is PCLK2/8 = 12 MHz here, inside the 14 MHz
 * maximum, and 7.5 cycles is the same choice the SDK's own single-channel
 * examples make. The settling window matters: the reading is a charge share
 * between the pad and the sample-and-hold capacitor, so the window only has
 * to be long compared with R x C_sh. At 1 kR and roughly 10 pF that is tens
 * of nanoseconds, and 7.5 ADC cycles is 625 ns, so the result has stopped
 * depending on the window. A very short window would read the cap before the
 * share had moved and lose the sensitivity altogether. */
/* Neighbour isolation. Every pad is held as an input with its pull-up on
 * (IPU) for the whole session, because that pull-up is the charger. While one
 * pad is being measured, the others are therefore sitting at 3.3 V through
 * their ~40 kR pull-up, which for AC is a solid plane a few millimetres away.
 * If two foils are close -- chest and head on this board are adjacent pins --
 * that plane is part of the measured pad's total capacitance, and the finger's
 * contribution is diluted by it: delta scales as C_sh/C_total^2.
 *
 * Build with -DTOUCH_NEIGHBOUR_ISOLATION=1 to hold every pad except the one
 * being read in analog (high-impedance) mode instead. This is a diagnostic
 * switch, not a default: it must be shown on the board that it helps before it
 * replaces the verified configuration. */
#ifndef TOUCH_NEIGHBOUR_ISOLATION
#define TOUCH_NEIGHBOUR_ISOLATION 0
#endif

#ifndef TOUCH_ADC_SAMPLE_TIME
#define TOUCH_ADC_SAMPLE_TIME ADC_SampleTime_7Cycles5
#endif

/* Per-pad override of the two windows. The default is the shared value above;
 * a pad whose copper is longer or larger, or that sits next to a driven node,
 * can need a much longer window. On this board that is the head pad: with the
 * stock 7.5 cycles / 200-loop windows its touch delta reads tens of counts
 * while skirt and chest saturate the selftest bar, and lengthening the window
 * is what brings it back (measured 2026-10-25 with touch-selftest built at
 * 239.5 cycles / 800 loops). */
#ifndef TOUCH_ADC_SAMPLE_TIME_SKIRT
#define TOUCH_ADC_SAMPLE_TIME_SKIRT TOUCH_ADC_SAMPLE_TIME
#endif
#ifndef TOUCH_ADC_SAMPLE_TIME_CHEST
#define TOUCH_ADC_SAMPLE_TIME_CHEST TOUCH_ADC_SAMPLE_TIME
#endif
#ifndef TOUCH_ADC_SAMPLE_TIME_HEAD
/* Measured: 7.5 cycles compresses the head's delta to tens of counts, 239.5
 * cycles brings it to 200+. The cost is one long conversion per sample, about
 * 0.4 ms per head reading at 20 samples. */
#define TOUCH_ADC_SAMPLE_TIME_HEAD ADC_SampleTime_239Cycles5
#endif

/* A healthy conversion takes ~160 CPU cycles. This guard is a couple of
 * hundred times that: it exists so that a conversion that never ends cannot
 * park the main loop forever and take USB down with it. A probe that stops
 * enumerating is a much worse failure than a bad touch reading, so the timeout
 * returns the previous value instead of retrying. */
#define TOUCH_ADC_TIMEOUT 40000U

/* Fixed pad charge time, in busy-loop iterations (~15 us at 96 MHz, scope it
 * if the loop is ever retuned). The pull-up is the charger, and without a
 * fixed window the charge time is whatever the discharge conversion plus two
 * GPIO_Init calls happen to take -- a number that moves with USB/DAP
 * interrupt load, so the same finger reads differently depending on what the
 * probe is doing. Must NOT use Delay_Us(): that reprograms SysTick and would
 * fight the animation timebase in the runtime image. */
#ifndef TOUCH_CHARGE_DELAY_LOOPS
#define TOUCH_CHARGE_DELAY_LOOPS 200U
#endif
#ifndef TOUCH_CHARGE_DELAY_LOOPS_SKIRT
#define TOUCH_CHARGE_DELAY_LOOPS_SKIRT TOUCH_CHARGE_DELAY_LOOPS
#endif
#ifndef TOUCH_CHARGE_DELAY_LOOPS_CHEST
#define TOUCH_CHARGE_DELAY_LOOPS_CHEST TOUCH_CHARGE_DELAY_LOOPS
#endif
#ifndef TOUCH_CHARGE_DELAY_LOOPS_HEAD
/* The head node is the slow one; 800 loops (about 60 us) goes with the long
 * sample window above. Adds roughly 1.2 ms per head reading. */
#define TOUCH_CHARGE_DELAY_LOOPS_HEAD 800U
#endif

#if defined(BOARD_REIMU)
/* Reimu 2026-12-30 netlist (TC_1..TC_4), confirmed on bench 2026-12-30:
 *   pad 0 (skirt):        PC3 / U2.12 / R2  / TC_1 / AIN13  (med +754)
 *   pad 1 (chest):        PC4 / U2.24 / R26 / TC_2 / AIN14  (med +1303)
 *   pad 2 (head):         PC5 / U2.25 / R4  / TC_3 / AIN15  (med -181, |delta|)
 *   pad 3 (Yin-Yang orb): PC2 / U2.11 / R27 / TC_4 / AIN12  (med +300, no action yet) */
static const Touch_Pad touch_pads[TOUCH_PAD_COUNT] = {
    { GPIOC, GPIO_Pin_3, ADC_Channel_13, TOUCH_ADC_SAMPLE_TIME_SKIRT,
      TOUCH_CHARGE_DELAY_LOOPS_SKIRT }, /* TC_1 */
    { GPIOC, GPIO_Pin_4, ADC_Channel_14, TOUCH_ADC_SAMPLE_TIME_CHEST,
      TOUCH_CHARGE_DELAY_LOOPS_CHEST }, /* TC_2 */
    { GPIOC, GPIO_Pin_5, ADC_Channel_15, TOUCH_ADC_SAMPLE_TIME_HEAD,
      TOUCH_CHARGE_DELAY_LOOPS_HEAD },  /* TC_3 */
    { GPIOC, GPIO_Pin_2, ADC_Channel_12, TOUCH_ADC_SAMPLE_TIME_SKIRT,
      TOUCH_CHARGE_DELAY_LOOPS_SKIRT }  /* TC_4 */
};
#else
static const Touch_Pad touch_pads[TOUCH_PAD_COUNT] = {
    { GPIOA, GPIO_Pin_4, ADC_Channel_4,  TOUCH_ADC_SAMPLE_TIME_SKIRT,
      TOUCH_CHARGE_DELAY_LOOPS_SKIRT }, /* skirt */
    { GPIOC, GPIO_Pin_4, ADC_Channel_14, TOUCH_ADC_SAMPLE_TIME_CHEST,
      TOUCH_CHARGE_DELAY_LOOPS_CHEST }, /* chest */
    { GPIOC, GPIO_Pin_5, ADC_Channel_15, TOUCH_ADC_SAMPLE_TIME_HEAD,
      TOUCH_CHARGE_DELAY_LOOPS_HEAD }   /* head  */
};
#endif


/* ADC power-up settle and calibration guards. The SDK mandates a Tstab delay
 * after enabling the ADC followed by reset/start calibration; skipping it
 * leaves offset/gain error that drifts with temperature and time. Bounded so
 * a faulty ADC can never hang the boot forever. */
#define TOUCH_TSTAB_DELAY_LOOPS 20000U
#define TOUCH_CAL_TIMEOUT       1000000U

/* ---- state ---------------------------------------------------------------- */

static uint16_t touch_baseline[TOUCH_PAD_COUNT];
static uint16_t touch_raw[TOUCH_PAD_COUNT];
static int32_t touch_delta[TOUCH_PAD_COUNT];
static uint8_t touch_active[TOUCH_PAD_COUNT];
static uint8_t touch_pressed[TOUCH_PAD_COUNT];
static uint8_t touch_make[TOUCH_PAD_COUNT];
static uint8_t touch_break[TOUCH_PAD_COUNT];
static uint16_t touch_stuck[TOUCH_PAD_COUNT];
static int32_t touch_threshold[TOUCH_PAD_COUNT];
static int32_t touch_release[TOUCH_PAD_COUNT];
/* |delta| for TOUCH_POLARITY_EITHER pads, delta floored at zero otherwise.
 * Everything downstream (threshold, arbitration, release) uses this, so the
 * sign question is answered in exactly one place. */
static int32_t touch_level[TOUCH_PAD_COUNT];
static uint8_t touch_polarity[TOUCH_PAD_COUNT];
/* Last good conversion per ADC channel (pads are 4/14/15, discharge ref is
 * 1). A shared stale slot would hand all three pads one channel's leftover
 * on a timeout and fire the wrong pad, so each channel remembers its own. */
static uint16_t touch_adc_last[18];
static uint8_t touch_adc_valid[18];
static uint32_t touch_next_ms;
static uint32_t touch_suppress_until;
static uint32_t touch_head_start_ms;
static uint8_t touch_head_active;
static uint8_t touch_head_charging;
static uint8_t touch_charge_level;
static uint8_t touch_charge_release_seq;
/* Lock: 1 while the pads are in service but their ACTION half is muted. See
 * Touch_Input_SetLocked() for why the sampling deliberately keeps running. */
static uint8_t touch_locked;

/* Busy wait that touches neither SysTick nor any peripheral: safe next to
 * the animation timebase and inside the sampling loop. */
static void Touch_BusyDelay(uint32_t loops)
{
    volatile uint32_t n = loops;

    while (n != 0U)
    {
        __NOP();
        --n;
    }
}

/* The driver asks the animation layer for its millisecond clock (post-action
 * blanking in Touch_Input_Poll), but the touch-selftest images deliberately do
 * not link led_animation.c: it would put a second writer on the colour buffer
 * while the strip is displaying a number. Without this weak fallback those
 * images fail to link ("undefined reference to LED_Animation_Millis", which is
 * how this was found). The selftest never performs a LED action, so there is
 * no blanking window to measure and a constant 0 is correct there; the runtime
 * links the real one and the strong definition wins. */
__attribute__((weak)) uint32_t LED_Animation_Millis(void)
{
    return 0U;
}

void Touch_Input_Init(void)
{
    ADC_InitTypeDef adc = {0};
    uint8_t i;

    touch_head_active = 0U;
    touch_head_charging = 0U;
    touch_charge_level = 0U;
    touch_charge_release_seq = 0U;
    touch_head_start_ms = 0U;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOC |
                               RCC_APB2Periph_ADC1,
                           ENABLE);
    /* Only the ADCPRE bits of CFGR0 move here, PCLK2 itself is untouched, so
     * this cannot disturb the USB timing the enumeration work depends on. */
    RCC_ADCCLKConfig(RCC_PCLK2_Div8);

    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        GPIO_InitTypeDef gpio = {0};

        /* The pull-up is the charger, so it is on for the whole session; the
         * sampling window drops back to plain analog mode every sample. */
        gpio.GPIO_Pin = touch_pads[i].pin;
        gpio.GPIO_Speed = GPIO_Speed_2MHz;
        gpio.GPIO_Mode = GPIO_Mode_IPU;
        GPIO_Init(touch_pads[i].port, &gpio);
    }

    adc.ADC_Mode = ADC_Mode_Independent;
    adc.ADC_ScanConvMode = DISABLE;
    adc.ADC_ContinuousConvMode = DISABLE;
    adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
    adc.ADC_DataAlign = ADC_DataAlign_Right;
    adc.ADC_NbrOfChannel = 1U;
    ADC_Init(ADC1, &adc);
    ADC_Cmd(ADC1, ENABLE);

    /* Tstab: let the ADC analog block settle before calibration. */
    Touch_BusyDelay(TOUCH_TSTAB_DELAY_LOOPS);

    /* SDK-mandated calibration (see EVT EXAM ADC examples). Bounded waits:
     * a dead ADC must not hang the boot. */
    {
        uint32_t guard;

        ADC_ResetCalibration(ADC1);
        guard = TOUCH_CAL_TIMEOUT;
        while ((ADC_GetResetCalibrationStatus(ADC1) != RESET) &&
               (guard != 0U))
        {
            --guard;
        }
        ADC_StartCalibration(ADC1);
        guard = TOUCH_CAL_TIMEOUT;
        while ((ADC_GetCalibrationStatus(ADC1) != RESET) && (guard != 0U))
        {
            --guard;
        }
    }

    touch_threshold[TOUCH_PAD_SKIRT] = (int32_t)TOUCH_THRESHOLD_SKIRT;
    touch_threshold[TOUCH_PAD_CHEST] = (int32_t)TOUCH_THRESHOLD_CHEST;
    touch_threshold[TOUCH_PAD_HEAD] = (int32_t)TOUCH_THRESHOLD_HEAD;
    touch_polarity[TOUCH_PAD_SKIRT] = (uint8_t)TOUCH_POLARITY_SKIRT;
    touch_polarity[TOUCH_PAD_CHEST] = (uint8_t)TOUCH_POLARITY_CHEST;
    touch_polarity[TOUCH_PAD_HEAD] = (uint8_t)TOUCH_POLARITY_HEAD;
#if defined(BOARD_REIMU)
    touch_threshold[TOUCH_PAD_EXTRA] = (int32_t)TOUCH_THRESHOLD_EXTRA;
    touch_polarity[TOUCH_PAD_EXTRA] = (uint8_t)TOUCH_POLARITY_EXTRA;
#endif
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        touch_release[i] =
            (touch_threshold[i] * (int32_t)TOUCH_HYSTERESIS_NUM) /
            (int32_t)TOUCH_HYSTERESIS_DEN;
    }
}

static uint16_t Touch_AdcConvert(uint8_t channel, uint8_t sample_time)
{
    uint32_t guard = TOUCH_ADC_TIMEOUT;
    uint8_t slot = (channel < (uint8_t)(sizeof(touch_adc_last) /
                                        sizeof(touch_adc_last[0])))
                       ? channel
                       : 0U;
    uint16_t value;

    ADC_RegularChannelConfig(ADC1, channel, 1U, sample_time);
    ADC_ClearFlag(ADC1, ADC_FLAG_EOC);
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);
    while (ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC) == RESET)
    {
        if (--guard == 0U)
        {
            /* Per-channel memory: a timeout must repeat this channel's own
             * last reading, never a sibling pad's. With no reading yet, 0
             * fails safe toward "untouched". */
            return (touch_adc_valid[slot] != 0U) ? touch_adc_last[slot] : 0U;
        }
    }
    value = ADC_GetConversionValue(ADC1);
    touch_adc_last[slot] = value;
    touch_adc_valid[slot] = 1U;
    return value;
}

/* Step 2: aim the sample-and-hold capacitor at a hard 0 V so that step 4
 * measures the charge it takes to refill it from the pad. */
static void Touch_DischargeSampleHold(void)
{
    GPIO_InitTypeDef gpio = {0};

    gpio.GPIO_Pin = TOUCH_GROUND_PIN;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(TOUCH_GROUND_GPIO, &gpio);
    GPIO_WriteBit(TOUCH_GROUND_GPIO, TOUCH_GROUND_PIN, Bit_RESET);
    (void)Touch_AdcConvert(TOUCH_GROUND_CHANNEL, TOUCH_ADC_SAMPLE_TIME);

    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(TOUCH_GROUND_GPIO, &gpio);
}

/* Steps 1, 3 and 4, averaged over `samples`. */
static uint16_t Touch_ReadPad(const Touch_Pad *pad, uint16_t samples)
{
    GPIO_InitTypeDef gpio = {0};
    uint32_t total = 0U;
    uint16_t i;

#if TOUCH_NEIGHBOUR_ISOLATION
    /* Take every other pad off its 3.3 V pull-up so it cannot act as a shield
     * next to the pad being measured. See the option's comment above. */
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (&touch_pads[i] != pad)
        {
            GPIO_InitTypeDef other = {0};

            other.GPIO_Pin = touch_pads[i].pin;
            other.GPIO_Speed = GPIO_Speed_2MHz;
            other.GPIO_Mode = GPIO_Mode_AIN;
            GPIO_Init(touch_pads[i].port, &other);
        }
    }
#endif

    gpio.GPIO_Pin = pad->pin;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(pad->port, &gpio);
    Touch_BusyDelay(pad->charge_loops);

    for (i = 0U; i < samples; ++i)
    {
        /* Fixed charge window first: the pad must soak the same length every
         * sample however busy the USB/DAP interrupts are. The discharge
         * conversion below adds a little more charge time on top, but the
         * fixed part dominates so the gain stops moving with CPU load. */
        Touch_BusyDelay(pad->charge_loops);
        Touch_DischargeSampleHold();
        /* AIN rather than plain input on purpose: it takes the digital input
         * buffer off the pin, which would otherwise drain charge from the
         * pad through the Schmitt trigger and flatten the reading. */
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        GPIO_Init(pad->port, &gpio);
        total += Touch_AdcConvert(pad->channel, pad->sample_time);
        gpio.GPIO_Mode = GPIO_Mode_IPU;
        GPIO_Init(pad->port, &gpio);
    }

    return (uint16_t)(total / samples);
}

void Touch_Input_Calibrate(void)
{
    uint8_t i;

    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        touch_baseline[i] = Touch_ReadPad(&touch_pads[i],
                                          TOUCH_CALIBRATION_SAMPLES);
        touch_raw[i] = touch_baseline[i];
    }
}

void Touch_Input_Poll(void)
{
    uint8_t i;
    uint8_t suppressed;
    uint8_t disturbed;
    uint8_t n_over;
    uint8_t leader;
    int32_t leader_level;
    int32_t runner_level;

    /* Blanking window opened by the last brightness/pattern action: the
     * supply is still settling, so this poll may neither advance a make
     * nor emit a press. Break/release below runs as usual. */
    suppressed = ((int32_t)(LED_Animation_Millis() - touch_suppress_until) < 0)
                     ? 1U
                     : 0U;

    /* First pass: sample every pad, so the disturbance check below sees
     * this poll's deltas on all pads rather than a mix of fresh and stale. */
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        touch_raw[i] = Touch_ReadPad(&touch_pads[i], TOUCH_RUNTIME_SAMPLES);
        /* Both operands are widened before the subtraction, so the delta is a
         * genuine signed value. C's % would have kept the dividend's sign --
         * and a uint8_t delta could not have held a negative one at all. */
        touch_delta[i] = (int32_t)touch_raw[i] - (int32_t)touch_baseline[i];
        if (touch_polarity[i] == TOUCH_POLARITY_EITHER)
        {
            touch_level[i] = (touch_delta[i] < 0) ? -touch_delta[i]
                                                  : touch_delta[i];
        }
        else
        {
            touch_level[i] = (touch_delta[i] > 0) ? touch_delta[i] : 0;
        }
        touch_pressed[i] = 0U;
    }

    /* Arbitration: at most one pad may fire per poll. One finger moves one pad
     * (measured: a genuine press lifts its own pad hundreds of counts while
     * the others stay within ~130). A hard press sloshes all three pads
     * hundreds of counts in both directions for hundreds of milliseconds (see
     * /tmp/opencode/head_press.csv: skirt 500, chest 541, head -641 in one
     * session), and no pad's reading is trustworthy while that lasts.
     *
     * The rule is no longer "two pads over threshold means nobody fires": a
     * press that also lifts a neighbour above the line used to lose the
     * pressed pad entirely (observed as a head touch that would not change
     * brightness). Instead the leader must lead the runner-up by
     * TOUCH_DOMINANCE_NUM/TOUCH_DOMINANCE_DEN; if it does not, the poll is
     * still treated as disturbed and nothing makes. Releases still run in
     * every case, so nothing latches. */
    n_over = 0U;
    leader = TOUCH_PAD_COUNT;
    leader_level = 0;
    runner_level = 0;
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (touch_level[i] > touch_threshold[i])
        {
            ++n_over;
            if (touch_level[i] > leader_level)
            {
                runner_level = leader_level;
                leader_level = touch_level[i];
                leader = i;
            }
            else if (touch_level[i] > runner_level)
            {
                runner_level = touch_level[i];
            }
        }
    }
    disturbed = 0U;
    if ((n_over >= 2U) &&
        ((leader_level * (int32_t)TOUCH_DOMINANCE_DEN) <
         (runner_level * (int32_t)TOUCH_DOMINANCE_NUM)))
    {
        /* Two pads are in the same league: supply slosh or a whole-hand
         * press, not a finger on one foil. */
        disturbed = 1U;
    }

    /* Second pass: the per-pad state machines on this poll's deltas. */
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (touch_level[i] > touch_threshold[i])
        {
            touch_break[i] = 0U;
            if ((suppressed == 0U) && (disturbed == 0U) &&
                (i == leader))
            {
                if (touch_make[i] < 255U)
                {
                    ++touch_make[i];
                }
            }
            else
            {
                /* Frozen, not reset: a finger held through the window
                 * resumes its count after it instead of starting over. A
                 * non-leading pad stays frozen for as long as it is over,
                 * because only the winner of this poll may act. */
            }
            /* Rising edge only after consecutive confirmations, and only on
             * the transition into active: holding the pad fires once, and
             * one noisy sample cannot machine-gun the pattern selector. */
            if ((suppressed == 0U) && (disturbed == 0U) &&
                (i == leader) &&
                (touch_active[i] == 0U) &&
                (touch_make[i] >= TOUCH_MAKE_CONFIRM))
            {
                touch_active[i] = 1U;
                touch_pressed[i] = 1U;
            }
        }
        else if (touch_level[i] < touch_release[i])
        {
            touch_make[i] = 0U;
            if (touch_break[i] < 255U)
            {
                ++touch_break[i];
            }
            if ((touch_active[i] != 0U) &&
                (touch_break[i] >= TOUCH_BREAK_CONFIRM))
            {
                touch_active[i] = 0U;
            }
            /* Idle tracking: firmly inside the deadband means no finger, so
             * creep the baseline 1 LSB toward the reading and swallow slow
             * drift before it can walk the delta out of the window. A real
             * touch arrives hundreds of counts at once and is never inside
             * this band, so tracking cannot learn a finger as "untouched".
             * Frozen while disturbed: the slosh sweeps every pad's reading
             * through the deadband each cycle, and tracking those sweeps
             * walked the skirt baseline +87 in 30 s of hard pressing. */
            if ((disturbed == 0U) &&
                (touch_delta[i] <= (int32_t)TOUCH_TRACK_DEADBAND) &&
                (touch_delta[i] >= -((int32_t)TOUCH_TRACK_DEADBAND)))
            {
                if (touch_raw[i] > touch_baseline[i])
                {
                    ++touch_baseline[i];
                }
                else if (touch_raw[i] < touch_baseline[i])
                {
                    --touch_baseline[i];
                }
                touch_delta[i] =
                    (int32_t)touch_raw[i] - (int32_t)touch_baseline[i];
            }
        }
        else
        {
            /* Hysteresis band: hold the state, freeze the counters. A reading
             * parked here is neither a make nor a break. */
            touch_make[i] = 0U;
            touch_break[i] = 0U;
        }

        /* Stuck-active re-anchor: active for TOUCH_STUCK_POLLS straight means
         * drift pinned it, not a 60 s finger. Take the current reading as the
         * new untouched level so the probe recovers without a power cycle. */
        if (touch_active[i] != 0U)
        {
            if (touch_stuck[i] < 0xFFFFU)
            {
                ++touch_stuck[i];
            }
            if (touch_stuck[i] >= TOUCH_STUCK_POLLS)
            {
                touch_baseline[i] = touch_raw[i];
                touch_delta[i] = 0;
                touch_active[i] = 0U;
                touch_make[i] = 0U;
                touch_break[i] = 0U;
                touch_stuck[i] = 0U;
            }
        }
        else
        {
            touch_stuck[i] = 0U;
        }
    }
}

void Touch_Input_Service(void)
{
    uint32_t now;

    /* Same millisecond pacing the animation uses, and the same "a missed tick
     * only makes the loop slower, never stalls it" property -- with one
     * addition: a stalled main loop (continuous SWD fill, long USB service)
     * resynchronises instead of bursting. The old `+= PERIOD` caught up by
     * polling back-to-back with ~0 ms spacing, which silently deleted the
     * 20 ms debounce the press detector is built on. */
    now = LED_Animation_Millis();
    if ((int32_t)(now - touch_next_ms) < 0)
    {
        return;
    }
    touch_next_ms = now + TOUCH_SERVICE_PERIOD_MS;

    Touch_Input_Poll();

    /* Locked: the pads still sample, still debounce, still track their
     * baselines and still update touch_active / touch_pressed -- only the
     * actions below are muted. Skipping Touch_Input_Service() from the main
     * loop instead would look equivalent and is not: the baseline tracking and
     * the stuck re-anchor in Touch_Input_Poll() would stop, so a long lock would
     * hand back a stale baseline on unlock and fire a phantom press. The input
     * state is also what a lock indicator and the telemetry image read, so it
     * has to stay true while the actions are off. */
    if (touch_locked != 0U)
    {
        /* Chest is a LEVEL input, and the level is angry(). Without this line a
         * face held on the chest at the moment of locking would leave the mood
         * latched for as long as the lock lasts: the strip stays angry and -- now
         * that the lock light shares the backlight -- "angry" and "locked" look
         * the same, so the user cannot tell what state the panel is in. */
        if (touch_head_charging != 0U)
        {
            LED_Animation_SetLocalCharge(0U);
        }
        touch_head_active = 0U;
        touch_head_charging = 0U;
        touch_charge_level = 0U;
        LED_Animation_SetAngry(0U);
        return;
    }

    /* Head: brightness level, once per press. The reference reaches for
     * brightness_add() on the hair touch's rising edge. Either LED action
     * steps the whole strip's current, so each opens the blanking window
     * that keeps the settling transient out of the next polls. */
    if (touch_pressed[TOUCH_PAD_HEAD] != 0U)
    {
        LED_Animation_AddBrightness();
        touch_suppress_until = now + TOUCH_ACTION_BLANK_MS;
    }

    /* Head hold: after a deliberate hold the same pad becomes the cooperative
     * charge source. Short taps keep their brightness action above. */
    if (touch_active[TOUCH_PAD_HEAD] != 0U)
    {
        if (touch_head_active == 0U)
        {
            touch_head_active = 1U;
            touch_head_charging = 0U;
            touch_charge_level = 0U;
            touch_head_start_ms = now;
        }
        if ((touch_head_charging == 0U) &&
            ((uint32_t)(now - touch_head_start_ms) >= TOUCH_CHARGE_HOLD_MS))
        {
            touch_head_charging = 1U;
            touch_charge_level = 1U;
        }
        if (touch_head_charging != 0U)
        {
            uint32_t elapsed = (uint32_t)(now - touch_head_start_ms) -
                               TOUCH_CHARGE_HOLD_MS;
            uint8_t level = (uint8_t)((elapsed * TOUCH_CHARGE_LEVELS) /
                                      TOUCH_CHARGE_RAMP_MS);
            if (level < 1U) level = 1U;
            if (level > TOUCH_CHARGE_LEVELS) level = TOUCH_CHARGE_LEVELS;
            touch_charge_level = level;
            LED_Animation_SetLocalCharge((uint8_t)(((uint32_t)level *
                                                   TOUCH_CHARGE_GAUGE_MAX) /
                                                  TOUCH_CHARGE_LEVELS));
        }
    }
    else
    {
        if (touch_head_active != 0U)
        {
            if (touch_head_charging != 0U)
            {
                touch_charge_release_seq++;
                LED_Animation_SetLocalCharge(0U);
                LED_Activity_Event();
            }
            touch_head_active = 0U;
            touch_head_charging = 0U;
            touch_charge_level = 0U;
            LED_Animation_SetLocalCharge(0U);
        }
    }

    /* Chest: angry on the level, so holding it stays angry and letting go
     * settles back. No rising edge here -- the reference does not use one. */
    LED_Animation_SetAngry(touch_active[TOUCH_PAD_CHEST]);

    /* Skirt: acknowledge first, so the user sees the confirmation before the
     * pattern changes under it. The reference orders it the same way. */
    if (touch_pressed[TOUCH_PAD_SKIRT] != 0U)
    {
        LED_Animation_Acknowledge();
        LED_Animation_NextPattern();
        touch_suppress_until = now + TOUCH_ACTION_BLANK_MS;
    }

#if defined(BOARD_REIMU)
    /* Yin-Yang orb (pad 3 / PC2 / TC_4): Reimu's signature Musou Fuuin burst
     * (KNMK-0008A "Reimuino"). Rising edge only. */
    if (touch_pressed[TOUCH_PAD_EXTRA] != 0U)
    {
        LED_Animation_MusouFuuin();
        touch_suppress_until = now + TOUCH_ACTION_BLANK_MS;
    }
#endif
}

void Touch_Input_SetLocked(uint8_t locked)
{
    touch_locked = (locked != 0U) ? 1U : 0U;
    if (touch_locked != 0U)
    {
        if (touch_head_charging != 0U)
        {
            LED_Animation_SetLocalCharge(0U);
        }
        touch_head_active = 0U;
        touch_head_charging = 0U;
        touch_charge_level = 0U;
    }

    /* Same rule as the chest level above, and for the same reason: locking with
     * a face on the chest must not leave the mood up. Not touched by the
     * unlock path -- the chest is a level input and the very next service call
     * re-asserts whatever the pad reads, so there is nothing to restore here. */
    if (touch_locked != 0U)
    {
        LED_Animation_SetAngry(0U);
    }
}

uint8_t Touch_Input_Locked(void)
{
    return touch_locked;
}

uint8_t Touch_Input_ChargeLevel(void)
{
    return touch_charge_level;
}

uint8_t Touch_Input_ChargeReleaseSeq(void)
{
    return touch_charge_release_seq;
}

void Touch_Input_ToggleLock(void)
{
    Touch_Input_SetLocked((touch_locked != 0U) ? 0U : 1U);

    /* One acknowledgement per press, in both directions: without it the only
     * evidence that the key was accepted would be "the pads stopped working",
     * which is indistinguishable from a broken pad. The persistent half of the
     * signal -- the backlight staying on for as long as the lock holds -- is
     * driven by LED_Animation_SetLocked(), set by the caller that owns both
     * halves (the main loops), so this module never has to know the order.
     *
     * The blanking window is NOT opened here. That window exists to keep the
     * supply transient of a strip-wide brightness/pattern change out of the
     * touch readings (TOUCH_ACTION_BLANK_MS); a key press changes nothing on the
     * strip, and opening it would only swallow the next legitimate pad press. */
    LED_Animation_Acknowledge();
}

uint16_t Touch_Input_Baseline(uint8_t pad)
{
    return (pad < TOUCH_PAD_COUNT) ? touch_baseline[pad] : 0U;
}

uint16_t Touch_Input_Raw(uint8_t pad)
{
    return (pad < TOUCH_PAD_COUNT) ? touch_raw[pad] : 0U;
}

int32_t Touch_Input_Delta(uint8_t pad)
{
    return (pad < TOUCH_PAD_COUNT) ? touch_delta[pad] : 0;
}

uint8_t Touch_Input_Active(uint8_t pad)
{
    return (pad < TOUCH_PAD_COUNT) ? touch_active[pad] : 0U;
}

uint8_t Touch_Input_Pressed(uint8_t pad)
{
    return (pad < TOUCH_PAD_COUNT) ? touch_pressed[pad] : 0U;
}

static char *Touch_DescribeText(char *p, const char *s)
{
    while (*s != '\0')
    {
        *p++ = *s++;
    }
    return p;
}

static char *Touch_DescribeU32(char *p, uint32_t value)
{
    char digits[10];
    uint8_t n = 0U;

    do
    {
        digits[n++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (value != 0U);

    while (n != 0U)
    {
        *p++ = digits[--n];
    }
    return p;
}

void Touch_Input_Describe(char *buf, uint16_t cap)
{
    /* "thr=200/200/120 st=1/1/7 chg=200/200/800 smp=20 iso=0"
     *
     * The numbers here are the ones a measurement has to be filed against:
     * without them a delta is just a number from an unknown build. st is the
     * raw ADC sample-time code (0 = 1.5, 1 = 7.5, 2 = 13.5, 3 = 28.5,
     * 4 = 41.5, 5 = 55.5, 6 = 71.5, 7 = 239.5 cycles), because the SDK's
     * enum values are what the build actually carries. */
    char tmp[80];
    char *p = tmp;
    uint8_t i;

    if ((buf == 0) || (cap == 0U))
    {
        return;
    }

    p = Touch_DescribeText(p, "thr=");
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (i != 0U)
        {
            *p++ = '/';
        }
        p = Touch_DescribeU32(p, (uint32_t)touch_threshold[i]);
    }

    p = Touch_DescribeText(p, " st=");
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (i != 0U)
        {
            *p++ = '/';
        }
        p = Touch_DescribeU32(p, (uint32_t)touch_pads[i].sample_time);
    }

    p = Touch_DescribeText(p, " chg=");
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (i != 0U)
        {
            *p++ = '/';
        }
        p = Touch_DescribeU32(p, (uint32_t)touch_pads[i].charge_loops);
    }

    p = Touch_DescribeText(p, " smp=");
    p = Touch_DescribeU32(p, (uint32_t)TOUCH_RUNTIME_SAMPLES);

    p = Touch_DescribeText(p, " iso=");
    p = Touch_DescribeU32(p, (uint32_t)TOUCH_NEIGHBOUR_ISOLATION);

    p = Touch_DescribeText(p, " pol=");
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        if (i != 0U)
        {
            *p++ = '/';
        }
        p = Touch_DescribeU32(p, (uint32_t)touch_polarity[i]);
    }

    *p = '\0';

    /* Caller-supplied capacity is a hard limit, not a suggestion: this runs on
     * a stack measured in hundreds of bytes. */
    i = 0U;
    while ((i + 1U) < cap && tmp[i] != '\0')
    {
        buf[i] = tmp[i];
        ++i;
    }
    buf[i] = '\0';
}
