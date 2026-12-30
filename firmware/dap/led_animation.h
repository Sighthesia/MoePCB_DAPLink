#ifndef REIMU_LED_ANIMATION_H
#define REIMU_LED_ANIMATION_H

#include <stdint.h>

/* Runtime pattern selector, the equivalent of the reference's PATTERN_MODE.
 *
 * 0002 Cirduino runs icy sub-mode A, icy sub-mode B and gaming, and cycles them
 * on a rising edge of the skirt touch. LED_Animation_NextPattern() reproduces
 * that three-state cycle; the other four patterns are reachable only through
 * LED_Animation_SetPattern() or -DCIRNO_BOOT_PATTERN. The power-up value comes
 * from -DCIRNO_BOOT_PATTERN (see firmware/Makefile PATTERN=). */
#define LED_PATTERNICY         0U /* dim standby, one LED flares and fades  */
#define LED_PATTERNICY_STEPPED 1U /* same, but levels are held: digital feel */
#define LED_PATTERN_RAINBOW    2U /* slow full-spectrum flow, 6 s a turn    */
#define LED_PATTERN_GAMING     3U /* fast full-spectrum flow, 0.85 s a turn */
#define LED_PATTERN_RIPPLE     4U /* sparkle walking the chain, plus sweep  */
#define LED_PATTERN_STAR       5U /* sparse points on a genuinely dark strip*/
#define LED_PATTERN_STAR_B     6U /* same, but struck points freeze at their
                                   * own brightness until replaced          */
#define LED_PATTERN_COUNT      7U

/* The caller must initialize WS2812 GPIO before this function. It renders and
 * sends the initial frame; the service function is safe to call repeatedly
 * from a cooperative main loop. */
void LED_Animation_Init(void);
void LED_Animation_Service(void);

/* BLE board-to-board base-pattern synchronization.  The shared clock is the
 * local monotonic millisecond clock plus offset_ms; application occurs at the
 * requested future shared frame boundary. */
void LED_Animation_SyncSet(uint8_t pattern, uint8_t brightness, uint16_t seed,
                           int32_t offset_ms, uint32_t shared_frame);
void LED_Animation_SyncClear(void);
uint8_t LED_Animation_SyncActive(void);
uint8_t LED_Animation_SyncEngaged(void);
uint8_t LED_Animation_HostPreview(void);
void LED_Animation_SyncAdjust(int32_t offset);
uint32_t LED_Animation_SyncMillis(void);
uint32_t LED_Animation_SyncFrame(void);
uint32_t LED_Animation_LastSyncFrame(void);


/* Milliseconds off the SysTick the frame clock already runs on. Exposed so
 * other services in the same cooperative loop can pace themselves without
 * opening a second timer -- STK_CTLR's STRE bit must not be disturbed. */
uint32_t LED_Animation_Millis(void);

/* Re-arm the SysTick frame clock after someone else has taken it apart.
 *
 * The USB driver's Delay_Us()/Delay_Ms() reprogram SysTick and stop it; the SDK
 * owns those functions and they will keep doing it. LED_Millis() repairs that
 * lazily, so calling this is not required for correctness -- it exists so a
 * caller that knows it just handed the timer to such code (the USB personality
 * switch, which busy-waits 5 ms holding D+ down) can restore a known state at a
 * known point instead of leaving the first-mover to absorb it.
 *
 * Does not touch elapsed_ms: that is the animation's own monotonic clock and
 * rewinding it would restart frame scheduling. Do not call it from an interrupt. */
void LED_Animation_ResyncTimebase(void);

/* Switch pattern at runtime. Out-of-range values fall back to LED_PATTERNICY. */
void LED_Animation_SetPattern(uint8_t mode);
/* The skirt touch's hook, and the reference's 0 -> 1 -> 2 cycle: icy A, icy B,
 * gaming, back to icy A. rainbow / ripple / the twinklestar sub-modes are not on
 * it -- select those with LED_Animation_SetPattern() or -DCIRNO_BOOT_PATTERN.
 * Call it from the skirt's rising edge and hold the same "only act on the rising
 * edge" flag, so holding the touch fires once instead of cycling continuously. */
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
 * LED_Animation_AddBrightness() cycles 0 -> 1 -> 2 -> 3 -> 0; it is the hook
 * the head touch (PC5) rising edge calls. Unlike the reference's hard switch,
 * the displayed level eases over ~0.3 s of 10 ms frames so all styles share
 * the same continuous transition. Level 1 is the power-up default.
 */
void LED_Animation_SetBrightness(uint8_t level);
void LED_Animation_AddBrightness(void);
uint8_t LED_Animation_Brightness(void);

