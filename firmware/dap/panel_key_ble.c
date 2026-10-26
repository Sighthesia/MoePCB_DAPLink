/* panel_key_ble.c - the panel key's >= 1.5 s tier: advertising on/off
 *
 * This is the strong definition that replaces the silent weak placeholder for
 * Panel_Key_OnBleToggle() in panel_key.c. It exists as a separate file, rather
 * than as a branch inside panel_key.c, because of who owns what:
 *
 *   panel_key.c  decides which gesture completed. It compiles into every image
 *                that has the key, including cirno_lights_touch, which has no
 *                BLE stack at all.
 *   this file    performs the radio action. It only makes sense where the WCH
 *                runtime exists, and it is the only reason the key needs the
 *                BLE header.
 *
 * Keeping the two apart means lights_touch never gains a reference to anything
 * BLE-shaped (the Makefile simply does not compile this file there; see the
 * rule for both its images), and panel_key.c keeps its one job.
 *
 * Feedback: why 1 / 2 / 4 blinks
 * -------------------------------
 * The radio has two states and a failure, and the gesture happens in the hand
 * that is holding the key, usually looking at the backlight rather than at an
 * app:
 *
 *   1 blink  advertising on
 *   2 blinks advertising off
 *   4 blinks the stack refused; nothing changed
 *
 * The asymmetry is the point: "off" is the surprising state (the board looks
 * broken to a scanner), so it gets the longer count, and a refusal gets a
 * count so far from both (4, not 3) that it cannot be mistaken for a state
 * change or for the MIDI placeholder. Nothing here goes through
 * LED_Animation_Acknowledge() directly -- a second call inside a running
 * sequence restarts it, so the queue in panel_key.c owns the counting and this
 * file only says how many.
 *
 * Why the blink comes from the return value and not from the intent word
 * ---------------------------------------------------------------------
 * MoEPCB_BleWchAdvertisingEnabled() reports what the user's last accepted
 * request was. Reading it after the call would give the same answer as the
 * return code while the stack is healthy, and a *different* one exactly when
 * it is not -- which is the case the fourth blink exists for. So the outcome
 * is taken from the call itself.
 *
 * Context: main loop. Panel_Key_Service() -> PerformAction() -> here, i.e. the
 * cooperative loop, the same context MoEPCB_BleWchService() runs the stack's
 * task in. Not an interrupt, not a BLE callback.
 */

#include "moepcb_ble_wch.h"
#include "panel_key.h"

/* Toggle the advertiser. Called once per completed >= 1.5 s gesture (a second
 * long press switches it back), never while the key is still held.
 *
 * NO `weak` HERE, AND THAT IS THE WHOLE POINT. panel_key.c defines the same
 * name weakly; if this definition were weak as well, the linker would keep the
 * placeholder and the board would have no radio switch -- with every build
 * check still green. The rule that bit once: a definition inherits `weak` from
 * any weak declaration of the same name it has seen, and panel_key.h used to
 * declare both hooks weak, so including it here silently demoted this file.
 * The header now declares them plain and panel_key.c carries the attribute on
 * its own definition, which is the only place it belongs. */
void Panel_Key_OnBleToggle(void)
{
    uint8_t next = (MoEPCB_BleWchAdvertisingEnabled() != 0U) ? 0U : 1U;

    if (MoEPCB_BleWchSetAdvertising(next) != 0)
    {
        /* The stack refused: the advertiser and the intent are both still in
         * the state they were in, so the count must not imply a switch. */
        Panel_Key_AnnounceBlink(4U);
        return;
    }

    Panel_Key_AnnounceBlink((next != 0U) ? 1U : 2U);
}
