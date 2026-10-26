/* panel_key_midi.c - the panel key's >= 3 s tier: switch USB personality
 *
 * The strong definition that replaces the placeholder for
 * Panel_Key_OnMidiToggle() in panel_key.c. It exists as its own file for the
 * same reason panel_key_ble.c does: panel_key.c decides WHICH gesture completed
 * and compiles into every image with a key, while this file performs an action
 * that only one image has the hardware for. Only the dual image
 * (REIMU_DUAL_TRANSPORT) compiles it; cirno_lights_touch never links anything
 * MIDI-shaped, and the single-personality MIDI image keeps the placeholder
 * because it has nothing to switch TO.
 *
 * What the tier does
 * ------------------
 * Toggle between the two USB personalities -- CMSIS-DAP v2 and USB-MIDI -- by
 * asking USB_Personality_Set() and letting the main loop's
 * USB_Personality_Service() do the re-enumeration. The request is recorded here
 * and carried out one pass later; see usb_personality.c for why that split is
 * deliberate rather than roundabout.
 *
 * The gesture means exactly the same thing in both personalities, and so does
 * the >= 1.5 s tier above it: the radio is a separate stack on separate
 * hardware and is not part of the USB device, so "hold 1.5 s = advertising"
 * does not turn into "switch back to DAP" just because the bus now carries MIDI.
 * An earlier draft of the design said it would, on the mistaken premise that the
 * MIDI personality had no BLE; it has the same image, the same stack and the same
 * switch.
 *
 * Feedback: 3 blinks switching to MIDI, 1 blinking back to DAP v2, 4 on refusal
 * ------------------------------------------------------------------------------
 * Same scheme as panel_key_ble.c, and for the same reason: three states have to
 * be told apart by a backlight on a board whose host may not be looking. The
 * counts are deliberately not the radio's (1 on / 2 off / 4 refused) for the two
 * state changes -- 3 is this tier's own signature, matching what the placeholder
 * used to flash so a bench log of step 3 still reads the same -- while a failure
 * keeps the shared 4 so "it did not happen" sounds the same everywhere.
 *
 * The count must not be taken from Panel_Key_LastAction() or from the
 * personality API's idea of state: it is taken from the return value of the call
 * that was actually made, because that is the only thing that knows whether the
 * request was accepted. A blink that says "MIDI now" on top of a refused request
 * is worse than no blink at all.
 *
 * Context: main loop. Panel_Key_Service() -> PerformAction() -> here. Nothing in
 * this file touches the USB peripheral; that is the whole point of the split.
 */
#ifdef REIMU_DUAL_TRANSPORT

#include "usb_personality.h"
#include "panel_key.h"

void Panel_Key_OnMidiToggle(void)
{
    uint8_t target = (USB_Personality_Get() == USB_PERSONALITY_MIDI)
                         ? (uint8_t)USB_PERSONALITY_DAP_V2
                         : (uint8_t)USB_PERSONALITY_MIDI;

    if (USB_Personality_Set(target) != 0)
    {
        /* Already the requested personality, an unknown personality, or the
         * switch could not be scheduled. Nothing is going to change, so the
         * count must not imply that it did. */
        Panel_Key_AnnounceBlink(4U);
        return;
    }

    Panel_Key_AnnounceBlink((target == USB_PERSONALITY_MIDI) ? 3U : 1U);
}

#endif /* REIMU_DUAL_TRANSPORT */
