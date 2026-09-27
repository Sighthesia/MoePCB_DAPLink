#ifndef REIMU_LED_ANIMATION_H
#define REIMU_LED_ANIMATION_H

#include <stdint.h>

/* Runtime pattern selector, the equivalent of the reference's PATTERN_MODE.
 *
 * 0002 Cirduino runs icy sub-mode A, icy sub-mode B and gaming, and cycles
 * them on a rising edge of the skirt touch. Nothing on this board is wired to a
 * touch yet, so nothing calls LED_Animation_NextPattern() for now; the boot
 * pattern comes from -DCIRNO_BOOT_PATTERN (see firmware/Makefile PATTERN=). */
#define LED_PATTERNICY         0U /* dim standby, one LED flares and fades  */
#define LED_PATTERNICY_STEPPED 1U /* same, but levels are held: digital feel */
#define LED_PATTERN_RAINBOW    2U /* slow full-spectrum flow, 6 s a turn    */
#define LED_PATTERN_GAMING     3U /* fast full-spectrum flow, 0.85 s a turn */
#define LED_PATTERN_RIPPLE     4U /* sparkle walking the chain, plus sweep  */
#define LED_PATTERN_COUNT      5U

/* The caller must initialize WS2812 GPIO before this function. It renders and
 * sends the initial frame; the service function is safe to call repeatedly
 * from a cooperative main loop. */
void LED_Animation_Init(void);
void LED_Animation_Service(void);

/* Switch pattern at runtime. Out-of-range values fall back to LED_PATTERNICY. */
void LED_Animation_SetPattern(uint8_t mode);
void LED_Animation_NextPattern(void);
uint8_t LED_Animation_Pattern(void);

#endif
