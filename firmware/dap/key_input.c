/* key_input.c - PB8 push button, the one input that is not a touch pad
 *
 * What it is for
 * --------------
 * The three capacitive pads on this board are always live: they answer a
 * finger, a pocket, a resting hand and a USB cable's supply transient alike.
 * This button is the deliberate, mechanical way to take them out of service --
 * press once to lock the pads, press again to unlock (the lock state and the
 * action gating live in touch_input.c; this file only reports edges).
 *
 * Which pin, and why this is a decision and not a fact
 * ---------------------------------------------------
 * The button is wired to PB8 on the board in hand, confirmed by its owner.
 *
 * That is worth writing down because the paperwork disagrees in both
 * directions, and neither side is resolved:
 *
 *   - Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt puts the user button U7 on
 *     the KEY2 net, which lands on U2.65. In the CH32V208WBU6 QFN68 pin table
 *     U2.65 is PB9, and U2.64 is PB8 -- so that netlist says PB9.
 *   - The same netlist ties PB8 (U2.64) to the BOOT0 net
 *     (`BOOT0 ; R25.2 U2.63 U2.64 U9.1`) together with U2.63 and U9.1, and the
 *     data sheet's note 6 says PB8 must not be used as an input while it shares
 *     a net with BOOT0: whatever that pin sees at reset is sampled as the boot
 *     mode.
 *
 * Neither of those has been measured. The picture is consistent with the usual
 * cause: the PCB revision in hand moves the button to PB8, a pin the netlist
 * still uses for BOOT0, so the netlist for that revision was never reissued.
 * The code therefore follows the board, not the netlist, and both pins are
 * overridable so a bench session can settle it with one -D each instead of an
 * edit:
 *
 *   -DKEY_INPUT_PIN=GPIO_Pin_9        if the button turns out to be PB9
 *   -DKEY_INPUT_GPIO=GPIOA -DKEY_INPUT_PIN=GPIO_Pin_5 \
 *   -DKEY_INPUT_PORT_CLOCK=RCC_APB2Periph_GPIOA          (any other pin; the
 *                                     port clock cannot be derived, see below)
 *
 * Consequence for PB8 specifically, to be checked on the bench: after a
 * power-cycle, the boot mode is whatever PB8 reads at reset. The pin is
 * pulled up internally once the firmware runs, but an external pull on the
 * button net decides what the loader sees before that. The button being
 * momentary makes this benign in normal use (released = the pull decides), but
 * it is exactly the kind of thing that produces a board that "sometimes does not
 * start" and it must not be rediscovered as a mystery later.
 *
 * Debounce and pacing
 * -------------------
 * Identical in structure to touch_input.c, on purpose: a 20 ms service period
 * and two consecutive confirming polls per transition, so a press needs about
 * 40 ms and contact bounce cannot emit two edges. Timing comes from
 * LED_Animation_Millis() and never from a second timer: STK_CTLR's STRE bit has
 * to stay exactly as LED_Animation_Init() left it, and a second timebase is the
 * one thing that would tempt anyone to touch it.
 *
 * Deliberately no multi-click. Any "double press" gesture would have to be
 * judged against TOUCH_ACTION_BLANK_MS, and while that blanking only applies to
 * the pads, reading a long/late key sequence reliably through a cooperative
 * loop that also runs USB and ADC is a much larger failure surface than one
 * toggle per press is worth.
 *
 * Hold duration
 * -------------
 * "How long was it held" is reported as a level (Key_Input_HoldMillis()) plus a
 * one-shot falling edge (Key_Input_Released()), and panel_key.c does the
 * tiering. This file deliberately does not know what 1.5 s or 3 s mean: the
 * duration semantics belong to whoever assigns actions to tiers, and keeping
 * the edge/duration reporting here means the tiering can be tested on the host
 * without a button.
 *
 * The duration is counted in LED_Animation_Millis() milliseconds, which is a
 * polled 1 kHz SysTick whose tick is only noticed when the loop passes by. It
 * is NOT wall-clock time: the touch poll blocks the loop for about 1.1 ms per
 * pad per pass, so a held key can accumulate noticeably fewer milliseconds than
 * the stopwatch says. For the 1.5 s / 3 s tiers that bias (a few percent, in
 * the direction of "longer press needed") is irrelevant; it would not be
 * acceptable for a stopwatch, and nobody should ever build one on this number.
 * Do not "fix" it by wrapping the key read in its own timer: the SysTick
 * configuration has to stay exactly as LED_Animation_Init() left it, and a
 * second timebase is the one thing that would tempt anyone to disturb STRE.
 *
 * Why the report is on the falling edge: the tiering is by duration, so a
 * decision taken on the make edge would always be the shortest tier. The cost
 * is that a short press is acted on at release (~50 ms of debounce plus the
 * service period), which is not perceivable.
 *
 * CH32V20x SDK (RCC_APB2Periph_GPIOB, GPIO_Mode_IPU, GPIO_ReadInputDataBit):
 * https://github.com/openwch/ch32v20x
 * MoePCB's single-pin input convention on the same family of boards:
 * https://github.com/MizuhasiYukkie/MoePCB
 */
