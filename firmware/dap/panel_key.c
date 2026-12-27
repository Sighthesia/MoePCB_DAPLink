/* panel_key.c - the panel key: touch lock, and a four-item settings menu
 *
 * See panel_key.h for the gesture vocabulary and why the decision is taken on
 * release. This file holds the parts that are worth explaining.
 *
 * The menu is a mode, and everything about it follows from that
 * -------------------------------------------------------------
 * Opening it freezes the pattern (led_animation.c skips AdvancePattern()) and
 * replaces the strip with one LED per item. That is a bigger change than it
 * sounds: the board's only display is being borrowed, so every rule below is
 * about not leaving the display in a state the user cannot interpret.
 *
 *   - The strip says how many items exist (all of them are lit, always, even
 *     when off -- colour carries on/off, not presence). A disabled item that
 *     went dark would make the menu silently shrink.
 *   - The cursor is the only thing that moves, and it is much brighter than the
 *     rest, so "which item am I about to change" is answerable at a glance.
 *   - A single press moves the cursor and a double press commits, never the
 *     other way round. If a single press toggled, every move would also change
 *     the thing being moved onto.
 *
 * The cost of double press: a single press cannot act until the window expires
 * because it might still become a double, so cursor movement lags the release
 * by PANEL_KEY_DOUBLE_MS. Toggling does not lag -- the second press of a double
 * is unambiguous on its own release -- so the delay lands only on the gesture
 * with no deadline.
 *
 * Settings live here, not in the boot code
 * ----------------------------------------
 * cirno_config_t is owned by this module. The boot path asks for two things:
 * Panel_Key_BootPersonality() before USB enumerates (the personality has to be
 * chosen before USBFS_Device_Init), and Panel_Key_ApplySettings() afterwards for
 * everything else. One owner means the menu and the boot path cannot disagree
 * about what a stored value means -- which is the failure mode a second copy
 * would guarantee.
 *
 * The radio switch is called directly rather than through the weak hook this
 * file used to define. The hook existed so panel_key.c could compile into
 * images without a BLE stack; PANEL_KEY_HAS_RADIO already answers that question
 * at compile time, and routing an action through a second mechanism to ask it
 * again is how the two eventually disagree.
 *
 * CH32V20x and MoePCB references are the same ones key_input.c cites:
 * https://github.com/openwch/ch32v20x
 * https://github.com/MizuhashiYukkie/MoePCB
 */
#include "ch32v20x.h"
#include "led_animation.h"
#include "touch_input.h"
#include "key_input.h"
#include "panel_key.h"
#include "config_store.h"
#include "usb_personality.h"
#if PANEL_KEY_HAS_RADIO
/* The radio switch is a declaration, not a link dependency that every image may
 * have: lights_touch images have no BLE stack at all, and including this header
 * there would pull in the whole WCH adapter's contract for a function they will
 * never call. panel_key_ble.c -- the image that does have a radio -- is the
 * only one that reaches this line. */
#include "moepcb_ble_wch.h"
#endif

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

/* ---- the menu -------------------------------------------------------------
 *
 * One key, four items, and the gesture vocabulary the design settled on:
 *
 *   hold >= MENU_HOLD_MS      open the menu (or close it, if it is open)
 *   short press, menu closed  touch-lock toggle (unchanged, the common action)
 *   short press, menu open    move the cursor, unless it becomes a double
 *   double press, menu open   toggle the item under the cursor
 *   hold, menu open           close, leaving the cursor where it was
 *
 * Why the two old long tiers are gone: 1.5 s (radio) and 3 s (MIDI) were each
 * one hidden action on a single button, discoverable only by remembering a
 * duration. A menu turns the same button into something that displays its own
 * state, at the cost of two presses to reach a switch instead of one hold.
 *
 * Why the cursor moves on a single press instead of toggling directly: if a
 * single press toggled, moving to the next item would also change it, and the
 * user would have to walk the cursor back. Single = move, double = commit is
 * the arrangement that makes "look before you leap" the default.
 *
 * The cost, and it is a real one: a single press cannot be acted on until the
 * double-press window has expired, because until then it might be the first
 * half of a double. Moving the cursor therefore lags the release by
 * PANEL_KEY_DOUBLE_MS. Toggling feels instant (the second press of a double
 * acts immediately -- it is unambiguous), so the delay lands only on the
 * gesture that has no deadline.
 *
 * A double press under a 600 ms window is also the reason the item toggle is
 * taken on the RELEASE of the second press rather than on its make edge: the
 * make edge of a press used inside a double is only known to be a second press
 * once it has been released again, and acting on make would make a long hold
 * toggle the item on the way to closing the menu. */