/* Display state includes temporary controls. Regular getters retain local preferences. */
int LED_Animation_HostControlSet(uint8_t mode, uint8_t level);
uint8_t LED_Animation_DisplayPattern(void);
uint8_t LED_Animation_DisplayBrightness(void);
void LED_Animation_HostLocate(void);
uint8_t LED_Animation_WebSequence(const uint8_t *data);

/* Angry: the global mood overlay, the equivalent of MoePCB::angry(bool). A
 * non-zero value starts a gauge that, while it rises:
 *
 *   - morphs the commanded hue of every LED toward 353 degrees;
 *   - lifts every LED's ACTUAL saturation and brightness to at least the gauge
 *     (the reference's max() on S_raw/V_raw), which is why the change lands
 *     immediately rather than easing in;
 *   - once the gauge is at its ceiling, pulses the strip with the reference's
 *     pulsation sawtooth;
 *   - lights the PA6 backlight for as long as the chest is held.
 *
 * Zero lets the gauge fall back to neutral, which drops the lift and clears the
 * pulse on that frame; the actual values then decay through the normal chase.
 *
 * It is a level, not an event, so the chest touch can hold it -- and no pattern
 * needs to know the mood exists.
 *
 * Deliberate deviation: the reference morphs its commanded hue in place, and
 * the styles that only write a hue on a hit never restore it, so a single chest
 * touch leaves an icy strip permanently magenta. Here each frame's hue comes
 * from the style, so the colour returns once the mood settles. */
void LED_Animation_SetAngry(uint8_t angry);
void LED_Animation_SetRemoteAngry(uint8_t angry);
uint8_t LED_Animation_Angry(void);

/* Touch lock indicator: while non-zero the PA6 backlight stays on, which is the
 * persistent way to tell "the pads are muted" from "the pads are broken". It is
 * OR'ed with anger for the backlight only -- the strip keeps animating, so a
 * locked board still shows what pattern it would return to.
 *
 * The state itself belongs to touch_input.c (touch_input.h); this is the
 * display half, pushed in from the caller that flips the lock. Kept here rather
 * than reading Touch_Input_Locked() inside RenderFrame() so that the animation
 * layer does not depend on the input layer. */
void LED_Animation_SetLocked(uint8_t locked);
uint8_t LED_Animation_Locked(void);

/* Quiet mode: stop the icy style from rolling for new random flares, while a
 * flare already burning still fades out. This is the reference's icy sub-mode
 * C, which is what its MIDI sketch uses for all six LEDs -- the reference's
 * MIDI standby is a still cool base and only a Note On lights anything.
 *
 * The USB-MIDI personality sets this while it is the active personality and
 * clears it on the way back, so the user's chosen pattern survives the switch
 * and only the sparkle rate changes. It affects the icy styles only; the flow
 * patterns have no resting sparkle to suppress. */
void LED_Animation_SetQuiet(uint8_t quiet);
uint8_t LED_Animation_Quiet(void);

/* ---- the panel-key menu overlay -------------------------------------------
 *
 * Six LEDs, four menu items, and the whole vocabulary the menu needs:
 *
 *   every item occupies one LED (0..3) and is lit while the menu is open, so
 *   the strip itself says how many items there are;
 *   the cursor LED is drawn much brighter than the rest, which is the only thing
 *   that moves;
 *   colour says on/off -- green for enabled, red for disabled -- so a glance
 *   reports the state of all four without moving the cursor.
 *
 * The menu is a MODE, not an event: while it is open the selected pattern does
 * not advance underneath it, and RenderFrame() draws the menu in preference to
 * the pattern, the activity gauge and the boot ramp. It sits below acknowledge()
 * only, so a key press still pulses the whole strip as confirmation.
 *
 * Why the animation layer and not panel_key.c: this file owns the pixels, and
 * panel_key.c must not learn about WS2812 ordering, the chase or the snap. The
 * menu pushes a description in (which item is selected, which are enabled) and
 * this file decides what that looks like. Same split as anger and the lock.
 *
 * `items` is the number of LEDs in use; anything from there to
 * WS2812_LED_COUNT is driven dark. `enabled_mask` is one bit per item, bit 0
 * being item 0. Out-of-range cursor values are clamped rather than rejected:
 * the caller is a state machine that can only be wrong in a way that is better
 * shown than asserted. */
void LED_Animation_SetMenu(uint8_t active, uint8_t cursor, uint8_t enabled_mask);
uint8_t LED_Animation_MenuActive(void);

/* Live render telemetry, for the vendor command 0x1B.
 *
 * These are the values LedUpdate() actually draws from, not a reconstruction.
 * Every round of "the breath does not run / the hold does nothing" so far had to
 * be argued from a host harness that reproduces the render path, because there
 * was no way to ask the board what its own gauges were doing. A host harness can
 * only ever prove the code is correct; it cannot show that the board is running
 * that code, and the two failures look identical from the outside.
 *
 * All of these are read-only observations. */