#include "ch32v20x.h"
#include "led_animation.h"
#include "key_input.h"

/* Which pin the button is on. PB8 is the board in hand, confirmed by its owner;
 * see the file comment for why the netlist and the data sheet both disagree and
 * why that is not resolved here. */
#ifndef KEY_INPUT_GPIO
#define KEY_INPUT_GPIO GPIOB
#endif
#ifndef KEY_INPUT_PIN
#define KEY_INPUT_PIN  GPIO_Pin_8
#endif

/* Port clock for KEY_INPUT_GPIO. The preprocessor cannot compare a
 * GPIO_TypeDef * (`GPIOB` expands to a cast, see ch32v20x.h), so this cannot be
 * derived from KEY_INPUT_GPIO the way one would like: a wrong derivation would
 * silently read an unclocked port forever -- a button that never fires, with no
 * compiler complaint. Kept as an explicit override next to the pin, with GPIOB
 * (the default pin's port) as the fallback:
 *
 *   -DKEY_INPUT_PORT_CLOCK=RCC_APB2Periph_GPIOB   (or _GPIOA / _GPIOC ...)
 *
 * GPIOB is also where the SWD pins live (PB13/PB15), so the enable is
 * deliberately a clock only: it touches no pin mode and cannot disturb the
 * probe half of the runtime image.
 */
#ifndef KEY_INPUT_PORT_CLOCK
#define KEY_INPUT_PORT_CLOCK RCC_APB2Periph_GPIOB
#endif

/* Service period, the same 20 ms the touch driver runs on. The key is polled by
 * the same loop that polls the pads, and sharing the number keeps "one poll" a
 * single meaning across both modules. */
#ifndef KEY_INPUT_SERVICE_PERIOD_MS
#define KEY_INPUT_SERVICE_PERIOD_MS 20U
#endif

/* Consecutive confirming polls. Two at 20 ms is the same 40 ms the pads use:
 * enough to swallow a mechanical button's bounce (a few hundred microseconds to
 * a few milliseconds) with margin, short enough that a human press is never
 * perceived as lag. */
#ifndef KEY_INPUT_DEBOUNCE_POLLS
#define KEY_INPUT_DEBOUNCE_POLLS 2U
#endif

/* Upper bound on a reported hold duration. LED_Animation_Millis() is a polled
 * tick counter; a second timebase it is not, and if anything ever perturbs it
 * (the USB driver's Delay_Us() reprograms SysTick and can leave the counter
 * stopped, see LED_Millis()) a hold that straddles that window can come out
 * arbitrarily large. A tier decision only ever compares against 3 s, so
 * clamping at a minute keeps a garbage number from looking like a plausible
 * "held for an hour" and makes the anomaly obvious in telemetry instead. */
#ifndef KEY_INPUT_HOLD_CLAMP_MS
#define KEY_INPUT_HOLD_CLAMP_MS 60000U
#endif

/* ---- state ---------------------------------------------------------------- */

static uint8_t key_active;   /* debounced level: 1 = held down            */
static uint8_t key_pressed;  /* rising edge, consumed by Key_Input_Pressed() */
static uint8_t key_released; /* falling edge, consumed by Key_Input_Released() */
static uint8_t key_count;    /* consecutive polls that disagree with active */
static uint32_t key_next_ms;
static uint32_t key_down_ms; /* LED_Animation_Millis() at the accepted make edge */
static uint32_t key_hold_ms; /* running hold while down, frozen on release */

/* Milliseconds between the accepted make edge and `now`, clamped.
 *
 * The subtraction is done in the unsigned domain so a millisecond counter that
 * wrapped (or was reset to a smaller value by something reprogramming SysTick)
 * still yields a sane small number rather than a 4-billion-millisecond hold. A
 * genuinely huge difference -- a counter that jumped forward, which is the
 * observable form of a stopped tick -- is clamped so a tier comparison can
 * never be decided by garbage. */
static uint32_t HoldSince(uint32_t down_ms, uint32_t now)
{
    uint32_t held = now - down_ms;

    return (held > KEY_INPUT_HOLD_CLAMP_MS) ? KEY_INPUT_HOLD_CLAMP_MS : held;
}