/* ---- menu item definitions ------------------------------------------------ */

/* The four things the menu can change. Order is the order they appear along
 * the strip, which is also the order a user scans the board.
 *
 * The "remember" item is first because it gates the other three: when it is
 * off, the rest of the menu still works (a toggle takes effect immediately, it
 * just is not restored at the next power-up), and having it first is what makes
 * that relationship visible -- the item that governs the others is the one you
 * read first. */
#define MENU_ITEM_REMEMBER 0U
#define MENU_ITEM_BLE      1U
#define MENU_ITEM_USB      2U
#define MENU_ITEM_LOCK     3U
#define MENU_ITEM_COUNT    4U

/* ---- persistent settings -------------------------------------------------- */

/* The live settings, as the menu sees them. Loaded once at Init() and written
 * back on every change; the flash write is skipped when nothing differs (see
 * Config_Store_Save), so a toggle that lands on the value it already had does
 * not cost an erase.
 *
 * These are also what the boot path reads, so there is exactly one copy: the
 * menu mutates this struct and applies the effect, and the boot code applies
 * the same struct. That is why pattern/brightness are stored as the animation
 * layer's own values rather than as menu-local enums -- a translation layer
 * between two representations of the same setting would be the thing that
 * drifts. */
static cirno_config_t settings;

/* Whether a valid record was found at boot. Reported by Panel_Key_Settings()
 * so the boot path can log it; nothing in this module behaves differently. */
static uint8_t settings_loaded;

/* Deferred-save watch, for the settings the touch pads change.
 *
 * The menu writes its four items itself, but two of the things the record holds
 * -- pattern and brightness -- are also changed by the pads, and those paths know
 * nothing about this module: touch_input.c calls LED_Animation_NextPattern() and
 * LED_Animation_AddBrightness() straight into the animation layer. Rather than
 * reach into the touch driver (which would invert the layering: input is below
 * this module), the animation layer is POLLED for its current values here. A
 * change is then picked up no matter who caused it.
 *
 * Polling rather than being told is also what makes the menu path and the touch
 * path converge: both end up in the same "the value moved" test, so there is one
 * rule about what gets written, in one place.
 *
 * Two values are watched, and a change arms a timer instead of saving at once.
 * The head pad cycles brightness on every press and the skirt cycles patterns,
 * so a user tapping through four brightness levels would otherwise erase and
 * rewrite the page four times -- wearing it out and stalling the flash bus four
 * times for no benefit, since only the last value is wanted. PANEL_KEY_SAVE_DELAY_MS
 * of quiet is the point at which the user has stopped cycling.
 *
 * No save happens when remember_enabled is off: the values are still tracked (so
 * turning memory on later captures the current state, which is what the menu's
 * first item promises) but nothing is written. */
static uint8_t saved_pattern;
static uint8_t saved_brightness;
static uint8_t save_due;
static uint32_t save_at_ms;

