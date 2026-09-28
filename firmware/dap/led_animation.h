#ifndef REIMU_LED_ANIMATION_H
#define REIMU_LED_ANIMATION_H

#include <stdint.h>

/* Runtime pattern selector, the equivalent of the reference's PATTERN_MODE.
 *
 * 0002 Cirduino runs icy sub-mode A, icy sub-mode B and gaming, and cycles
 * them on a rising edge of the skirt touch. The power-up value comes from
 * -DCIRNO_BOOT_PATTERN (see firmware/Makefile PATTERN=); at runtime the skirt
 * touch moves it on through LED_Animation_NextPattern(). */
#define LED_PATTERNICY         0U /* dim standby, one LED flares and fades  */
#define LED_PATTERNICY_STEPPED 1U /* same, but levels are held: digital feel */
#define LED_PATTERN_RAINBOW    2U /* slow full-spectrum flow, 6 s a turn    */
#define LED_PATTERN_GAMING     3U /* fast full-spectrum flow, 0.85 s a turn */
#define LED_PATTERN_RIPPLE     4U /* sparkle walking the chain, plus sweep  */
#define LED_PATTERN_STAR       5U /* sparse points on a genuinely dark strip*/
#define LED_PATTERN_COUNT      6U

/* The caller must initialize WS2812 GPIO before this function. It renders and
 * sends the initial frame; the service function is safe to call repeatedly
 * from a cooperative main loop. */
void LED_Animation_Init(void);
void LED_Animation_Service(void);

/* Milliseconds off the SysTick the frame clock already runs on. Exposed so
 * other services in the same cooperative loop can pace themselves without
 * opening a second timer -- STK_CTLR's STRE bit must not be disturbed. */
uint32_t LED_Animation_Millis(void);

/* Switch pattern at runtime. Out-of-range values fall back to LED_PATTERNICY. */
void LED_Animation_SetPattern(uint8_t mode);
/* The skirt touch's hook. Call it from that touch's rising edge and hold the
 * same "only act on the rising edge" flag, so holding the touch fires once
 * instead of cycling continuously. */
void LED_Animation_NextPattern(void);
uint8_t LED_Animation_Pattern(void);

/* Probe activity reporting, from the DAP layer.
 *
 * Both of these make the strip override the selected pattern, and the override
 * releases itself about 0.6 s after the last report, at which point the
 * selected pattern resumes. This is the one part of the animation that carries
 * information rather than decoration:
 *
 *   LED_Activity_Talk()   routine SWD traffic -- the strip winds up, then holds
 *                         a bright travelling pulse while the host works
 *   LED_Activity_Event()  a discrete session event (enumeration, connect,
 *                         disconnect, target reset) -- jumps straight to that
 *                         pulse instead of winding up first
 */
void LED_Activity_Talk(void);
void LED_Activity_Event(void);

/* Brightness level 0..3. Each pattern has its own four-entry table, so the
 * levels do not scale relative to each other -- at level 0 some patterns are
 * nearly invisible by design, exactly as in the reference.
 *
 * LED_Animation_AddBrightness() cycles 0 -> 1 -> 2 -> 3 -> 0 and applies the
 * change immediately rather than easing it; it is the hook the head touch
 * (PC5) rising edge calls. Level 1 is the power-up default.
 */
void LED_Animation_SetBrightness(uint8_t level);
void LED_Animation_AddBrightness(void);
uint8_t LED_Animation_Brightness(void);

/* Angry: the global mood overlay, the equivalent of MoePCB::angry(bool). A
 * non-zero value starts a gauge that morphs the commanded hue of every LED
 * toward 353 degrees and lifts saturation and brightness to at least the
 * gauge; zero lets the gauge fall back to neutral. It is a level, not an
 * event, so the chest touch can hold it -- and it only writes commanded
 * values, so no pattern needs to know the mood exists.
 *
 * The reference also pulses the backlight and modulates the whole strip by a
 * pulsation term while this is up. That is left out: pulsation is a library
 * internal with no counterpart here, and folding it in would move the
 * already-tuned look of the activity override.
 */
void LED_Animation_SetAngry(uint8_t angry);
uint8_t LED_Animation_Angry(void);

/* acknowledge(), the confirmation flash: backlight on and the strip blanked
 * for 60 ms, then the strip returns at full strength. This is the skirt
 * touch's other half, ahead of the pattern change.
 *
 * Unlike the reference this does not block. The reference holds the CPU for
 * 60 ms with a delay(); this firmware is also a CMSIS-DAP probe, and that
 * would be 60 ms of dead USB per touch, so the sequence is armed here and
 * advanced one frame per LED_Animation_Service() call. Calling it again
 * mid-blink restarts it, exactly as the reference's blocking version would.
 */
void LED_Animation_Acknowledge(void);

#endif
