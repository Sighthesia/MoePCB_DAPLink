/* panel_key.c - press-duration tiers for the one panel key
 *
 * See panel_key.h for the tier table and why the decision is taken on release.
 * This file holds the parts that are worth explaining:
 *
 * Tier-crossing feedback, and why one flash and not N
 * ---------------------------------------------------
 * The design sketch wanted the backlight to flash once when the radio tier is
 * reached and twice at the MIDI tier. It cannot be done with
 * LED_Animation_Acknowledge(): that call sets ack_frames_left to the full
 * sequence length (led_animation.c), so calling it twice in a row does not
 * queue two flashes -- the second call restarts the first. Two flashes would
 * need a new animation-layer interface that owns the count, and that interface
 * would then have to decide what a new acknowledge() during a queued sequence
 * means, for a signal whose only job is "you are now in the next tier".
 *
 * So: one flash per crossing. The user learns three things in order ("still
 * short", "radio if you let go now", "MIDI if you let go now"), which is the
 * whole information content; whether the second crossing flashed once or twice
 * adds nothing a finger can act on. The action taken on release flashes its own
 * confirmation through the paths that already own one (the lock flashes inside
 * Touch_Input_ToggleLock(), the two placeholders below flash 2 and 3 times), so
 * a completed gesture always ends with something distinct from its crossings.
 *
 * Placeholder flashes: why they are queued rather than called N times
 * -------------------------------------------------------------------
 * Panel_Key_OnMidiToggle() is the one action this step still does not
 * implement. What it does instead is blink the backlight 3 times, so a bench
 * run can tell "the gesture was recognised" apart from "the button did
 * nothing". The radio tier's placeholder is gone: step 2 gave
 * Panel_Key_OnBleToggle() a real definition in panel_key_ble.c, and leaving the
 * placeholder in place would have flashed twice for one press (placeholder +
 * real feedback).
 *
 * The counting stays here for both of them. It cannot be "call
 * LED_Animation_Acknowledge() N times in a row": a second call inside a
 * running sequence restarts it, so N calls are one blink. Instead the train is
 * queued and armed one blink at a time, spaced by PANEL_KEY_BLINK_MS (one full
 * sequence plus slack) on the animation clock, so the next blink is never
 * armed while the previous one is still drawing. If the loop stalls long
 * enough to miss several gaps, the train compresses into fewer late blinks
 * instead of catching up with a burst: the blink is a hint, and a loop that
 * stalled is already late getting its frames out.
 *
 * Panel_Key_AnnounceBlink() is the same queue, for defined-elsewhere actions.
 * The radio switch uses it to say which state it landed in (1 blink on,
 * 2 off, 4 refused), which is why the counter lives behind an interface
 * instead of inside this file's own actions.
 *
 * The lock is the two lines the main loops used to run inline
 * ---------------------------------------------------------
 * Touch_Input_ToggleLock() plus LED_Animation_SetLocked() -- the state lives in
 * touch_input.c and the display half in led_animation.c, and neither moves
 * here. That also means the lock's own acknowledge() is still the short tier's
 * confirmation and nothing extra is armed for it.
 *
 * CH32V20x and MoePCB references are the same ones key_input.c cites:
 * https://github.com/openwch/ch32v20x
 * https://github.com/MizuhasiYukkie/MoePCB
 */
#include "ch32v20x.h"
#include "led_animation.h"
#include "touch_input.h"
#include "key_input.h"
#include "panel_key.h"

/* Length of one acknowledge sequence, in milliseconds, mirroring
 * CIRNO_ACK_FRAMES * CIRNO_FRAME_MS in led_animation.c (6 frames of 10 ms plus
 * the extra load frame). It is not a tuning knob: if the animation layer ever
 * changes its sequence length the worst outcome of a stale number here is a
 * placeholder blink landing on top of the previous one (one blink instead of
 * two), never a stuck state. */
#ifndef PANEL_KEY_BLINK_MS
#define PANEL_KEY_BLINK_MS 70U
#endif

/* ---- state ---------------------------------------------------------------- */

static uint8_t last_action;    /* last completed gesture                      */
static uint8_t tier_flashed;   /* bit0: radio tier announced, bit1: MIDI tier */
static uint8_t blink_left;     /* placeholder blinks not yet armed            */
static uint32_t blink_next_ms; /* when the next placeholder blink is due      */

/* ---- tier crossings ------------------------------------------------------- */

/* Announce a tier once, on the first pass that sees the key held for at least
 * that long.
 *
 * The watch bit is set only by this function and cleared on every make edge, so
 * the flash happens once per tier per press even though the condition stays
 * true for the whole remaining hold. The comparison is "current duration >=
 * threshold" and not "the duration just crossed it": the two are equivalent
 * here and the former cannot be skipped by a slow pass that jumps over the
 * boundary (a 20 ms service period cannot, but a stall can).
 *
 * Under PANEL_KEY_NO_RADIO neither tier exists: the image has no radio and no
 * second USB personality, so flashing for a switch it does not have would be
 * the same lie as acting on it. */