static void ApplyUsbPersonality(void)
{
    /* Deferred by contract: USB_Personality_Set() only records the request, and
     * USB_Personality_Service() (one pass later, before the pads and the
     * animation) carries out the re-enumeration. Calling it from the gesture
     * handler is the one thing that would put a 15 ms bus teardown inside a
     * key press, which is why the split exists at all.
     *
     * THE RETURN VALUE MATTERS, and discarding it was a real bug. In a
     * single-personality image USB_Personality_Set() is a static inline that
     * returns -1 -- there is nothing to switch, and the header says so. With the
     * result discarded, toggling this menu item flipped the stored bit and turned
     * LED2 red while nothing at all happened on the bus: the menu claimed a
     * change it had not made. That is exactly the "acknowledging something that
     * did not happen" failure the radio item avoids, and it must not happen here.
     *
     * On refusal the stored value is rolled back so the menu's colour keeps
     * telling the truth, and the blink says so. 4 blinks matches the count the
     * other refusal paths in this module use. */
    if (USB_Personality_Set(settings.usb_personality) != 0)
    {
        settings.usb_personality = (USB_Personality_Get() == USB_PERSONALITY_MIDI)
                                       ? (uint8_t)USB_PERSONALITY_MIDI
                                       : (uint8_t)USB_PERSONALITY_DAP_V2;
        Panel_Key_AnnounceBlink(4U);
    }
}

static void ApplyBleAdvertising(void)
{
#if PANEL_KEY_HAS_RADIO
    (void)MoEPCB_BleWchSetAdvertising(settings.ble_advertising);
#else
    /* No radio in this image (lights_touch and its HSI twin). The menu still
     * shows the item -- the stored record is shared format, and dropping an
     * item would make the same firmware version present two different menus --
     * but toggling it has nothing to act on, and the strip says so by leaving
     * the item off. Silently doing nothing is correct here: the alternative,
     * acknowledging a switch that does not exist, is the same lie the old tier
     * flash was removed for. */
#endif
}

static void ApplyTouchLock(void)
{
    Touch_Input_SetLocked(settings.touch_locked);
    LED_Animation_SetLocked(Touch_Input_Locked());
}

static void SaveSettings(void)
{
    /* The result is deliberately discarded: a failed write means the setting
     * applies now and is forgotten at the next power cycle, which is a thing
     * the user will notice on their own. Blocking the menu behind an error
     * report would be worse -- there is nowhere to report it that the user can
     * read without opening the menu they are already in. */
    (void)Config_Store_Save(&settings);

    /* Keep the watch in step with what was just written, or the next polling
     * pass would see "the live value differs from the stored one" and queue a
     * second save immediately. */
    saved_pattern    = settings.pattern;
    saved_brightness = settings.brightness;
    save_due         = 0U;
}

/* Observe the animation layer's live pattern/brightness and arm a deferred save
 * when either moved. Runs on every service pass; costs two comparisons. */
static void WatchAnimationSettings(uint32_t now)
{
#ifdef MOEPCB_LED_SYNC
    /* BLE-applied state is transient and must never turn a peer's palette into
     * this board's power-on preference or trigger a flash erase. */
    if (LED_Animation_SyncActive() != 0U)
    {
        save_due = 0U;
        saved_pattern = settings.pattern;
        saved_brightness = settings.brightness;
        return;
    }
#endif
    uint8_t pattern    = LED_Animation_Pattern();
    uint8_t brightness = LED_Animation_Brightness();

    if ((pattern == saved_pattern) && (brightness == saved_brightness))
    {
        return;
    }

    /* The value moved. Record it so the user's current setting is what a later
     * "remember this" captures, even when memory is off -- the live state and
     * the stored state are different things, and the menu's first item is about
     * the former. */
    saved_pattern    = pattern;
    saved_brightness = brightness;
    settings.pattern    = pattern;
    settings.brightness = brightness;

    if (settings.remember_enabled == 0U)
    {
        return;
    }

    /* Deferred, so cycling through four levels with the head pad is one write
     * instead of four. Re-armed on each further change, so the write happens
     * the configured delay after the user stopped, not after they started. */
    save_due   = 1U;
    save_at_ms = now + (uint32_t)PANEL_KEY_SAVE_DELAY_MS;
}

static void ServiceDeferredSave(uint32_t now)
{
    if (save_due == 0U)
    {
        return;
    }
    if ((int32_t)(now - save_at_ms) < 0)
    {
        return;
    }

    SaveSettings();
}

