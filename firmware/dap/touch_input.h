#ifndef CIRNO_TOUCH_INPUT_H
#define CIRNO_TOUCH_INPUT_H

#include <stdint.h>

/* Pad indices. The order is the reference's: skirt, chest, head. The
 * reference numbers them SKIRT / MUNE (chest) / KAMI (head) and wires
 *   head  -> brightness_add()  on a rising edge
 *   chest -> angry()           on the level
 *   skirt -> acknowledge() then cycle the pattern, on a rising edge
 * which this board keeps one-for-one. */
#define TOUCH_PAD_SKIRT 0U
#define TOUCH_PAD_CHEST 1U
#define TOUCH_PAD_HEAD  2U
#define TOUCH_PAD_COUNT 3U

/* Bring up the ADC and the pad pins. Touch_Input_Calibrate() has to follow
 * this, and the pair has to finish before the cooperative main loop starts:
 * the baseline is a power-up measurement, not something to take while the
 * probe is already working. */
void Touch_Input_Init(void);

/* Record the untouched reading of every pad. Nothing may be resting on a pad
 * while this runs. The reference does the same in setup(), with 500 samples
 * per pad. */
void Touch_Input_Calibrate(void);

/* Sample every pad once: reads all three, updates raw / delta / active /
 * pressed, and returns. Deliberately does NOT pace itself and does NOT touch
 * any LED, so the touch-selftest image can call it from its own loop and read
 * the numbers without dragging the animation module in behind it. Includes
 * the idle baseline tracking and stuck re-anchor, so long selftest sessions
 * drift the same way the runtime does.
 *
 * Blocking, as every ADC conversion is: about 1.1 ms for all three pads. */
void Touch_Input_Poll(void);

/* Touch_Input_Poll() on a 20 ms clock, followed by the three LED actions.
 * Cooperative main loop only, next to LED_Animation_Service() and never from
 * an interrupt: a blocking conversion in an ISR would stall the USB endpoint.
 * Rate-limited internally, so calling it as fast as the loop spins is safe. */
void Touch_Input_Service(void);

/* Diagnostics. These exist because the touch threshold is the one number in
 * this firmware that cannot be derived from a datasheet -- see the comment on
 * TOUCH_THRESHOLD in touch_input.c. Read them back to re-derive it. */
uint16_t Touch_Input_Baseline(uint8_t pad);
uint16_t Touch_Input_Raw(uint8_t pad);
/* Signed, unlike the readings themselves: a reading below the baseline is a
 * legitimate outcome of the charge sharing, not an error. */
int32_t Touch_Input_Delta(uint8_t pad);
uint8_t Touch_Input_Active(uint8_t pad);
/* 1 only on the call where the pad went from untouched to touched. */
uint8_t Touch_Input_Pressed(uint8_t pad);

/* Compile-time tuning this image was built with, as one ASCII line:
 *   "thr=200/200/120 st=1/1/7 chg=200/200/800 smp=20 iso=0"
 * pads are skirt/chest/head, st is the ADC sample-time code, chg the charge
 * loop count, smp the runtime averages per reading, iso the neighbour
 * isolation switch. Written for the telemetry image (touch_telemetry_main.c)
 * so a recording carries the configuration it was taken with. Call after
 * Touch_Input_Init(); before that the threshold array is still zero. */
void Touch_Input_Describe(char *buf, uint16_t cap);

#endif
