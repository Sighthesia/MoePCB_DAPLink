#ifndef CIRNO_BACKLIGHT_H
#define CIRNO_BACKLIGHT_H

#include <stdint.h>

/* Single-colour backlight LED on PA6, the counterpart of the reference's
 * LED0. It is what acknowledge() flashes to confirm an accepted touch.
 *
 * Polarity: the reference drives digitalWrite(LED0, LOW) with the comment
 * "ON", i.e. active low with the cathode on the MCU pin. The cirno netlist
 * calls the net `LED ; U2.22` and U2.22 is PA6, but it lists no LED part, so
 * the polarity cannot be read off the netlist. The reference's convention is
 * what this driver assumes; build with -DCIRNO_BACKLIGHT_ACTIVE_HIGH=1 to
 * invert it if the board turns out to be the other way round.
 *
 * Backlight_Init() must run before Backlight_Set(); LED_Animation_Init()
 * does it, so LED owners do not have to think about it. The driver is
 * deliberately unaware of acknowledge() -- it answers "is the light on",
 * never "why".
 */
void Backlight_Init(void);
void Backlight_Set(uint8_t on);

#endif