static uint8_t ItemEnabled(uint8_t item)
{
    switch (item)
    {
    case MENU_ITEM_REMEMBER:
        return (settings.remember_enabled != 0U) ? 1U : 0U;
    case MENU_ITEM_BLE:
        return (settings.ble_advertising != 0U) ? 1U : 0U;
    case MENU_ITEM_USB:
        return (settings.usb_personality != (uint8_t)USB_PERSONALITY_DAP_V2)
                   ? 0U
                   : 1U;
    case MENU_ITEM_LOCK:
        return (settings.touch_locked != 0U) ? 1U : 0U;
    default:
        return 0U;
    }
}

static uint8_t EnabledMask(void)
{
    uint8_t mask = 0U;
    uint8_t item;

    for (item = 0U; item < MENU_ITEM_COUNT; ++item)
    {
        if (ItemEnabled(item) != 0U)
        {
            mask |= (uint8_t)(1U << item);
        }
    }

    return mask;
}

static void ToggleItem(uint8_t item)
{
    switch (item)
    {
    case MENU_ITEM_REMEMBER:
        settings.remember_enabled = (settings.remember_enabled != 0U) ? 0U : 1U;
        /* Turning the switch on is the moment the user expects the *current*
         * state to become the remembered one, including the pattern and
         * brightness they arrived with -- so the animation's live values are
         * captured here rather than only being written when they change. */
        if (settings.remember_enabled != 0U)
        {
            settings.pattern    = LED_Animation_Pattern();
            settings.brightness = LED_Animation_Brightness();
            settings.touch_locked = (Touch_Input_Locked() != 0U) ? 1U : 0U;
        }
        break;

    case MENU_ITEM_BLE:
        settings.ble_advertising = (settings.ble_advertising != 0U) ? 0U : 1U;
        ApplyBleAdvertising();
        break;

    case MENU_ITEM_USB:
        settings.usb_personality =
            (settings.usb_personality == (uint8_t)USB_PERSONALITY_MIDI)
                ? (uint8_t)USB_PERSONALITY_DAP_V2
                : (uint8_t)USB_PERSONALITY_MIDI;
        ApplyUsbPersonality();
        break;

    case MENU_ITEM_LOCK:
        settings.touch_locked = (settings.touch_locked != 0U) ? 0U : 1U;
        ApplyTouchLock();
        break;

    default:
        return;
    }

    /* Save on every toggle, INCLUDING the one that turns memory off.
     *
     * The obvious reading of "only remember when the user asked to remember"
     * -- gate the write on `remember_enabled` -- contains a trap that shipped
     * once and is worth spelling out: turning the switch OFF leaves the flag
     * clear at the end of this function, so the gate is false and the very act
     * of disabling memory is the one change that never reaches flash. The board
     * then comes back with memory still ON and the user cannot turn it off at
     * all -- which reads as "even the switch is not remembered".
     *
     * The correct question is not "is memory on now" but "is the flag still
     * disagreeing with what was loaded earlier": a change has to be persisted
     * whenever the user asked for it, in either direction. Toggling anything
     * else while memory is off is also worth writing -- it costs one erase, and
     * not writing it would mean the stored bits silently keep the values from
     * an older session, which is a different lie from "forgotten on boot". */
    SaveSettings();
}

/* ---- the menu state ------------------------------------------------------- */

static uint8_t menu_open;
static uint8_t menu_cursor;
static uint32_t last_short_ms;   /* when the previous single press released  */
static uint8_t have_pending_short; /* a single press is waiting out the window */



static void PushMenuDisplay(void)
{
    LED_Animation_SetMenu(menu_open, menu_cursor, EnabledMask());
}

static void OpenMenu(void)
{
    menu_open = 1U;
    menu_cursor = 0U;
    have_pending_short = 0U;
    PushMenuDisplay();
}

static void CloseMenu(void)
{
    menu_open = 0U;
    have_pending_short = 0U;
    PushMenuDisplay();
}

/* A single press while the menu is open, once the double-press window has
 * expired without a second press. */
static void CommitSinglePress(void)
{
    if (menu_cursor + 1U >= MENU_ITEM_COUNT)
    {
        menu_cursor = 0U;
    }
    else
    {
        ++menu_cursor;
    }

    PushMenuDisplay();
    /* The move is its own feedback; see the release handler. */
}

