#ifndef CIRNO_PANEL_KEY_H
#define CIRNO_PANEL_KEY_H

#include <stdint.h>

#include "config_store.h"

/* panel_key.h - what one panel key does, by press duration.
 *
 * The board has exactly one physical button (key_input.c, PB8) and three
 * things a user wants from it: mute the touch pads, switch the radio, switch
 * the MIDI/DAP personality. Duration is what tells them apart:
 *
 *   short (< 1.5 s)  -> the touch lock toggle (the original behaviour)
 *   >= 1.5 s         -> the radio toggle
 *   >= 3.0 s         -> the MIDI/DAP mode toggle
 *
 * This module is the whole mapping: key_input.c reports edges and a duration,
 * this decides which gesture completed and performs it, and the main loops make
 * exactly one call (Panel_Key_Service()). Keeping the tiers out of the main
 * loops means the two shipped images cannot disagree about them, and keeping
 * them out of key_input.c means the button driver stays a button driver.
 *
 * The decision is taken on RELEASE, never on the make edge. Tiering by
 * duration makes that unavoidable: a decision on the make edge can only ever
 * be "short", so a user trying for the radio would get a lock flip first. The
 * cost is that a short press is acted on ~50 ms after the finger touches the
 * key, which is below the threshold of feeling.
 *
 * While the key is held, each tier crossing flashes the backlight once, so the
 * user learns what releasing now would do. See panel_key.c for why one flash
 * per crossing and not N.
 *
 * Images: compiled with -DPANEL_KEY_NO_RADIO (cirno_lights_touch and its HSI
 * twin) the two long tiers are simply not part of the gesture vocabulary. They
 * return PANEL_KEY_ACTION_NONE and flash nothing: an image with no radio and no
 * USB must not pretend it has either, and it must not acknowledge a gesture it
 * did not perform.
 */

/* What a completed key gesture asked for. 0 means "nothing" and is what
 * Panel_Key_LastAction() reports before the first gesture. PANEL_KEY_ACTION_NONE
 * is also what a long press resolves to under PANEL_KEY_NO_RADIO: the tier
 * exists in the duration arithmetic but has no action in that image. */
#define PANEL_KEY_ACTION_NONE      0U /* nothing yet                                         */
#define PANEL_KEY_ACTION_LOCK      1U /* short press, menu closed: toggle the touch lock      */
#define PANEL_KEY_ACTION_MENU_MOVE 2U /* short press, menu open: move the cursor             */
#define PANEL_KEY_ACTION_MENU_TOGGLE 3U /* double press, menu open: toggle the item           */
#define PANEL_KEY_ACTION_MENU_OPEN 4U /* hold: the menu opened                               */
#define PANEL_KEY_ACTION_MENU_CLOSE 5U /* hold while open: the menu closed                   */

/* Tier boundaries, in Key_Input_HoldMillis() milliseconds. Overridable per
 * build for a bench session that wants to feel a tier with a shorter press;
 * the defaults are the ones the design settled on. The MIDI tier is checked
 * first, so the two only have to be ordered -- not strictly separated -- for
 * the mapping to be well defined. */
#ifndef PANEL_KEY_MENU_HOLD_MS
#define PANEL_KEY_MENU_HOLD_MS 1500U
#endif

/* How long after a single press the menu waits for a second one before treating
 * the press as "move the cursor".
 *
 * 300 ms, down from 600: the user reported that moving the cursor felt slow. The
 * delay exists only because a single press must not toggle an item it is about
 * to move past, so it can be as short as a deliberate double press allows. At
 * 300 ms a double is still easy to land and the cursor lags the release by a
 * third of what it did. Toggling never waits -- the second press of a double
 * acts on its own release. */
#ifndef PANEL_KEY_DOUBLE_MS
#define PANEL_KEY_DOUBLE_MS 300U
#endif

