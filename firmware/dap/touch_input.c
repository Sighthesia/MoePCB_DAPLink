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
 * cirno-porting.md). The service period also happens to be the debounce: a pad
 * has to read untouched for one whole period before it counts as released, so
 * noise straddling the threshold cannot machine-gun the pattern selector.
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
} Touch_Pad;

static const Touch_Pad touch_pads[TOUCH_PAD_COUNT] = {
    { GPIOA, GPIO_Pin_4, ADC_Channel_4  }, /* skirt */
    { GPIOC, GPIO_Pin_4, ADC_Channel_14 }, /* chest */
    { GPIOC, GPIO_Pin_5, ADC_Channel_15 }  /* head  */
};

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
 * and so does this. Runtime cost here is 3 pads x 20 samples x 2 conversions
 * x ~1.7 us = ~0.2 ms per 20 ms period, about 1% of the loop. */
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
 * this board and re-derive it. */
#define TOUCH_THRESHOLD 200

/* Release below three quarters of the threshold. The reference has no
 * hysteresis at all, which on a noisy threshold makes a held touch flicker
 * across it and cycle the pattern several times per second. One quarter of a
 * step of margin is enough to stop that and is small enough that a real touch
 * still registers. */
#define TOUCH_RELEASE ((TOUCH_THRESHOLD * 3U) / 4U)

/* 20 ms, the reference's loop period rounded to this board's frame rate. */
#define TOUCH_SERVICE_PERIOD_MS 20U

/* Sample time and clock. ADCCLK is PCLK2/8 = 12 MHz here, inside the 14 MHz
 * maximum, and 7.5 cycles is the same choice the SDK's own single-channel
 * examples make. The settling window matters: the reading is a charge share
 * between the pad and the sample-and-hold capacitor, so the window only has
 * to be long compared with R x C_sh. At 1 kR and roughly 10 pF that is tens
 * of nanoseconds, and 7.5 ADC cycles is 625 ns, so the result has stopped
 * depending on the window. A very short window would read the cap before the
 * share had moved and lose the sensitivity altogether. */
#define TOUCH_ADC_SAMPLE_TIME ADC_SampleTime_7Cycles5

/* A healthy conversion takes ~160 CPU cycles. This guard is a couple of
 * hundred times that: it exists so that a conversion that never ends cannot
 * park the main loop forever and take USB down with it. A probe that stops
 * enumerating is a much worse failure than a bad touch reading, so the timeout
 * returns the previous value instead of retrying. */
#define TOUCH_ADC_TIMEOUT 40000U

/* ---- state ---------------------------------------------------------------- */

static uint16_t touch_baseline[TOUCH_PAD_COUNT];
static uint16_t touch_raw[TOUCH_PAD_COUNT];
static int32_t touch_delta[TOUCH_PAD_COUNT];
static uint8_t touch_active[TOUCH_PAD_COUNT];
static uint8_t touch_pressed[TOUCH_PAD_COUNT];
static uint16_t touch_adc_last;
static uint32_t touch_next_ms;

void Touch_Input_Init(void)
{
    ADC_InitTypeDef adc = {0};
    uint8_t i;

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
}

static uint16_t Touch_AdcConvert(uint8_t channel)
{
    uint32_t guard = TOUCH_ADC_TIMEOUT;

    ADC_RegularChannelConfig(ADC1, channel, 1U, TOUCH_ADC_SAMPLE_TIME);
    ADC_ClearFlag(ADC1, ADC_FLAG_EOC);
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);
    while (ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC) == RESET)
    {
        if (--guard == 0U)
        {
            return touch_adc_last;
        }
    }
    touch_adc_last = ADC_GetConversionValue(ADC1);
    return touch_adc_last;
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
    (void)Touch_AdcConvert(TOUCH_GROUND_CHANNEL);

    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(TOUCH_GROUND_GPIO, &gpio);
}

/* Steps 1, 3 and 4, averaged over `samples`. */
static uint16_t Touch_ReadPad(const Touch_Pad *pad, uint16_t samples)
{
    GPIO_InitTypeDef gpio = {0};
    uint32_t total = 0U;
    uint16_t i;

    gpio.GPIO_Pin = pad->pin;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(pad->port, &gpio);

    for (i = 0U; i < samples; ++i)
    {
        Touch_DischargeSampleHold();
        /* AIN rather than plain input on purpose: it takes the digital input
         * buffer off the pin, which would otherwise drain charge from the
         * pad through the Schmitt trigger and flatten the reading. */
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        GPIO_Init(pad->port, &gpio);
        total += Touch_AdcConvert(pad->channel);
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

    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        uint8_t was_active = touch_active[i];

        touch_raw[i] = Touch_ReadPad(&touch_pads[i], TOUCH_RUNTIME_SAMPLES);
        /* Both operands are widened before the subtraction, so the delta is a
         * genuine signed value. C's % would have kept the dividend's sign --
         * and a uint8_t delta could not have held a negative one at all. */
        touch_delta[i] = (int32_t)touch_raw[i] - (int32_t)touch_baseline[i];

        if (touch_delta[i] > (int32_t)TOUCH_THRESHOLD)
        {
            touch_active[i] = 1U;
        }
        else if (touch_delta[i] < (int32_t)TOUCH_RELEASE)
        {
            touch_active[i] = 0U;
        }

        /* Rising edge, recomputed from scratch every period so it can never
         * go stale. */
        touch_pressed[i] = ((touch_active[i] != 0U) && (was_active == 0U))
                               ? 1U
                               : 0U;
    }
}

void Touch_Input_Service(void)
{
    /* Same millisecond pacing the animation uses, and the same "a missed tick
     * only makes the loop slower, never stalls it" property. */
    if ((int32_t)(LED_Animation_Millis() - touch_next_ms) < 0)
    {
        return;
    }
    touch_next_ms += TOUCH_SERVICE_PERIOD_MS;

    Touch_Input_Poll();

    /* Head: brightness level, once per press. The reference reaches for
     * brightness_add() on the hair touch's rising edge. */
    if (touch_pressed[TOUCH_PAD_HEAD] != 0U)
    {
        LED_Animation_AddBrightness();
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
    }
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