static void CommitDoublePress(void)
{
    ToggleItem(menu_cursor);
    PushMenuDisplay();
    /* The pulse is the confirmation; the colour change is the result. Both, so
     * a double press that lands on the same value as before (double-toggled) is
     * still visibly received. */
    LED_Animation_Acknowledge();
}

/* ---- tier crossings for the two states of the key ------------------------- */

static void AnnounceTier(uint8_t bit, uint32_t hold_ms)
{
    uint32_t threshold;

    if ((tier_flashed & (uint8_t)(1U << bit)) != 0U)
    {
        return;
    }

    /* The menu threshold exists in every image -- the menu itself does -- so its
     * confirmation must too.
     *
     * This used to return early under PANEL_KEY_HAS_RADIO, back when the tier it
     * announced was "the radio toggle" and an image with no radio had no business
     * acknowledging it. The tier is now "the menu opens if you let go", which is
     * true everywhere, so the guard was silently removing the only cue that a
     * hold had reached the threshold -- in the two images that have the fewest
     * other ways to report anything. */
    threshold = (uint32_t)PANEL_KEY_MENU_HOLD_MS;
    if (hold_ms < threshold)
    {
        return;
    }

    tier_flashed |= (uint8_t)(1U << bit);
    LED_Animation_Acknowledge();
}

/* Walk the strip's charge up with the finger.
 *
 * Three things this has to get right, each one a complaint from the bench:
 *
 * No charge under a tap. A short press must not start the ramp at all, or the
 * strip reports a gesture the user did not make. CIRNO_CHARGE_DELAY_MS is the
 * interval below which the press is still unambiguously a tap.
 *
 * Top out below the ceiling. If the hold ramps to full, the release cannot be
 * the brightest moment of the gesture, and holding gives no "this is it".
 * CIRNO_CHARGE_PEAK is level with the menu cursor: clearly charged, visibly not
 * finished.
 *
 * Clamp once the threshold is reached, rather than continuing. Past
 * PANEL_KEY_MENU_HOLD_MS the gesture is decided, and a strip still getting
 * brighter would imply another level exists to reach.
 *
 * The value is a level, not an event: it is pushed on every service pass and
 * cleared on release, so a caller that stops calling releases the strip. */
static void ChargeFromHold(uint32_t hold_ms)
{
    uint32_t span;

    if (hold_ms < (uint32_t)CIRNO_CHARGE_DELAY_MS)
    {
        LED_Animation_SetCharge(0U);
        return;
    }

    span = (uint32_t)PANEL_KEY_MENU_HOLD_MS - (uint32_t)CIRNO_CHARGE_DELAY_MS;
    hold_ms -= (uint32_t)CIRNO_CHARGE_DELAY_MS;
    if (hold_ms >= span)
    {
        LED_Animation_SetCharge((uint8_t)CIRNO_CHARGE_PEAK);
        return;
    }

    LED_Animation_SetCharge((uint8_t)((hold_ms * (uint32_t)CIRNO_CHARGE_PEAK) /
                                      span));
}

/* ---- public --------------------------------------------------------------- */

static uint8_t lighting_confirmed;

uint8_t Panel_Key_ConfirmLighting(void)
{
    if (menu_open || lighting_confirmed || !Key_Input_Active()) return 0U;
    lighting_confirmed = 1U;
    return 1U;
}