void LED_Animation_DebugState(uint8_t *out14);

/* The last RGB actually written to each LED, 6 x 3 bytes in logical order.
 *
 * The gauges say what the renderer intended; this says what it drew. When the
 * two disagree the fault is in the drawing, and when both are static the fault
 * is upstream -- which is the distinction five rounds of argument kept missing. */
void LED_Animation_DebugPixels(uint8_t *out18);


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
void LED_Animation_SetLocalCharge(uint8_t gauge);
void LED_Animation_SetRemoteCharge(uint8_t gauge);

/* Replay the power-up walk (boot ramp) without a power cycle.
 *
 * The USB personality switch tears the device off the bus and brings it back as
 * a different one, but the strip never stopped animating -- so nothing on the
 * panel says a restart happened. This re-arms the same two-pass walk the board
 * runs at power-up, which is the only cue here that means "something
 * restarted". Takes about 1.2 s (CIRNO_BOOT_FRAMES), during which the pattern
 * does not advance.
 *
 * Safe to call from a main-loop context. It only re-arms a counter; the frame
 * loop does the drawing, so the caller is not blocked. Do not call it from an
 * interrupt. */
void LED_Animation_ReplayBootRamp(void);

/* Peak of the charge while the key is held, before the release takes it to the
 * full confirmation pulse.
 *
 * If the hold ramped all the way to full, the release could not be the brightest
 * moment of the gesture and holding would give no "this is it". Topping out here
 * -- level with the menu cursor: clearly charged, visibly not finished -- makes
 * "finger up" the brightest instant, identical to a short press. */
#ifndef CIRNO_CHARGE_PEAK
#define CIRNO_CHARGE_PEAK 160U
#endif

/* How long the key must be held before charging starts, in milliseconds.
 *
 * A short press must show no charge at all: a ramp appearing under a tap reports
 * a gesture the user did not make. 250 ms is past the point where a tap could
 * still be a tap, and leaves most of the menu threshold for the ramp to climb. */
#ifndef CIRNO_CHARGE_DELAY_MS
#define CIRNO_CHARGE_DELAY_MS 250U
#endif

/* Hold charging: while the panel key is down, a ramp that raises the strip's
 * brightness from where it is to full, ending the moment the key has been held
 * for the menu threshold.
 *
 * `progress` is 0..255 and comes from the caller's own hold timer, so this layer
 * does not need to know how long a "menu press" is -- panel_key.c owns that
 * number and derives the fraction. 0 clears the charge and lets the strip fall
 * back to its pattern; 255 is "fully charged, hold it there until the finger
 * leaves".
 *
 * Why the level is lifted rather than the pattern switched: the press is the
 * same gesture whether the user means to lock the pads, open the menu or abort,
 * and the menu threshold has to be visible without a second renderer. A ramp
 * also gives the press a duration, which is the thing a pure flash cannot do --
 * this is the same shape as the chest pad's anger gauge, and for the same
 * reason: a held input needs held feedback.
 *
 * Only LEDs that are already lit are lifted (the same rule acknowledge() uses),
 * so charging inside the menu does not turn its spare LEDs on. */
void LED_Animation_SetCharge(uint8_t progress);

/* A USB-MIDI Note On: light one LED on the chain immediately and let the
 * selected pattern fade it out. The LED is drawn at random and the hue rotates
 * with the note number, so pressing the same key twice does not land on the
 * same LED in the same colour twice. This is the reference's rainbow(phase,
 * "D") "forced twinkle" (docs/ref/MoePCB, KNMK-0002A_Cirduino_MIDI_Twinkle),
 * driven by a USB-MIDI Note On instead of a touch.
 *
 * It is not a second effect layer: it writes the same flash[] state the icy,
 * rainbow and ripple patterns already draw from, with a twinklestar-specific
 * path because that pattern owns those fields differently. Nothing is cleared,
 * so a stream of notes adds hits rather than replacing them, and the backlight
 * is untouched -- a MIDI chord must not look like the confirmation blink.
 * Non-MIDI images simply never call it. */
void LED_Animation_NoteOn(uint8_t note);

/* Trigger Reimu's signature "Musou Fuuin" (Fantasy Seal / 夢想封印) burst
 * overlay, inspired by KNMK-0008A "Reimuino": Yin-Yang orb white/crimson
 * charge followed by swirling high-saturation danmaku orbs that fade back
 * into the selected pattern (~2.4 s, non-blocking). Called from the Yin-Yang
 * orb touch pad (TC_4 / PC2) rising edge on Reimu. */
void LED_Animation_MusouFuuin(void);

#endif