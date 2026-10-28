#ifndef CIRNO_KEY_INPUT_H
#define CIRNO_KEY_INPUT_H

#include <stdint.h>

/* The one physical push button on the board, and the only input that is not
 * capacitive. It exists because the touch pads need a way to be taken out of
 * service: a probe sitting in a pocket or under a resting hand must not keep
 * cycling patterns, and -- more importantly -- the only way to tell "the pads
 * are locked" from "the pads are broken" is to make the lock something the user
 * can switch off with a deliberate, mechanical gesture.
 *
 * GPIO: PB8, active HIGH, measured on the board in hand (2026-10-28). The button
 * ties the net to 3.3 V and R25 (10 kOhm) pulls it back down, so the pin is read
 * with its internal pull-DOWN and a press reads Bit_SET. See key_input.c for how
 * that was measured and for why the data sheet's BOOT0/PB8 note does not apply to
 * this package; override the pin with
 * -DKEY_INPUT_PIN=GPIO_Pin_9 plus -DKEY_INPUT_ACTIVE_HIGH=0 for the KEY2 button
 * on PB9, which switches to ground instead (adding
 * -DKEY_INPUT_PORT_CLOCK=RCC_APB2Periph_GPIOB if it moves off port B).
 *
 * Ownership: this module only debounces and measures how long the key was
 * held. It does not know what the button is for -- the caller decides, both for
 * the lock (touch_input.c owns that state) and for the press-duration tiers
 * (panel_key.c owns those). */

void Key_Input_Init(void);

/* Sample the button and advance its debounce. Main loop only, next to
 * Touch_Input_Service(): rate-limited internally to a 20 ms period off
 * LED_Animation_Millis(), so calling it as fast as the loop spins is safe. */
void Key_Input_Service(void);

/* The plain debounced level, matching Touch_Input_Active(). The edge is a
 * separate call because it is a one-shot; see Key_Input_Pressed(). */
uint8_t Key_Input_Active(void);  /* level: held down reads 1 */

/* The rising edge as a one-shot: returns 1 exactly once per debounced press and
 * clears itself. A main loop that spins many times per 20 ms service period
 * therefore sees each press exactly once -- the alternative (a flag that lives
 * until the next service call) is merged by every loop iteration into its own
 * toggle. Call it from one place only. */
uint8_t Key_Input_Pressed(void);

/* The falling edge, as a one-shot with the same read-and-clear contract as
 * Key_Input_Pressed(): returns 1 exactly once per debounced release. It exists
 * because "how long was it held" can only be answered at the release, and
 * panel_key.c uses that edge -- not the make edge -- to decide between the
 * short / long / longer tiers.
 *
 * Exactly one consumer may call this. A second call site would silently steal
 * the edge from the first. */
uint8_t Key_Input_Released(void);

/* How long the key has been held, in LED_Animation_Millis() milliseconds.
 *
 * While the key is down this grows on every 20 ms service poll; on the release
 * it freezes at the completed duration, which is the value that is valid on the
 * call where Key_Input_Released() returns 1. Between gestures it keeps the last
 * completed value -- it is not a free-running timer.
 *
 * It is a polled-clock duration, not wall-clock time: the cooperative loop also
 * spends ~1.1 ms per pad in blocking ADC conversions, so a held key accumulates
 * somewhat fewer milliseconds than a stopwatch would show. That bias only ever
 * makes a tier need a slightly longer press, which is fine at 1.5 s / 3 s and
 * would not be fine for anything that needs real elapsed time. Values are
 * clamped (KEY_INPUT_HOLD_CLAMP_MS, 60 s by default) so a perturbed timebase
 * cannot hand a caller a 49-day hold. */
uint32_t Key_Input_HoldMillis(void);

#endif