void Panel_Key_Init(void)
{
    lighting_confirmed = 0U;
    last_action = PANEL_KEY_ACTION_NONE;
    tier_flashed = 0U;
    blink_left = 0U;
    blink_next_ms = 0U;

    menu_open = 0U;
    menu_cursor = 0U;
    last_short_ms = 0U;
    have_pending_short = 0U;

    /* The stored settings, or the compile-time defaults when there is no valid
     * record. Config_Store_Load() zeroes the struct on failure, so the defaults
     * have to be built explicitly rather than relying on what Load() left. */
    settings_loaded = Config_Store_Load(&settings);
    if (settings_loaded == 0U)
    {
        Config_Store_Defaults(&settings);
        /* The two build options live in led_animation.c (CIRNO_BOOT_PATTERN /
         * CIRNO_BOOT_BRIGHTNESS), and by the time this runs the animation layer
         * has already applied them -- so read them back rather than duplicating
         * the macros here, which would be a second copy that can drift. */
        settings.pattern    = LED_Animation_Pattern();
        settings.brightness = LED_Animation_Brightness();
        settings.touch_locked = (Touch_Input_Locked() != 0U) ? 1U : 0U;
        settings.ble_advertising = 1U;
        settings.usb_personality = (uint8_t)USB_PERSONALITY_DAP_V2;
    }

    /* The watch starts from whatever the animation layer currently holds, which
     * at Init() time is still the compile-time boot value (ApplySettings() runs
     * later). Seeding it here rather than after ApplySettings() means the change
     * ApplySettings() makes is NOT treated as a user edit and therefore does not
     * trigger a write -- re-saving what was just loaded would be a pointless
     * erase on every boot. */
    saved_pattern    = LED_Animation_Pattern();
    saved_brightness = LED_Animation_Brightness();
    save_due         = 0U;
    save_at_ms       = 0U;

    PushMenuDisplay();
}

void Panel_Key_Service(void)
{
    uint32_t now;

    /* READ AND CLEAR, BOTH EDGES, EVERY PASS.
     *
     * This is the whole correctness argument of the module, so it is spelled
     * out. The main loop spins tens of thousands of times per 20 ms key service
     * period. Key_Input_Pressed()/Released() clear themselves on read, so
     * asking on every pass is what makes each edge act exactly once; skipping
     * the ask when nothing looks like it happened (or only asking after some
     * other state says a gesture "should" be in progress) is how a flag ends up
     * being seen by a later pass and turned into a second action. */
    now = LED_Animation_Millis();

    if (Key_Input_Pressed() != 0U)
    {
        tier_flashed = 0U;
    }

    if (Key_Input_Active() != 0U)
    {
        uint32_t hold_ms = Key_Input_HoldMillis();

        AnnounceTier(0U, hold_ms);
        ChargeFromHold(hold_ms);
    }
    else
    {
        /* Released (or never pressed): drop the charge. The release itself is
         * what reaches the ceiling -- see the release branch below -- so
         * clearing here is what makes "finger up" the brightest instant. */
        LED_Animation_SetCharge(0U);
    }

    if (Key_Input_Released() != 0U)
    {
        if (lighting_confirmed)
        {
            lighting_confirmed = 0U;
            return;
        }
        uint32_t hold_ms = Key_Input_HoldMillis();
        uint8_t long_press = (hold_ms >= (uint32_t)PANEL_KEY_MENU_HOLD_MS) ? 1U : 0U;

        tier_flashed = 0U;

        if (long_press != 0U)
        {
            /* Long press: open the menu, or close it if it is already open. In
             * both cases a pending single press is dropped -- the user has
             * moved on to a different gesture, and acting on the abandoned
             * single afterwards would fight the press they just made. */
            {
                uint8_t was_open = menu_open;

                if (was_open != 0U)
                {
                    CloseMenu();
                }
                else
                {
                    OpenMenu();
                }
                /* Closing the menu gets NO acknowledge.
                 *
                 * Acknowledge raises pulse_level to 255 and drags saturation up
                 * with it, so on top of the menu's own saturated colours it
                 * produced a full-strip white flash the instant the menu closed
                 * -- the user saw exactly that ("on leaving the menu every LED
                 * jumps to bright white and fades back"). The close is already
                 * announced by the strip returning to its pattern over the eased
                 * window; a confirmation on top of it is an interruption.
                 *
                 * Opening still acknowledges: there the flash lands on a strip
                 * drawing a dim pattern, which is what makes the mode change read
                 * as deliberate. */
                if (was_open == 0U)
                {
                    LED_Animation_Acknowledge();
                }
            }
        }
        else if (menu_open == 0U)
        {
            /* Short press with the menu closed: the touch lock, unchanged from
             * before the menu existed. This is the one gesture that kept its
             * meaning, because muting the pads is what the button was for. */
            last_action = PANEL_KEY_ACTION_LOCK;
            have_pending_short = 0U;
            /* Confirmed here rather than after the double-press window: with the
             * menu closed there is no second press to wait for, so the pulse
             * lands on the release. */
            LED_Animation_Acknowledge();
            Touch_Input_ToggleLock();
            LED_Animation_SetLocked(Touch_Input_Locked());
            /* Reflect it in the stored state when memory is on, without going
             * through ToggleItem(): the lock is being toggled by its own
             * gesture here, not by the menu, and routing it through the menu
             * path would also re-apply the lock it just set. */
            if (settings.remember_enabled != 0U)
            {
                settings.touch_locked = (Touch_Input_Locked() != 0U) ? 1U : 0U;
                SaveSettings();
            }
        }
        else if (have_pending_short != 0U &&
                 (uint32_t)(now - last_short_ms) <= (uint32_t)PANEL_KEY_DOUBLE_MS)
        {
            /* Second short press inside the window, menu open: a double. It is
             * unambiguous now, so it acts on this release rather than waiting
             * out another window. */
            last_action = PANEL_KEY_ACTION_MENU_TOGGLE;
            have_pending_short = 0U;
            CommitDoublePress();
        }
        else
        {
            /* First short press, menu open. Whether it moves the cursor depends
             * on whether a second press arrives, so it is remembered and
             * resolved below once the window has run out. */
            last_action = PANEL_KEY_ACTION_MENU_MOVE;
            have_pending_short = 1U;
            last_short_ms = now;
            /* No acknowledge for a cursor move -- neither here nor in
             * CommitSinglePress().
             *
             * This gesture's feedback IS the cursor moving, and it used to get
             * two full-strip flashes: one on release and another when the
             * double-press window expired and the move was committed. On the
             * bench that read as "a short press makes every LED blink twice",
             * with no way to tell a move from a toggle.
             *
             * The original reasoning was that the strip stayed silent through
             * the press and then flashed with no finger on the key. That is
             * still true, but the answer is not a flash -- the cursor moving is
             * the announcement, and it lands exactly when the press is resolved.
             * A toggle keeps its acknowledge, because a colour change alone is
             * easy to miss. */
        }
    }

    /* Resolve a single press whose double-press window has expired. This runs
     * on every pass, not only on a release: the window expires with the key up,
     * so nothing else would ever come along to close it. */
    if ((have_pending_short != 0U) &&
        ((uint32_t)(now - last_short_ms) > (uint32_t)PANEL_KEY_DOUBLE_MS))
    {
        have_pending_short = 0U;
        CommitSinglePress();
    }

    ServiceBlinkTrain();

    /* The pads change pattern and brightness without telling this module, so
     * they are observed rather than reported (see the watch block above). This
     * has to run after the key work and before the deferred save, so a change
     * made this pass is already queued when the save timer is checked. */
    WatchAnimationSettings(now);
    ServiceDeferredSave(now);
}