void Key_Input_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* Port clock only; pin modes are set per pin below, never wholesale, so
     * this cannot disturb anything else on the port (the SWD pins on PB13/PB15
     * share GPIOB with the default button pin). */
    RCC_APB2PeriphClockCmd(KEY_INPUT_PORT_CLOCK, ENABLE);

    /* Internal pull-up, other leg to GND: released reads 1, pressed reads 0, so
     * the "no button" state is the one a floating pin drifts toward anyway and
     * a broken button wire reads as "never pressed" instead of "pressed
     * forever" -- the failure mode that would leave the pads locked with no way
     * to unlock them from the panel. */
    gpio.GPIO_Pin = KEY_INPUT_PIN;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(KEY_INPUT_GPIO, &gpio);

    /* Start from "released", whatever the pin happens to read at the moment of
     * init: the debounce below will flip it after two polls if a key really is
     * held, and that edge will be reported once. Treating the raw level as the
     * initial state instead would let a held-at-boot key fire an edge the user
     * never produced. */
    key_active = 0U;
    key_pressed = 0U;
    key_released = 0U;
    key_count = 0U;
    key_down_ms = 0U;
    key_hold_ms = 0U;
    key_next_ms = LED_Animation_Millis();
}

void Key_Input_Service(void)
{
    uint32_t now;
    uint8_t raw; /* 1 = the pin says pressed */

    /* Resynchronise instead of catching up, exactly like Touch_Input_Service():
     * `next += PERIOD` would poll back to back after a stall (a long USB
     * service or a continuous SWD fill) and silently delete the 40 ms debounce
     * the whole press detector is built on. */
    now = LED_Animation_Millis();
    if ((int32_t)(now - key_next_ms) < 0)
    {
        return;
    }
    key_next_ms = now + KEY_INPUT_SERVICE_PERIOD_MS;

    /* Active-low button on a pulled-up pin: a press is a 0. Inverted here so
     * the rest of the file (and the API) talks about presses, not voltages. */
    raw = (GPIO_ReadInputDataBit(KEY_INPUT_GPIO, KEY_INPUT_PIN) == Bit_RESET)
              ? 1U
              : 0U;

    if (raw == key_active)
    {
        /* Still agreeing with the last accepted state (the common case). The
         * running hold duration is refreshed here rather than only on the two
         * edges: it is what panel_key.c samples every loop pass to know when a
         * tier has been crossed, and a duration that only moved at the edges
         * would leave the tier feedback arriving at release -- after the sound
         * it was supposed to warn about. */
        key_count = 0U;
        if (raw != 0U)
        {
            key_hold_ms = HoldSince(key_down_ms, now);
        }
        return;
    }

    if (key_count < 0xFFU)
    {
        ++key_count;
    }
    if (key_count < KEY_INPUT_DEBOUNCE_POLLS)
    {
        return;
    }

    /* Debounced transition. The make edge is reported once through
     * Key_Input_Pressed(); the break edge once through Key_Input_Released(),
     * with the duration frozen at the moment the release was accepted. */
    key_count = 0U;
    if (raw != 0U)
    {
        key_active = 1U;
        key_pressed = 1U;
        key_down_ms = now;
        /* key_hold_ms is deliberately left alone here: on the make edge it is
         * a scratch cell nobody looks at (the release edge is what validates
         * it), and zeroing it would only matter if some caller sampled it
         * mid-press -- which is exactly when the running value is wanted. */
    }
    else
    {
        key_active = 0U;
        key_hold_ms = HoldSince(key_down_ms, now);
        key_released = 1U;
    }
}

uint8_t Key_Input_Pressed(void)
{
    /* Read-and-clear, not a flag that lives for one service period.
     *
     * This is the difference between a working button and one that toggles the
     * lock thousands of times per press. The main loop spins far faster than the
     * 20 ms service period -- tens of thousands of iterations between two
     * Service() calls -- and an edge flag that stayed set until the NEXT service
     * call would be merged by every one of those iterations into its own
     * "toggle". Measured on a host harness: one 110 ms press produced 10000
     * toggles instead of 1. Once the lock state exists, that is not a cosmetic
     * bug -- the lock ends up wherever the loop happened to stop.
     *
     * Clearing on read makes the edge a genuine one-shot: whichever consumer
     * asks first gets it, everyone after sees 0. The cost is that two consumers
     * cannot both see the same press, which is the correct semantics here --
     * exactly one place decides what the button means. */
    uint8_t pressed = key_pressed;

    key_pressed = 0U;
    return pressed;
}

uint8_t Key_Input_Active(void)
{
    return key_active;
}

uint8_t Key_Input_Released(void)
{
    /* Same read-and-clear contract as Key_Input_Pressed(), for the same
     * measured reason: a flag that survived until the next service call is
     * consumed again by every main-loop iteration in between, and a gesture
     * that fires per iteration instead of per press is exactly the bug the
     * make edge already had to be taught not to have. */
    uint8_t released = key_released;

    key_released = 0U;
    return released;
}

uint32_t Key_Input_HoldMillis(void)
{
    /* Running duration while the key is down, zero before the first press, and
     * the frozen duration of the completed hold once Key_Input_Released() has
     * been read -- from then on it is only meaningful together with that
     * one-shot, so a caller that keeps polling it between gestures sees a
     * stale number rather than a fresh timer. That is the point: the tier
     * decision must come from one number taken at one edge, not from a value
     * that changes while it is being judged. */
    return key_hold_ms;
}
