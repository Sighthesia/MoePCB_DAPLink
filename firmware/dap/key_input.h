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
 * GPIO: PB8 by default, pulled up internally, the other leg to GND, so a press
 * reads as Bit_RESET. See key_input.c for why that pin is a decision rather
 * than a fact read off the netlist, and override it with
 * -DKEY_INPUT_GPIO=GPIOB -DKEY_INPUT_PIN=GPIO_Pin_9 if the board turns out to
 * carry the button on PB9 instead (adding
 * -DKEY_INPUT_PORT_CLOCK=RCC_APB2Periph_GPIOB if it moves off port B).

 *
 * Ownership: this module only debounces. It does not know what the button is
 * for -- the caller decides, which keeps the lock state in touch_input.c where
 * the state it gates lives. */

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

#endif