uint8_t Panel_Key_LastAction(void)
{
    return last_action;
}

uint8_t Panel_Key_MenuOpen(void)
{
    return menu_open;
}

uint8_t Panel_Key_MenuCursor(void)
{
    return menu_cursor;
}

const cirno_config_t *Panel_Key_Settings(void)
{
    return &settings;
}

uint8_t Panel_Key_SettingsLoaded(void)
{
    return settings_loaded;
}

void Panel_Key_ApplySettings(void)
{
    /* Called by the boot path after the animation and the touch driver are up
     * but before the main loop starts. The USB personality is deliberately NOT
     * applied here: it has to be chosen before USBFS_Device_Init(), which the
     * caller does through Panel_Key_BootPersonality(). */
    /* A valid record can explicitly disable restore. On dual images Init
     * also ran before the animation layer had its compile-time defaults. */
    if (!settings_loaded || !settings.remember_enabled)
    {
        Config_Store_Defaults(&settings);
        settings.pattern = LED_Animation_Pattern();
        settings.brightness = LED_Animation_Brightness();
        settings.touch_locked = Touch_Input_Locked();
    }
    if (settings.pattern < LED_PATTERN_COUNT)
    {
        LED_Animation_SetPattern(settings.pattern);
    }
    if (settings.brightness <= 3U)
    {
        LED_Animation_SetBrightness(settings.brightness);
    }
    ApplyBleAdvertising();
    ApplyTouchLock();
    saved_pattern = LED_Animation_Pattern();
    saved_brightness = LED_Animation_Brightness();
    PushMenuDisplay();
}