static void AnnounceTier(uint8_t bit, uint32_t hold_ms)
{
    uint32_t threshold;

    if (PANEL_KEY_HAS_RADIO == 0U)
    {
        return;
    }
    if ((tier_flashed & (uint8_t)(1U << bit)) != 0U)
    {
        return;
    }

    threshold = (bit == 0U) ? (uint32_t)PANEL_KEY_BLE_HOLD_MS
                            : (uint32_t)PANEL_KEY_MIDI_HOLD_MS;
    if (hold_ms < threshold)
    {
        return;
    }

    tier_flashed |= (uint8_t)(1U << bit);
    LED_Animation_Acknowledge();
}

/* ---- action feedback ------------------------------------------------------ */

static void QueueBlinkTrain(uint8_t times)
{
    blink_left = (PANEL_KEY_HAS_RADIO == 0U) ? 0U : times;
    blink_next_ms = 0U; /* due on the next service pass */
}

static void ServiceBlinkTrain(void)
{
    uint32_t now;

    if (blink_left == 0U)
    {
        return;
    }

    now = LED_Animation_Millis();
    if ((int32_t)(now - blink_next_ms) < 0)
    {
        return;
    }

    LED_Animation_Acknowledge();
    --blink_left;
    /* Resynchronise off `now`, never off the previous due time: a loop that
     * stalled through two gaps must fire one late blink, not catch up. */
    blink_next_ms = now + PANEL_KEY_BLINK_MS;
}

void Panel_Key_AnnounceBlink(uint8_t times)
{
    /* Same gate as the tier crossing: an image without a radio must not blink
     * for a radio action, including one it never reaches. */
    QueueBlinkTrain(times);
}

__attribute__((weak)) void Panel_Key_OnBleToggle(void)
{
    /* No radio in this build (the BLE image's strong definition lives in
     * panel_key_ble.c). Silent: the tier crossing already flashed, and there
     * is nothing here to switch, so there is nothing to confirm. */
}

__attribute__((weak)) void Panel_Key_OnMidiToggle(void)
{
    /* No USB personality switch in this build; 3 blinks is the placeholder
     * that step 3/4 replaces. */
    QueueBlinkTrain(3U);
}

/* ---- actions -------------------------------------------------------------- */

static void PerformAction(uint8_t action)
{
    last_action = action;

    switch (action)
    {
    case PANEL_KEY_ACTION_LOCK:
        Touch_Input_ToggleLock();
        LED_Animation_SetLocked(Touch_Input_Locked());
        break;

    case PANEL_KEY_ACTION_BLE:
        Panel_Key_OnBleToggle();
        break;

    case PANEL_KEY_ACTION_MIDI:
        Panel_Key_OnMidiToggle();
        break;

    default:
        /* PANEL_KEY_ACTION_NONE: the gesture completed but this image has no
         * action for it (PANEL_KEY_NO_RADIO, long press). Silent on purpose --
         * nothing was switched, so nothing is confirmed. */
        break;
    }
}

static uint8_t ActionForHold(uint32_t hold_ms)
{
    if (PANEL_KEY_HAS_RADIO == 0U)
    {
        /* Only the short tier exists. A long press is NONE rather than LOCK:
         * "hold it a bit too long" must not do something different from
         * "tap it", or the lock becomes impossible to hit deliberately. */
        return (hold_ms >= (uint32_t)PANEL_KEY_BLE_HOLD_MS)
                   ? (uint8_t)PANEL_KEY_ACTION_NONE
                   : (uint8_t)PANEL_KEY_ACTION_LOCK;
    }
    if (hold_ms >= (uint32_t)PANEL_KEY_MIDI_HOLD_MS)
    {
        return PANEL_KEY_ACTION_MIDI;
    }
    if (hold_ms >= (uint32_t)PANEL_KEY_BLE_HOLD_MS)
    {
        return PANEL_KEY_ACTION_BLE;
    }
    return PANEL_KEY_ACTION_LOCK;
}

/* ---- public --------------------------------------------------------------- */

void Panel_Key_Init(void)
{
    last_action = PANEL_KEY_ACTION_NONE;
    tier_flashed = 0U;
    blink_left = 0U;
    blink_next_ms = 0U;
}

void Panel_Key_Service(void)
{
    /* READ AND CLEAR, BOTH EDGES, EVERY PASS.
     *
     * This is the whole correctness argument of the module, so it is spelled
     * out. The main loop spins tens of thousands of times per 20 ms key service
     * period. Key_Input_Pressed()/Released() clear themselves on read, so
     * asking on every pass is what makes each edge act exactly once; skipping
     * the ask when nothing looks like it happened (or only asking after some
     * other state says a gesture "should" be in progress) is how a flag ends up
     * being seen by a later pass and turned into a second action.
     *
     * The pressed/released pair is also what the tier watch hangs on: the make
     * edge clears the crossing latch, and the release judges the completed
     * duration. */
    if (Key_Input_Pressed() != 0U)
    {
        tier_flashed = 0U;
    }

    if (Key_Input_Active() != 0U)
    {
        uint32_t hold_ms = Key_Input_HoldMillis();

        AnnounceTier(0U, hold_ms);
        AnnounceTier(1U, hold_ms);
    }

    if (Key_Input_Released() != 0U)
    {
        uint8_t action = ActionForHold(Key_Input_HoldMillis());

        /* Clear the crossing latch before acting: the next hold starts at the
         * short tier, whatever this one reached. */
        tier_flashed = 0U;
        PerformAction(action);
    }

    ServiceBlinkTrain();
}

uint8_t Panel_Key_LastAction(void)
{
    return last_action;
}