/* How long the settings must sit unchanged before a pattern/brightness change is
 * written to flash. Long enough that cycling four brightness levels or three
 * patterns is one write, short enough that a user who taps and then unplugs
 * still gets their setting remembered. */
#ifndef PANEL_KEY_SAVE_DELAY_MS
#define PANEL_KEY_SAVE_DELAY_MS 1500U
#endif

/* Image-level gate, set by the Makefile: this image has no radio and no USB
 * second personality, so only the short press means anything. */
#if defined(PANEL_KEY_NO_RADIO)
#define PANEL_KEY_HAS_RADIO 0U
#else
#define PANEL_KEY_HAS_RADIO 1U
#endif

/* Arm the module. Call after LED_Animation_Init() and Key_Input_Init(): it
 * takes the current LED_Animation_Millis() as the baseline for the tier-crossing
 * flash, and it does not touch the key driver at all beyond that. */
void Panel_Key_Init(void);

/* Call once per main loop pass, right after Key_Input_Service(). It asks
 * Key_Input_Pressed() and Key_Input_Released() itself, so the main loops have
 * exactly one call to make and cannot get the order wrong. Rate-limited
 * internally to the key's own 20 ms service period; calling it as fast as the
 * loop spins is safe and is what the shipped loops do. */
void Panel_Key_Service(void);

/* Diagnostics/test hook: the action of the last completed gesture, or
 * PANEL_KEY_ACTION_NONE. It is a record, not an event -- it does not clear on
 * read. */
uint8_t Panel_Key_LastAction(void);

/* Queue `times` backlight blinks, one every PANEL_KEY_BLINK_MS on the animation
 * clock. For action feedback only -- the tier crossings use their own
 * single-flash rule and must not go through here.
 *
 * It does not blink immediately: the first blink is armed on the next
 * Panel_Key_Service() pass, so an action may call it from anywhere in the main
 * loop and the blink still lands after the action's own work. A new call
 * replaces whatever was still queued (the newest outcome is the one the user
 * is waiting for). Nothing is queued in an image built with
 * -DPANEL_KEY_NO_RADIO.
 *
 * Why not LED_Animation_Acknowledge() N times: that call restarts its
 * sequence, so N calls in a row are one blink. See panel_key.c. */
void Panel_Key_AnnounceBlink(uint8_t times);

/* ---- menu state and settings, for the boot path and for tests ------------- */

/* Non-zero while the menu is open. The animation layer is told separately
 * (LED_Animation_SetMenu); this is for callers that need to know whether the
 * strip is currently showing a menu, e.g. a diagnostic that wants to avoid
 * misreading the menu as a pattern. */
uint8_t Panel_Key_MenuOpen(void);
uint8_t Panel_Key_ConfirmLighting(void);
uint8_t Panel_Key_MenuCursor(void);

/* The live settings. The boot path needs them before the main loop starts, and
 * the menu writes them, so they have exactly one owner: this module.
 *
 * Panel_Key_BootPersonality() is separate from Panel_Key_ApplySettings()
 * because USB enumerates before the main loop: the personality has to be
 * chosen before USBFS_Device_Init(), which is earlier than anything that can
 * wait for the animation layer. It returns the DAP v2 personality unless memory
 * is on and remembers MIDI -- a board that boots into MIDI cannot be debugged
 * with OpenOCD, so the default has to be the probe.
 *
 * Panel_Key_ApplySettings() applies pattern, brightness, radio and touch lock.
 * It must run after LED_Animation_Init() and Touch_Input_Init(), and it does not
 * cover the USB personality (see above). */
uint8_t Panel_Key_BootPersonality(void);
void Panel_Key_ApplySettings(void);

/* Read-only view of the settings, and whether a valid record was found (0 means
 * the defaults were built and the user has never saved anything). */
const cirno_config_t *Panel_Key_Settings(void);
uint8_t Panel_Key_SettingsLoaded(void);
void Panel_Key_Web(const uint8_t *request, uint8_t *out);

#endif