uint8_t Panel_Key_BootPersonality(void)
{
    /* USB enumerates before the main loop runs, so the remembered personality
     * has to be available before Panel_Key_ApplySettings() gets a chance to be
     * called. Returns DAP v2 unless memory is on and says otherwise -- a board
     * that boots into MIDI cannot be debugged with OpenOCD, so the default has
     * to be the probe. */
    if ((settings_loaded != 0U) && (settings.remember_enabled != 0U) &&
        (settings.usb_personality == (uint8_t)USB_PERSONALITY_MIDI))
    {
        return (uint8_t)USB_PERSONALITY_MIDI;
    }

    return (uint8_t)USB_PERSONALITY_DAP_V2;
}

#if defined(MOEPCB_RUNTIME_DEVICE_ID) && defined(MOEPCB_LED_SYNC)
/* USB main-loop only. Snapshot local preferences, never the nearby/preview
 * overlay. A write contains both the snapshot and its replacement, so a pad
 * gesture while the editor is open cannot be silently overwritten. */
static void WebPreferences(uint8_t *p)
{
    p[0] = LED_Animation_Pattern();
    p[1] = LED_Animation_Brightness();
    p[2] = settings.remember_enabled;
    p[3] = settings.ble_advertising;
    p[4] = Touch_Input_Locked();
    p[5] = settings.usb_personality;
}

static uint8_t WebCommit(const uint8_t *request)
{
    uint8_t current[6];
    cirno_config_t next = settings;
    const uint8_t *p = request + 9;
    if (Panel_Key_MenuOpen()) return 2;
    if (request[1] != 0xA5 || request[2] != 1 ||
        p[0] >= LED_PATTERN_COUNT || p[1] > 3 ||
        (p[2] | p[3] | p[4] | p[5]) > 1) return 3;
    WebPreferences(current);
    for (unsigned i = 0; i < 6; ++i)
        if (request[3+i] != current[i]) return 4;
#ifndef REIMU_DUAL_TRANSPORT
    if (p[5] != current[5]) return 3;
#endif
    next.pattern = p[0];
    next.brightness = p[1];
    next.remember_enabled = p[2];
    next.ble_advertising = p[3];
    next.touch_locked = p[4];
    next.usb_personality = p[5]; /* boot only: do not tear down this reply */
    const uint8_t radio_changed = current[3] != p[3];
    if (radio_changed && MoEPCB_BleWchSetAdvertising(p[3]) != 0) return 5;
    if (!Config_Store_Save(&next))
    {
        if (radio_changed) (void)MoEPCB_BleWchSetAdvertising(current[3]);
        return 6;
    }
    settings = next;
    if (LED_Animation_HostPreview() || current[0] != p[0] || current[1] != p[1])
    {
        LED_Animation_SyncClear();
        LED_Animation_SetPattern(p[0]);
        LED_Animation_SetBrightness(p[1]);
    }
    ApplyTouchLock();
    saved_pattern = p[0];
    saved_brightness = p[1];
    save_due = 0;
    return 1;
}

void Panel_Key_Web(const uint8_t *request, uint8_t *out)
{
    out[0] = 0x67;
    out[1] = 1;
    out[2] = request[0] == 0x26 ? WebCommit(request) : 1;
    if (request[0] == 0x27 && LED_Animation_HostPreview())
        LED_Animation_SetPattern(LED_Animation_Pattern());
    WebPreferences(out + 3);
    out[9] = LED_Animation_HostPreview();
    out[10] = USB_Personality_Get();
    out[11] = 4; /* RAM sequence capability */
#ifdef REIMU_DUAL_TRANSPORT
    out[11] |= 1;
#endif
#ifdef MOEPCB_NEARBY
    out[11] |= 2;
#endif
    out[12] = request[0];
}
#endif
