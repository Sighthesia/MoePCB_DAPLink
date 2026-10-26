#ifndef CIRNO_PANEL_KEY_H
#define CIRNO_PANEL_KEY_H

#include <stdint.h>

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
#define PANEL_KEY_ACTION_NONE 0U            /* short press under PANEL_KEY_NO_RADIO, or nothing yet */
#define PANEL_KEY_ACTION_LOCK 1U            /* short press: toggle the touch lock                   */
#define PANEL_KEY_ACTION_BLE  2U            /* >= PANEL_KEY_BLE_HOLD_MS: toggle the radio           */
#define PANEL_KEY_ACTION_MIDI 3U            /* >= PANEL_KEY_MIDI_HOLD_MS: toggle the MIDI/DAP mode  */

/* Tier boundaries, in Key_Input_HoldMillis() milliseconds. Overridable per
 * build for a bench session that wants to feel a tier with a shorter press;
 * the defaults are the ones the design settled on. The MIDI tier is checked
 * first, so the two only have to be ordered -- not strictly separated -- for
 * the mapping to be well defined. */
#ifndef PANEL_KEY_BLE_HOLD_MS
#define PANEL_KEY_BLE_HOLD_MS 1500U
#endif
#ifndef PANEL_KEY_MIDI_HOLD_MS
#define PANEL_KEY_MIDI_HOLD_MS 3000U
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

/* ---- the actions ---------------------------------------------------------
 *
 * These are the layer above this module, and they are deliberately outside it:
 * switching the radio (step 2 of the design) and switching the USB personality
 * (steps 3-4) each need code in places this module has no business reaching
 * into. Each is defined WEAK in panel_key.c -- an image without a radio boots
 * and answers "done" -- and a later step overrides it with a strong definition.
 * Same convention as the weak hooks in firmware/cmsis_dap/DAP_vendor.c and
 * firmware/dap/usb_hid_probe_device.c.
 *
 * Until then the weak versions only flash the backlight (2 flashes for the
 * radio, 3 for MIDI) so a bench run can tell "the gesture was recognised"
 * apart from "the button did nothing". */
__attribute__((weak)) void Panel_Key_OnBleToggle(void);
__attribute__((weak)) void Panel_Key_OnMidiToggle(void);

#endif
