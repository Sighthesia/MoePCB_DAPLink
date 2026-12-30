#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"
#include "backlight.h"
#ifdef MOEPCB_LED_SYNC
#include "ch32v20x_rcc.h"
#endif

/* Seven patterns on one runtime selector, the equivalent of the reference's
 * PATTERN_MODE. 0002 Cirduino runs icy sub-mode A, icy sub-mode B and gaming and
 * cycles them on a rising edge of the skirt touch; that three-state cycle is
 * what LED_Animation_NextPattern() reproduces. 0001 Fraduino's primary style is
 * rainbow and the Reimu-branch walking ripple and 0005's two twinklestar
 * sub-modes are kept alongside, but those four are reachable only through
 * SetPattern() or -DCIRNO_BOOT_PATTERN -- they are not on the touch cycle. The
 * selector is a variable, not a build flag: LED_Animation_SetPattern() changes it
 * live, and CIRNO_BOOT_PATTERN only picks the power-up value so each pattern can
 * be flashed and looked at on its own.
 *
 * Colour follows MoePCB's two-layer model: a style only ever writes the
 * commanded H/S/V triple, and LedUpdate() chases the actual values from it
 * (H hard-cut, S one tenth per frame, V one thirtieth per frame with a fixed
 * half-step near black). A style that wants a LED to flare instantly snaps the
 * actual value with LedSnap() instead of waiting for the chase. Everything the
 * styles share -- the timebase counters, the mood-overlay hook, the single
 * WS2812_Show() -- lives in LedUpdate(), so no style has to change when one of
 * those is added.
 *
 * Reference:
 * https://github.com/MizuhasiYukkie/MoePCB
 */

#define CIRNO_HUE_STEPS          1536U
#define CIRNO_HUE_DEGREES        360U

/* ---- brightness levels ---------------------------------------------------- */

/* The reference has one four-entry table per style and a runtime 0..3 selector,
 * cycled by brightness_add() on a rising edge of the head touch. Every value in
 * use before this existed corresponds to level 1, so level 1 is the default and
 * the strip looks identical until the level is actually changed.
 *
 * Three of these are the reference's tables verbatim. The icy resting level is
 * not: the reference runs icy at 10 for level 1, this board deliberately sits a
 * notch dimmer at 3, so its table keeps the reference's shape (x0.3) re-anchored
 * on 3. Level 0 landing on 1 is the intended, accepted consequence of the
 * paradigm here -- at the lowest level some styles are nearly invisible, and
 * that is true of the reference too.
 *
 * The ripple has no table of its own in the library; its flash range is this
 * board's own, scaled off the icy twinkle table so all four levels stay
 * consistent with each other. */
static const uint8_t icy_base_table[4] = { 1U, 3U, 6U, 9U };
static const uint8_t icy_flare_table[4] = { 40U, 65U, 165U, 255U };
static const uint8_t rainbow_base_table[4] = { 10U, 25U, 65U, 175U };
static const uint8_t rainbow_twinkle_table[4] = { 40U, 65U, 155U, 255U };
static const uint8_t gaming_value_table[4] = { 25U, 65U, 175U, 250U };
static const uint8_t ripple_flash_min_table[4] = { 18U, 30U, 76U, 117U };
static const uint8_t ripple_flash_max_table[4] = { 36U, 60U, 152U, 235U };

/* twinklestar: the opposite of icy. icy keeps a dim base and flares one LED off
 * it; twinklestar's base is zero at every level, so the strip is genuinely dark
 * and only a random point is ever lit. The odds table is the other half of the
 * idea -- the dimmer the level, the harder a point is to hit. */
static const uint8_t star_base_table[4] = { 0U, 0U, 0U, 0U };
static const uint8_t star_twinkle_table[4] = { 10U, 25U, 75U, 165U };
static const uint8_t star_odds_table[4] = { 200U, 150U, 120U, 100U };

/* Hit colour: 95% warm yellow, 5% blue, saturation pulled back either way.
 * (The reference's comments here are swapped against its code -- they read "95%
 * yellow" on the blue branch and "5% yellow" on the one that assigns a blue hue.
 * The code's behaviour is 95% yellow, and that is what is ported.) */
#define CIRNO_STAR_SATURATION      180U
#define CIRNO_STAR_SAT_DECAY       3U

/* twinklestar sub-mode B (LED_PATTERN_STAR_B): the same style with the
 * reference's miss branch -- V_raw[led] = V_last[led] -- so a struck point is
 * pulled back to the level its last hit drew on every miss and then chased down
 * from there again, instead of fading away. It sits about one chase step under
 * that level, and the next hit replaces it. The roll is four times likelier than
 * A's per-level odds because the level it draws from is a range rather than the
 * top of the table. */
#define CIRNO_STAR_HOLD_ODDS       50U
#define CIRNO_STAR_HUE_MIN_DEG     30U
#define CIRNO_STAR_HUE_SPAN_DEG    30U
#define CIRNO_STAR_BLUE_HUE_MIN_DEG  140U
#define CIRNO_STAR_BLUE_HUE_SPAN_DEG 110U
#define CIRNO_STAR_BLUE_ODDS       5U

/* The activity stages deliberately stay off the tables: masterspark() hardcodes
 * 255 and 80 in the library rather than reading a brightness level, and its job
 * is to be unmissable. Dimming a "the probe is busy right now" signal would
 * defeat the point. */
#define CIRNO_ACTIVITY_HARDCODED 1

/* Resting colour of the strip: a cyan-blue band walked across the chain from
 * 180 to 220 degrees, at a very low value and saturation so the standby reads
 * as a cool near-white with a blue bias rather than a saturated blue.
 *
 * Sparkles deliberately leave this band -- the reference samples 140..250 and
 * sprinkles 5% warm yellow -- so a flare is a different colour from the resting
 * strip on purpose. The ripple's sparkles stay inside the band instead, which
 * is what keeps that pattern reading as one continuous colour. The two flow
 * patterns ignore this band entirely and sweep the whole wheel. */
#define CIRNO_BASE_SATURATION    60U
#define CIRNO_BASE_HUE_DEG       180U
#define CIRNO_BASE_HUE_SPAN_DEG  40U

/* MoePCB::icy sub-mode A: a flare chance of 1 in 200 rolled once per LED per
 * reference frame (the reference invokes icy() in a per-LED loop, so each LED
 * gets its own roll). The base and flare levels come from the tables above.
 *
 * The flare's saturation is the reference's own draw, and its type matters.
 * MoePCB.h declares S[] and S_raw[] as float, so icy()'s random(210,330) is NOT
 * truncated to eight bits: 210..329 goes into S as it is, and update()'s
 * constrain() clamps it to 255 on the next pass. About 62% of blue flares
 * therefore land on exactly 255 and the rest spread over 210..254. Narrowing to
 * uint8_t first -- which is what an earlier porting note in this repository
 * wrongly assumed upstream did -- would wrap 256..329 back to 0..73 and take the
 * colour away instead of pinning it at the top, so the draw is kept in sixteen
 * bits and clamped by hand. */
#define CIRNO_ICY_SAT_MIN        210U
#define CIRNO_ICY_SAT_WIDTH      120U /* random(210,330): 330 excluded        */
#define CIRNO_ICY_SAT_MAX        255U /* update()'s constrain(), not a wrap   */
#define CIRNO_ICY_SAT_DECAY      3U   /* S[] -= 3 per reference frame         */
#define CIRNO_ICY_FLARE_ODDS     200U
#define CIRNO_ICY_HUE_MIN_DEG    140U
#define CIRNO_ICY_HUE_SPAN_DEG   110U /* random(140,250): 250 excluded        */
#define CIRNO_ICY_ACCENT_HUE_DEG 42U
#define CIRNO_ICY_ACCENT_SAT     180U
#define CIRNO_ICY_ACCENT_ODDS    5U /* 5% of 0..99 draws */

/* icy sub-mode B: same style, stepped feel. The hit is four times likelier
 * (1/50), the new level is drawn from the whole base..twinkle range instead of
 * always the top, and the level is held rather than faded -- that freeze is
 * what makes it read as digital rather than organic. */
#define CIRNO_ICY_B_FLARE_ODDS   50U

/* gaming: the bright, fast, fully saturated flow on the fast wheel. One notch
 * above rainbow at the same level, and the counter runs six times quicker
 * (gaming_cnt +6 per frame at the reference's 50 Hz, halved to +3 here so the
 * 0.85 s revolution survives the 100 Hz frame rate). */
#define CIRNO_GAMING_SAT         255U

/* rainbow: the slow full-spectrum flow on the slow wheel, plus the sub-mode A
 * natural twinkle -- a 1-in-250 roll per LED lifts one LED to the twinkle level
 * and snaps it there. The twinkle needs no decay state of its own: the commanded
 * value simply returns to the base level and the update() chase eases it down,
 * which is the whole point of the two layers. */
#define CIRNO_RAINBOW_SAT         255U
#define CIRNO_RAINBOW_TWINKLE_ODDS 250U

/* Phase steps for the two flow patterns. They do not share a number in the
 * library, so they do not share one here either: forcing a single knob on both
 * is what made gaming disagree with 0002A_Basic.
 *
 * rainbow: 60 degrees of hue per LED along the chain, the step 0001 and 0002
 * pass to rainbow() on their 6..7 LED boards (0, 60, 120, 180, 240, 300).
 *
 * gaming: gaming() takes its phase in the fast counter's units, not degrees --
 * cnt_tmp = gaming_cnt - phase_shift, then map(0..255 -> 0..360). 0002A_Basic
 * passes 0, 20, 40, 60, 80, 100, i.e. 20 counter units per LED, about 28
 * degrees each and 141 degrees of wheel across this board's six. That is
 * exactly the reference's own coverage (its 7 LED board has two LEDs at phase
 * 0), so it is kept verbatim rather than widened. */
#define CIRNO_RAINBOW_PHASE_STEP_DEG 60U
#define CIRNO_GAMING_PHASE_UNITS     20U

/* Probe activity (MoePCB::masterspark, three stages).
 *
 * This is the one pattern that carries information rather than decoration: it
 * is driven by real DAP traffic, so the strip says what the probe is doing.
 * Stage selection starts from the reference's gauge split --
 *   gauge 0            -> the selected pattern runs normally
 *   0 < gauge < 40     -> charge: the whole strip winds up to orange
 *   gauge >= 40        -> release: a bright pulse travels the chain and one
 *                         LED is pinned super-bright (hakkero)
 * Once release starts it stays latched until the gauge reaches zero, so the
 * tail cannot switch palettes mid-fade; the overlay itself crossfades against
 * the selected pattern (see AdvanceActivityPresentation).
 *
 * The gauge decays one step per frame, so the strip falls back to the selected
 * pattern about 0.6 s after the last command. TALK_GAIN is set so that a host
 * streaming SWD transfers pins the gauge at its maximum and holds the release
 * stage, while a single stray command only produces a short flare. */
#define CIRNO_ACTIVITY_GAUGE_MAX      60U
#define CIRNO_ACTIVITY_RELEASE_GAUGE  40U
#define CIRNO_ACTIVITY_DECAY          1U
#define CIRNO_ACTIVITY_TALK_GAIN      3U

/* masterspark_charge(): the whole strip ramps to 80 in orange. The reference
 * writes V_raw directly with a 4-level step at 50 Hz; this board keeps the
 * 80-level peak but smooths the ramp at 100 Hz (see the deliberate-deviation
 * block below). */
#define CIRNO_ACTIVITY_CHARGE_VALUE   80U
#define CIRNO_ACTIVITY_CHARGE_SAT     220U
#define CIRNO_ACTIVITY_CHARGE_HUE_MIN 30U
#define CIRNO_ACTIVITY_CHARGE_HUE_SPAN 60U

/* Cooperative charge presentation is deliberately smoother than the reference's
 * masterspark_charge(), which rewrites a random H[] on every LED every frame and
 * steps V_raw by 4 per 50 Hz frame. On the board that reads as a flicker at a
 * low refresh rate; the user asked for a continuous, steady warm-up instead.
 *
 * The charge now uses the same 100 Hz frame clock as every other effect:
 *   - brightness is carried in 1/256 V units and eased toward the gauge target,
 *     so the 100 ms steps in Touch_Input_ChargeLevel() are interpolated every
 *     frame instead of becoming a staircase;
 *   - each LED keeps a fixed warm hue in the reference's 30..90 degree band,
 *     plus a slow spatial wave, so nothing jumps to a new random colour per
 *     frame;
 *   - entering and leaving the activity overlay crossfades over about 160 ms
 *     instead of cutting straight between pattern and charge. */
#define CIRNO_ACTIVITY_CHARGE_SMOOTH_DIV  8U
#define CIRNO_ACTIVITY_CHARGE_MAX_STEP_Q8 512U  /* at most 2 V-levels/frame */
#define CIRNO_ACTIVITY_RELEASE_SMOOTH_DIV 8U
#define CIRNO_ACTIVITY_RELEASE_MAX_STEP_Q8 1024U /* at most 4 V-levels/frame */
#define CIRNO_ACTIVITY_RELEASE_PULSE_WIDTH 8U   /* 8 frames each side of peak */
#define CIRNO_ACTIVITY_CHARGE_WAVE_HALF   40U  /* 0.4 s each way (0.8 s period) */
#define CIRNO_ACTIVITY_CHARGE_WAVE_STEPS  40U  /* ~9 degrees of slow hue drift */
#define CIRNO_ACTIVITY_FADE_STEP          16U  /* 255/16 = 16 frames = 160 ms */

/* masterspark(): one 0.4 s pulse period at 100 Hz (the reference's 20 frames at
 * 50 Hz, doubled to hold the same duration). Per-LED phase offset makes the
 * pulse travel; the reference's one-frame full-bright branches are replaced by
 * a smoothed triangular peak (deliberate deviation, documented above the
 * release renderer). */
#define CIRNO_ACTIVITY_PULSE_PERIOD   40U
#define CIRNO_ACTIVITY_PULSE_BASE     80U
#define CIRNO_ACTIVITY_PULSE_HUE      10U
#define CIRNO_ACTIVITY_PULSE_HUE_MIN  30U
#define CIRNO_ACTIVITY_PULSE_HUE_SPAN 30U

/* hakkero: the one LED that goes super-bright for the whole release. The
 * reference puts it at phase 1 of the wave, i.e. second along the chain. */
#define CIRNO_ACTIVITY_HAKKERO_INDEX  1U
#define CIRNO_ACTIVITY_HAKKERO_VALUE  255U
#define CIRNO_ACTIVITY_HAKKERO_SAT    255U

/* The wave's phase spread. The reference lays these out by hand along the
 * physical chain (0,1,2,3,3,4,5...); this board's logical index already is the
 * chain order, so a linear spread over 0..10 reproduces it. */
#define CIRNO_ACTIVITY_PHASE_MAX      10U
#define CIRNO_CHARGE_HOLD_MAX         (CIRNO_ACTIVITY_RELEASE_GAUGE - 1U)

/* Sparkle ripple. Its flash range lives in the tables above. */
#define CIRNO_FLASH_SATURATION   255U
#define CIRNO_EVENT_MIN_FRAMES   80U
#define CIRNO_EVENT_MAX_FRAMES   160U
#define CIRNO_RIPPLE_STEP_FRAMES 8U
#define CIRNO_RIPPLE_EVENTS      6U
#define CIRNO_SWEEP_HOLD_FRAMES  12U

/* Sparkles and the sweep fade out over three times the original duration:
 * the level drops by one every three frames instead of every frame. */
#define CIRNO_DECAY_STEPS       3U

/* ---- mood overlay: angry ---------------------------------------------------- */

/* MoePCB keeps one gauge per mood and morphs the commanded hue toward that
 * mood's target colour inside update(), which is why "hold the chest and the
 * whole strip goes red" needs no style change at all. Only angry is wired up
 * here -- it is what the chest touch drives. cold / heat / drunk have no input
 * on this board, so they are left out rather than stubbed.
 *
 * Three parts of the reference's anger are reproduced, because each one is
 * visible on its own: the hue morph, the hard lift of the actual S/V values,
 * and pulsation. One part is deliberately not: see the hue note in LedUpdate().
 *
 * Target -7 is the reference's number for drunk and fury alike, i.e. 353
 * degrees: magenta. */
#define CIRNO_ANGRY_TARGET_DEG 353U

/* Gauge steps, per frame. The reference's tail of update() is
 *   rising:  if (FuryGauge + 6) < 255  FuryGauge += 5;   if (FuryGauge < 255) FuryGauge += 1;
 *   falling: if (0 < FuryGauge - 12)   FuryGauge -= 12;  if (0 < FuryGauge)    FuryGauge -= 1;
 * Two things about that. The +5 is a typo -- the guard on the same line tests
 * +6 and the pattern of the other three lines is "bound-check, then move by
 * that much", so 6 is the intended step and is what this file uses.
 *
 * The big step is halved because this board runs at 100 Hz and the reference
 * at 50 Hz, and the pitfall list's rule is to halve any frame count carried
 * over from it. The +1 / -1 pair is not halved: it is not part of the ramp at
 * all but the floor that keeps a gauge moving once the big step's share of the
 * remaining distance has been consumed, and halving 1 gives 0, which would
 * stall the gauge. Net result is +4 per frame and -7 per frame, i.e. about
 * 0.64 s to get angry and 0.36 s to settle, against the reference's 0.85 s and
 * 0.39 s. The rise is a little quicker than the reference because the floor
 * step it cannot give up is now twice as often; the fall lands on it. */
#define CIRNO_ANGRY_RISE_STEP  3U
#define CIRNO_ANGRY_FALL_STEP  6U
#define CIRNO_ANGRY_FLOOR_STEP 1U

/* pulsation: the brightness tremor the reference runs while anger sits at its
 * ceiling. Its update() has
 *   if (250 < FuryGauge) { pulsation += 8; if (160 < pulsation) pulsation = 0; }
 * and subtracts pulsation from every V_raw afterwards, so a fully angry strip
 * sawtooths down by up to 160 levels and snaps back: 21 frames, 0.42 s, 2.4 Hz.
 * The per-frame step is halved here for the same reason every other frame count
 * is -- this board runs at 100 Hz, so +4 restores the same rate (41 frames,
 * 0.41 s; the odd frame is the reset test, which the reference pays too). The
 * 160 ceiling is a level, not a duration, so it is not halved; halving it would
 * halve the depth of the pulse. */
#define CIRNO_PULSATION_ARM_GAUGE 250U
#define CIRNO_PULSATION_STEP      4U
#define CIRNO_PULSATION_MAX       160U

/* The press gauge's rates.
 *
 * ARM MUST BE BELOW THE PEAK THE CALLER ACTUALLY PUSHES.
 *
 * These were written as if the gauge could reach 255, because that is what the
 * anger does. It cannot: panel_key.c pushes at most CIRNO_CHARGE_PEAK (160),
 * because the charge deliberately tops out below the ceiling so the release can
 * be the brightest instant. With ARM at 250 the tremor therefore NEVER armed --
 * press_gauge peaked at 160 and the guard never opened. The effect on the bench
 * was "nothing changed at all", and the host test missed it because the harness
 * called LED_Animation_SetCharge(255) directly, exercising a path the firmware
 * never takes.
 *
 * ARM is now 150, so the tremor arms as the gauge arrives at 160 and holds.
 * Keeping it a named constant rather than inlining 150 is deliberate: the two
 * numbers are coupled, and the assertion in test_led_brightness.py now checks
 * that ARM < CIRNO_CHARGE_PEAK so this cannot silently regress again.
 *
 * Rise: 3/frame, arriving from empty in 85 frames (0.85 s). The anger uses the
 * same number; the press has to be at the ceiling well before
 * PANEL_KEY_MENU_HOLD_MS (1.5 s), because the whole point is that the user can
 * watch it fill and learn where the threshold is without counting.
 *
 * Fall: 10/frame, so a release is felt as a release. The anger falls at 7/frame
 * because a mood lingers; a key press does not.
 *
 * Tremor: the press uses the anger's step (4) and sawtooth ceiling (160), which
 * gives both effects the same 40-frame / 400 ms cycle. Its applied depth is scaled
 * to 100, 100/160 of the press peak (160): the same relative fall from peak, while
 * keeping the long-press signal one brightness tier below anger. The menu uses a
 * full cursor gauge and clamps the tremor at its live breath floor so the selected
 * item stays unmistakable. The old step 2 / depth 24 made a 120 ms shallow flutter;
 * suppressing it in the menu removed all sustained hold feedback there. */
#define CIRNO_PRESS_RISE_STEP       3U
#define CIRNO_PRESS_FALL_STEP       10U
#define CIRNO_PRESS_PULSATION_ARM   150U
#define CIRNO_PRESS_PULSATION_STEP  4U
#define CIRNO_PRESS_PULSATION_MAX   160U
/* How far the tremor pulls DOWN, as a fraction of CIRNO_PRESS_PULSATION_MAX.
 *
 * The anger's own depth (160) would cut a 160-peak gauge to nothing, so it is
 * scaled. But the first scaled value, 100, still dropped the press from V160 to
 * V60 -- a 100-level swing at 100 Hz, which the user described as "stepwise
 * rather than smooth". That is a big amplitude stepping in visible increments;
 * the eye reads the steps because each one is several levels.
 *
 * 56 is roughly a third of the peak. The strip still visibly trembles -- 56
 * levels is far above the ~4 counts of noise on a dark LED -- but each 10 ms
 * step now moves a couple of levels instead of five, so the motion reads as a
 * shimmer rather than as a staircase. */
#define CIRNO_PRESS_PULSATION_DEPTH 56U

/* Deeper inside the menu, where the tremor has to be visible on top of a pixel
 * the breath is already moving. See the subtraction in LedUpdate(). */
/* Tremor depth inside the menu.
 *
 * The cut is press_pulsation * depth * 2 / PULSATION_MAX, i.e. at full phase it
 * subtracts "depth" V-levels. 150 therefore cut 150 V off the cursor, which at a
 * lifted V255 left nothing -- the bench report was "at the top it alternates
 * between off and full brightness", which is the strip being driven to black and
 * back once per cycle.
 *
 * The cursor has a floor at its frozen breath centre (V145), so anything up to
 * ~100 is safe for it, but the OTHER items start their lift from V24 and have no
 * floor -- 150 drove them to 0 as well, and a menu that blinks out is not
 * feedback.
 *
 * 60 is close to the OUTSIDE depth (56) and to the anger's relative depth
 * (160/255 = 63% of a 255 peak). At the cursor's V255 that is a V195..V255 swing
 * on top of the charge; at an idle item's V87 it is V27..V87, which reads as
 * trembling rather than as switching. */
#define CIRNO_PRESS_PULSATION_DEPTH_MENU 60U

/* How far the press slides the menu's hue, in hue steps (0..CIRNO_HUE_STEPS).
 *
 * Small on purpose. The menu's colour IS the on/off indication, so a hold that
 * travelled far would be read as the item toggling. This is enough to be seen as
 * "it moved" next to the brightness climb, and it returns to zero with the lift. */
#define CIRNO_PRESS_HUE_SHIFT 90U

/* ---- acknowledge() ---------------------------------------------------------- */

/* MoePCB::acknowledge() is a blocking call: backlight on, strip cleared, spin
 * 60 ms, backlight off. This firmware also carries a CMSIS-DAP probe on the
 * same cooperative main loop, and 60 ms of busy-wait is 60 ms of dead USB and
 * a host-visible stall on every command. So the same sequence is replayed as a
 * non-blocking state machine, one step per 10 ms frame inside
 * LED_Animation_Service().
 *
 * 60 ms is 6 frames at CIRNO_FRAME_MS. The counter is loaded with one more
 * than that on purpose: RenderFrame() asks "is there a frame left?" before it
 * draws, so counting N down to zero would only ever blank N-1 frames. */
#define CIRNO_ACK_FRAMES 6U

/* Peak of a confirmation pulse.
 *
 * 255 so the pulse is unmistakably brighter than whatever was on screen,
 * including gaming at level 3 (whose base is 250). The per-style ceiling in
 * PulseCeiling() keeps the sum from wrapping; this is the lift, not the value. */
/* The one-shot release/confirm pulse, as a lift strength (full scale).
 *
 * Kept at full scale: the lift it drives is now proportional to each LED's
 * remaining room and suppressed during a mode transition, so the two faults that
 * made it look like "everything jumps to its brightest" are handled where they
 * belong. Reducing this number instead made the release barely brighter than the
 * charge it followed, which removed the point of the confirmation. */
#define CIRNO_PULSE_MAX          255U

/* What a full-strength confirmation adds to a lit LED, in half-levels (400 = 200
 * V). Fixed rather than proportional: see the pulse branch in LedUpdate().
 *
 * Sized so the release is clearly brighter than the charge that preceded it --
 * that difference is the whole point of a confirmation. At 260 the gap measured
 * 19 levels, which is marginal; the charge tops out near CIRNO_CHARGE_PEAK and
 * the pulse has to be visibly above it. */
#define CIRNO_PULSE_MAX_HALF     400U

/* Menu cursor breath: a 2.4 s triangle, CIRNO_MENU_BREATH_DEPTH above the cursor
 * level at the peak. Slow enough to be a breath, and deeper than the chase step
 * so it survives being smoothed. */
#define CIRNO_MENU_BREATH_FRAMES 240U
/* The cursor's breath amplitude, in levels above CURSOR_VALUE.
 *
 * 40 was measured on the board (menu_breath ran the full 0..40, so the mechanism
 * worked) and was still reported as "the selected item does not breathe". The
 * reason is contrast, not motion: 40 levels on a 160 base is a 25% change, and
 * the neighbouring items sit at 24, so the eye reads the cursor as "on" the whole
 * time and never sees it move. 90 gives a 160..250 swing, which is a change of
 * more than half again and cannot be mistaken for a steady light. */
#define CIRNO_MENU_BREATH_DEPTH  110U

/* Frames of eased hue after a key release or a menu open/close.
 *
 * This has to cover the BRIGHTNESS settle, not just the hue: the chase takes a
 * full menu value (V160..V200) down to a pattern's resting V3 in roughly 60
 * frames, because below V16 it can only step one half-level per frame. A 24-frame
 * hue ease therefore finished its work while the level was still most of the way
 * up, and the eye read the remaining fall as "the colour changed instantly and
 * then the light faded" rather than as one transition. 64 frames covers the
 * whole settle. */
#define CIRNO_HUE_EASE_FRAMES    64U

/* Largest hue step the ease may take in one frame. 24 steps at 100 Hz crosses the
 * full wheel in ~64 frames, i.e. exactly the ease window -- so a transition can
 * always finish, but never arrives in a single jump. */
#define CIRNO_HUE_EASE_MAX_STEP  24

/* Brightness ease during a menu transition: 510 half-levels (the full range) must
 * fit inside CIRNO_HUE_EASE_FRAMES (64), so the divisor is 8 and the per-frame cap
 * is 8 half-levels. Fixed in both directions on purpose -- see the step in
 * LedUpdate(). */
#define CIRNO_VAL_EASE_DIV       8U
#define CIRNO_VAL_EASE_MAX_STEP  8U

/* Frames for which a brightness change runs the chase on every board frame
 * even for the 50 Hz-gated styles (icy / STAR-B). Without this the fade would
 * advance on only every other frame while those styles hold the off beat, and
 * the brightness transition would feel slower and less fluid than the other
 * effects -- exactly the mismatch the user asked to avoid. */
#define CIRNO_BRIGHTNESS_EASE_FRAMES 32U

/* The most a confirmation may ADD to a lit LED, in half-levels (200 = 100 V).
 *
 * An absolute level is wrong here -- see the addition in LedUpdate() -- and a
 * proportional one is also wrong (a V3 resting pixel would gain nothing). A
 * bounded addition is the only shape that answers both: everything lit gets
 * visibly brighter, and what was almost dark stays almost dark.
 *
 * Sized against the panel's real range: the release pulse is 255 and the charge
 * peak 160, so at full strength this adds 100 V. On the icy rest (V3) that is
 * V103, which is visible without pretending to be a full-brightness flash; on
 * the cursor (V145) it reaches the ceiling, which is the point. */
#define CIRNO_LIFT_MAX_ADD       200U

/* Menu overlay appearance.
 *
 * The menu has to be readable at arm's length on a 6-LED strip that normally
 * rests at V3, so its dim state is well above that -- it is a mode the user
 * asked for, not something that should look like the idle strip. Three levels,
 * not two, because they answer three different questions:
 *
 *   item exists   CIRNO_MENU_IDLE_VALUE on, off/dim if the item is off
 *   item is on    green instead of red (CIRNO_MENU_ON_HUE / _OFF_HUE)
 *   cursor here   CIRNO_MENU_CURSOR_VALUE, much brighter than the rest
 *
 * Green/red rather than "lit/unlit" for the on/off channel: a dark LED cannot
 * carry a state at all (it reads as "the strip is off"), and the two colours
 * are distinguishable on a WS2812 whose green channel is the most efficient.
 *
 * Red is 0 degrees and green is 120 degrees, the two hues furthest apart in
 * perceptual distance from each other and from the icy blue the board normally
 * rests at -- so neither the cursor moving nor the pattern underneath is
 * confusable with a state change. */
#define CIRNO_MENU_OFF_HUE_DEG   0U    /* red: item disabled   */
#define CIRNO_MENU_ON_HUE_DEG    120U  /* green: item enabled  */
#define CIRNO_MENU_IDLE_VALUE    24U   /* non-cursor item, lit */
/* The cursor's base level. It was 160, and with a 90-level breath on top the
 * cursor spent most of the cycle in the top third of the range where the eye
 * cannot tell 200 from 250 -- the user reported the breath as invisible ("too
 * bright to see"). Lowering the base gives the breath somewhere to travel: the
 * cursor now runs V90..V200, which is a visible swing, while still standing far
 * above the idle items at V24. */
#define CIRNO_MENU_CURSOR_VALUE  90U   /* the one the cursor is on */
#define CIRNO_MENU_SAT           255U
#define CIRNO_MENU_ITEMS         4U

/* Ceiling for the press lift: 255, and nothing style-specific.
 *
 * The lift is added to the ACTUAL value in LedUpdate(), so the only real
 * constraint is that the sum cannot wrap; it is computed in uint16 and clamped
 * here. It must never be clamped to something the running pattern would draw:
 * an earlier version capped it at icy's flare table (65 at level 1) while the
 * menu's cursor sits at 160, so every confirmation CLAMPED DOWN and squashed the
 * menu to a flat value. A lift that darkens is not a lift. */
#define CIRNO_PULSE_CEILING 255U    /* one LED per item, see panel_key.h   */

/* Boot ramp, two passes along the chain. The strip comes up dark; the first
 * pass lights each LED to a neutral highlight, one after another, until the
 * whole chain is lit; the second pass walks the same order again and settles
 * each LED down into the colour the selected pattern rests at. The pattern
 * starts once the last LED of the second pass has arrived. Without a boot stage
 * the first sparkle is seconds away (event_wait counts down at 100 fps) and the
 * strip looks frozen to anyone watching right after power-up.
 *
 * The reference also comes up from black rather than from a colour: begin()
 * clears the strip and zeroes V/V_raw, then update() chases its way up. What it
 * does not do is sequence the six LEDs -- they all climb together. Sequencing
 * them is the board-side refinement: it reads as "the strip is waking up"
 * instead of six LEDs popping on at their resting level. The second pass is
 * what makes the resting colour arrive as a transition instead of as a jump,
 * which matters most for the dim icy default: the highlight has to come *down*
 * to V3 or the hand-over is a hard cut.
 *
 * An earlier version of this was a white-dot wipe that only wrote cmd_val (90)
 * and let the chase carry it. That never got anywhere -- the chase moves half a
 * level per frame near black and a dot only owns two frames -- so the marker
 * peaked at V4/255 and the wipe ended by dragging the whole strip back to black
 * for another six frames. Writing the ramped triple and snapping it is how the
 * reference's own instant styles (breath, masterspark) reach a value, and it
 * makes the boot cost a fixed number of frames no matter how bright the
 * selected pattern is. */
#define CIRNO_BOOT_STAGGER       3U  /* frames until the next LED starts (30 ms) */
#define CIRNO_BOOT_RAMP          8U  /* frames a LED takes to cover one leg (80 ms) */

/* Highlight of the first pass: unsaturated, and deliberately short of 255. The
 * resting level of the default pattern is V3, so 160 is already fifty times it
 * and reads as "the strip is on" -- taking it to full white would be the one
 * thing on this board bright enough to be unpleasant in a dark room, on every
 * single power-up. Raise it here if that is wanted; nothing else depends on the
 * number.
 *
 * It is a floor, not a fixed value: a pattern that rests above it keeps its own
 * level so the second pass never has to brighten on its way to the resting
 * colour. Only gaming at level 3 (V250) is in that class today. */
#define CIRNO_BOOT_HIGHLIGHT     160U

/* One pass along the chain. The +1 is the frame after the last LED has arrived,
 * which is what lets the second pass start from an all-highlight strip. */
#define CIRNO_BOOT_ROUND         \
    ((WS2812_LED_COUNT - 1U) * CIRNO_BOOT_STAGGER + CIRNO_BOOT_RAMP + 1U)
#define CIRNO_BOOT_FRAMES        (2U * CIRNO_BOOT_ROUND)

/* Pattern selected at power-up. This is a build-time choice only so each mode
 * can be flashed and looked at on its own; the live value is a runtime variable
 * and LED_Animation_SetPattern() changes it without a rebuild. Override with
 * -DCIRNO_BOOT_PATTERN=n. */
#ifndef CIRNO_BOOT_PATTERN
#define CIRNO_BOOT_PATTERN      LED_PATTERNICY
#endif

/* Brightness level at power-up, 0..3. Build-time only, for the same reason as
 * CIRNO_BOOT_PATTERN: so each level can be flashed and looked at on its own.
 * Level 1 is the default because every value the firmware used before the
 * tables existed was the reference's level-1 number. Override with
 * -DCIRNO_BOOT_BRIGHTNESS=n. */
#ifndef CIRNO_BOOT_BRIGHTNESS
#define CIRNO_BOOT_BRIGHTNESS    1U
#endif

#define CIRNO_FRAME_MS           10U

/* WCH's QingKe V4 SysTick (STK_CTLR, bit 3 = STRE) must have auto-reload
 * enabled. With STRE = 0 the up-counter keeps counting past CMP instead of
 * wrapping to 0, so CNTIF latches exactly once and any poll-based timebase
 * stalls on its first frame. Rewriting CMP does not restart a counter that is
 * already running; only STK_CTLR bit 5 (INIT) reloads CNT.
 * Evidence: the SDK's RT-Thread, FreeRTOS and LiteOS-m ports all use
 * CTLR = 0xF (STRE | STCLK | STIE | STE) and their tick handlers only clear
 * SR, never rewrite CMP. SDK reference:
 * https://github.com/openwch/ch32v20x
 * Register reference: QingKe V4 Microprocessor Manual, System Timer chapter.
 */
#define CIRNO_SYSTICK_STRE   (1U << 3)
#define CIRNO_SYSTICK_STE    (1U << 0)

/* STK_CTLR bit 2 (STCLK) is 0, so the timebase is HCLK/8: 12 MHz at 96 MHz. */
#define CIRNO_TICKS_PER_MS  (SystemCoreClock / 8000U)
#define CIRNO_SYNC_TICKS_PER_MS (SystemCoreClock / 8000U)

/* Chain position survey: light selected physical slots at full white. A slot
 * that stays dark is a hardware fault rather than a mapping problem.
 * Build with -DCIRNO_LED_DIAG to enable; never ship this mode. Define
 * CIRNO_LED_DIAG_SLOTS as a comma-free list of physical indices to override the
 * default survey, e.g. -DCIRNO_LED_DIAG_SLOTS=0 for a single-LED test. */
#ifdef CIRNO_LED_DIAG
#ifdef CIRNO_LED_DIAG_SLOTS
static const uint8_t cirno_diag_slots[] = { CIRNO_LED_DIAG_SLOTS };
#else
static const uint8_t cirno_diag_slots[] = { 0U, 2U, 5U };
#endif
#endif

static uint16_t random_state;

/* ---- two-layer colour, MoePCB update() model ----------------------------- */

/* Commanded values. A style overwrites these freely every frame and never
 * looks at them again. */
static uint16_t cmd_hue[WS2812_LED_COUNT];
static uint8_t cmd_sat[WS2812_LED_COUNT];
static uint8_t cmd_val[WS2812_LED_COUNT];

/* Actual values. Only LedUpdate() moves these, plus an explicit LedSnap() from
 * a style that needs an instant hit. V is kept in halves: the reference chases
 * V_raw by (V - V_raw) / 30 and then steps by 0.5 per frame near black, and
 * neither a division nor a half step fits a uint8_t. */
static uint16_t raw_hue[WS2812_LED_COUNT];
static uint8_t raw_sat[WS2812_LED_COUNT];
static uint16_t raw_val_half[WS2812_LED_COUNT];

/* Set by a style on the frame it starts a flare, so LedUpdate() snaps instead
 * of chasing. A flare that waits for the chase would climb for a third of a
 * second and read as a swell rather than a sparkle. */
static uint8_t snap_pending[WS2812_LED_COUNT];

/* Set alongside snap_pending when the snap must land on ZERO rather than on the
 * commanded value. LedSnap() jumps to cmd_val; the menu's departing cursor needs
 * to go dark immediately even though cmd_val for that item is still 24 (it is an
 * idle item, not an off one). */
static uint8_t snap_to_zero[WS2812_LED_COUNT];

/* Per-style state. */
static uint8_t flash[WS2812_LED_COUNT];
static uint16_t flash_hue[WS2812_LED_COUNT];
static uint8_t flash_sat[WS2812_LED_COUNT];
static uint8_t boot_frames;
static uint8_t icy_last_led;
static uint8_t flare_phase;

/* The reference's V_last[]: the level an icy hit last produced, which sub-mode B
 * restores on every miss. Written by both icy sub-modes (the reference writes it
 * in both) and by a Note On, so a note becomes a held level rather than being
 * overwritten by the next miss. */
static uint8_t icy_last_value[WS2812_LED_COUNT];

/* ICY and STAR-B advance their S/V chase on alternate output frames. */
enum { CHASE_NORMAL, CHASE_REFERENCE, CHASE_HOLD };
static uint8_t reference_chase;
/* Eight fractional bits preserve the reference's proportional fade near V16. */
static uint8_t value_fraction[WS2812_LED_COUNT];
static uint8_t saturation_fraction[WS2812_LED_COUNT];

/* twinklestar sub-mode B's V_last[]: the level each point was last struck at.
 * A miss writes it into the actual value and lets the chase take it down from
 * there, which is what holds the point near its hit. */
static uint8_t star_hold_value[WS2812_LED_COUNT];
static uint16_t star_hit_sat_value[WS2812_LED_COUNT];
static uint8_t star_hit_sat_pending[WS2812_LED_COUNT];

/* Runtime pattern selector, the equivalent of the reference's PATTERN_MODE.
 * 0002 Cirduino cycles 0/1/2 on a rising edge of the skirt touch; this board
 * has seven modes, and the skirt touch (PA4) reaches this through
 * LED_Animation_NextPattern(). */
static uint8_t pattern_mode;

/* Quiet mode: suppress the icy style's random flare while it is set.
 *
 * The reference's MIDI sketch (KNMK-0002A_Cirduino_MIDI_Twinkle) calls
 * icy(LED, C) for all six LEDs, and C is the sub-mode that skips the
 * random(0,250) roll entirely -- so the reference's MIDI standby is a still
 * cool base with nothing flaring, and only a Note On puts light on the strip.
 * (The sketch also never calls MoePCB_Task(), so in practice nothing moves at
 * all; the intent is what is ported here.)
 *
 * This board keeps one pattern selector shared by both USB personalities, so
 * the MIDI personality asks for the same stillness through this flag instead
 * of hijacking pattern_mode: the user's chosen pattern survives, and what
 * differs is only whether the style rolls for a sparkle. */
static uint8_t quiet_mode;

/* Runtime brightness level 0..3, the equivalent of the reference's _brightness.
 * Its tables are at the top of the file. Unlike the reference's member, which
 * has no initialiser at all and whatever begin() leaves in RAM, this one is
 * given an explicit default. */
static uint8_t brightness;

/* Anger gauge, the equivalent of the reference's FuryGauge: 0 is neutral, 255
 * is the whole strip at hue 353. Driven by LED_Animation_SetAngry(), which the
 * chest touch holds and releases, and walked in LedUpdate() so the ramp is
 * visible rather than a jump. fury_active is the reference's angly_flag, kept
 * separate from the gauge so that releasing the chest starts a fall instead of
 * instantly cancelling one. */
static uint8_t fury_gauge;
static uint8_t fury_active;
static uint8_t local_fury_active;
static uint8_t remote_fury_active;

static void UpdateFuryActive(void)
{
    fury_active = (local_fury_active || remote_fury_active) ? 1U : 0U;
}

/* Touch lock state, mirrored here so RenderFrame() can light the backlight
 * without knowing anything about the touch driver: led_animation.c is the layer
 * *below* touch_input.c and must never include it. The owner of the lock
 * (touch_input.c, driven by the key) pushes the state in through
 * LED_Animation_SetLocked() whenever it changes.
 *
 * Only the backlight reads it. The strip keeps animating under a lock on
 * purpose: a dark strip would be a second, ambiguous signal ("asleep? dead?")
 * and the lock is about the pads, not about the lights. */
static uint8_t lock_indicator;

/* Menu overlay state, pushed in by panel_key.c. See LED_Animation_SetMenu().
 *
 * Kept as three plain bytes rather than a pointer to the caller's state so the
 * render path never depends on the caller's storage lasting -- panel_key.c may
 * be re-entered (or its statics reset) between the push and the frame, and a
 * half-updated view of the menu is worse than a stale one. */
static uint8_t menu_active;
static uint8_t menu_cursor;
static uint8_t menu_enabled_mask;

/* The reference's pulsation gauge: a sawtooth subtracted from the actual value
 * of every LED while anger holds at its ceiling. See CIRNO_PULSATION_*. */
static uint8_t pulsation;

/* Frames of the acknowledge() sequence still to be drawn, 0 when idle. See
 * CIRNO_ACK_FRAMES for why the initial load is one more than that. */
/* Breath clock for the menu cursor, stepped in LedUpdate() like the other
 * shared timebases. */
static uint8_t breath_cnt;

/* The press lift: pulse and hold charge, and the max of the two for this frame.
 *
 * Applied to raw_val_half in LedUpdate() -- the ACTUAL layer, after the chase --
 * not to cmd_val[]. cmd_val is a target the chase walks toward over ~30 frames,
 * so a confirmation written there arrives far too late to read as a response.
 * See the comment at the point of use. */
/* The press gauge, the chest pad's anger applied to the panel key.
 *
 * press_target is pushed in by panel_key.c (0 while the key is up, climbing to
 * 255 while it is held); press_gauge chases it at CIRNO_PRESS_RISE_STEP per
 * frame and press_pulsation sawtooths once the gauge arrives, exactly as
 * fury_gauge/pulsation do for the chest. Splitting target from gauge is what
 * lets the release fall smoothly instead of snapping to zero, and it is the same
 * split the anger uses.
 *
 * pulse_level survives only for the one-shot release flash: a release is an
 * event, not a held state, so it decays on its own clock the way it always did.
 * press_lift is the max of the two for the current frame. */
static uint8_t press_target;     /* 0..255, pushed in by panel_key.c          */
static uint8_t press_gauge;      /* 0..255, chased toward press_target        */
static uint8_t press_pulsation;  /* tremor at the ceiling, 0..PRESS_PULSATION_MAX */
static uint8_t pulse_level;      /* one-shot release flash, decaying           */
static uint8_t pulse_phase;      /* decay phase for the release flash          */
static uint8_t press_lift;       /* max(gauge, pulse) for the current frame    */
static uint8_t menu_breath;   /* cursor breath offset, 0..CIRNO_MENU_BREATH_DEPTH */

/* Frames remaining of the eased hue transition that follows a key release.
 *
 * Hue is cut, not eased, everywhere else in this file -- the reference does the
 * same, and the colour band of the icy pattern depends on it. The release is the
 * one place where a cut looks wrong: the strip has just been lifted to the
 * pulse's saturation at the pattern's hue, and dropping the hue in the same
 * frame the brightness starts falling reads as two separate events. Easing the
 * hue over the first part of the fade makes it one event.
 *
 * Armed only by LED_Animation_Acknowledge(), i.e. only by a panel gesture, so
 * pattern changes keep their cut. */
static uint8_t hue_ease_frames;
static uint8_t brightness_ease_frames;

/* Frames remaining of a menu OPEN or CLOSE transition.
 *
 * Separate from hue_ease_frames, which is also armed by a plain confirmation on
 * release. The press lift is suppressed only during a mode change -- there the
 * background is still the old mode's value, so a lift adds to a level that is
 * about to fall. A plain confirmation has no mode change behind it and must still
 * be felt: gating it on hue_ease_frames silenced every short-press confirmation,
 * leaving the strip visibly unaffected. */
static uint8_t menu_transition;

/* The last RGB actually handed to the strip, per LED.
 *
 * Every previous attempt to explain "the strip does not do X" argued from the
 * gauges. A gauge is an input to the drawing; the pixel is the drawing. When the
 * two disagree -- gauge moving but the strip looking static -- the fault is in
 * the render, and when the gauge is static the fault is upstream. Keeping the
 * drawn bytes is the only way to tell which, from outside the board. */
static uint8_t drawn_rgb[WS2812_LED_COUNT * 3U];

/* Shared timebase counters, stepped inside LedUpdate() exactly as the library
 * does it in its own update().
 *
 * rainbow_cnt is the slow colour-wheel position, held in hue steps with eight
 * fractional bits so the 0.6 degree per frame step stays exact. gaming_cnt is a
 * uint8_t on purpose: the reference relies on it wrapping at 256, and that wrap
 * is also why the "multiply the step" trick silently breaks there. */
static uint32_t rainbow_cnt_q8;
static uint8_t gaming_cnt;
static uint8_t general_cnt;

/* Probe activity gauge and the charge ramp it drives. See the activity block in
 * the constants above for the stage thresholds. */
static uint8_t activity_gauge;
static uint8_t local_charge_gauge;
static uint8_t remote_charge_gauge;

/* Activity presentation state. The activity stage renders into its own target
 * arrays instead of cmd_* so RenderFrame() can keep rendering the selected
 * pattern underneath; LedUpdate() blends the two RGB outputs with
 * activity_mix. That gives the charge effect a real crossfade in both
 * directions, and lets the normal pattern keep its own chase state while the
 * overlay is visible. */
static uint16_t activity_hue[WS2812_LED_COUNT];
static uint8_t activity_sat[WS2812_LED_COUNT];
static uint8_t activity_val[WS2812_LED_COUNT];
static uint8_t activity_mix;
static uint8_t activity_release_latched;
static uint16_t activity_level_q8[WS2812_LED_COUNT];

/* Ripple state, only live in LED_PATTERN_RIPPLE. */
static uint8_t decay_phase;
static uint8_t event_wait;
static uint8_t ripple_head;
static uint8_t ripple_direction;
static uint8_t ripple_remaining;
static uint8_t ripple_wait;
static uint8_t ripple_events;
static uint8_t sweep_active;
static uint8_t sweep_index;
static uint8_t sweep_wait;
static uint32_t elapsed_ms;
static uint32_t next_frame_ms;

/* TIM5 supplies a free-running 32-bit 1 MHz clock in BLE images. Its counter
 * wraps after 71.6 min; the cooperative renderer polls each pass, so unsigned
 * deltas remain unambiguous. TIM5 is not otherwise owned by this firmware. */
static uint32_t sync_clock_last_ticks;
static uint32_t sync_clock_ms;
static uint32_t sync_clock_remainder;
static uint32_t sync_ticks_per_ms;
static uint8_t sync_clock_ready;
static uint8_t sync_clock_valid;
static struct {
    uint32_t apply_frame;
    uint32_t phase_frame;
    uint32_t rendered_frame;
    int32_t offset_ms;
    uint16_t seed;
    uint8_t pattern;
    uint8_t brightness;
    uint8_t pending;
    uint8_t active;
} sync_animation;
static uint8_t skip_ws2812_show;
/* Kept outside MOEPCB_LED_SYNC so the read-only host harness can compile the
 * always-declared SyncSet() entry point. They cost three bytes when the macro
 * is off and are never used by the non-sync renderer. */
static uint8_t sync_local_saved;
static uint8_t sync_local_pattern;
static uint8_t sync_local_brightness;
static uint8_t host_control_active, local_pattern, local_level, locate_frames;
static void EndHostPreview(void);

/* ---- frame pacing -------------------------------------------------------- */

#ifdef MOEPCB_LED_SYNC
static void LED_SyncClockInit(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t pclk1;
    uint32_t timer_clock;

    RCC_GetClocksFreq(&clocks);
    pclk1 = clocks.PCLK1_Frequency;
    timer_clock = ((RCC->CFGR0 & RCC_PPRE1) == RCC_PPRE1_DIV1)
                      ? pclk1
                      : pclk1 * 2U;
    if (timer_clock == 0U)
    {
        timer_clock = SystemCoreClock;
    }

    /* TIM5 is the D8W-only 32-bit general timer. Set a 1 MHz free-running
     * counter: at 96 MHz SYSCLK the APB1 prescaler is /2, so the timer kernel
     * runs at 96 MHz and PSC=95 yields exactly 1 MHz. */
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM5, ENABLE);
    TIM5->CTLR1 = 0U;
    TIM5->PSC = (uint16_t)(timer_clock / 1000000U - 1U);
    TIM5->ATRLR_R32 = 0xFFFFFFFFUL;
    TIM5->CNT_R32 = 0U;
    TIM5->SWEVGR = 1U;
    TIM5->INTFR = 0U;
    TIM5->CTLR1 = 1U; /* CEN */
    sync_ticks_per_ms = 1000U;
    sync_clock_last_ticks = TIM5->CNT_R32;
    sync_clock_ms = 0U;
    sync_clock_remainder = 0U;
    sync_clock_ready = 1U;
    sync_clock_valid = 1U;
}
#endif

static void LED_TickStart(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = CIRNO_TICKS_PER_MS - 1U;
    SysTick->CTLR = CIRNO_SYSTICK_STRE | CIRNO_SYSTICK_STE;
}

static uint32_t LED_Millis(void);
static void ApplyPendingSyncAtFrame(uint32_t shared_frame);

/* Read TIM5's free-running 32-bit 1 MHz counter. TIM5 is D8W-specific and
 * unused by the runtime; unlike SysTick it is not borrowed by USB delay calls. */
uint32_t LED_Animation_SyncMillis(void)
{
#ifdef MOEPCB_LED_SYNC
    if (sync_clock_valid == 0U)
    {
        return LED_Millis();
    }
    uint32_t ticks = TIM5->CNT_R32;
    uint32_t delta = ticks - sync_clock_last_ticks;
    uint32_t sum = delta + sync_clock_remainder;

    sync_clock_last_ticks = ticks;
    sync_clock_ms += sum / sync_ticks_per_ms;
    sync_clock_remainder = sum % sync_ticks_per_ms;
    return sync_clock_ms;
#else
    return LED_Millis();
#endif
}

uint32_t LED_Animation_SyncFrame(void)
{
    return (LED_Animation_SyncMillis() + (uint32_t)sync_animation.offset_ms) /
           CIRNO_FRAME_MS;
}

uint8_t LED_Animation_SyncActive(void)
{
    return sync_animation.active;
}

#if defined(MOEPCB_NEARBY) || defined(MOEPCB_LED_SYNC)
uint8_t LED_Animation_SyncEngaged(void)
{
    return sync_animation.active || sync_animation.pending;
}

uint8_t LED_Animation_HostPreview(void) { return host_control_active; }

void LED_Animation_SyncAdjust(int32_t offset)
{
    if (sync_animation.active) sync_animation.offset_ms = offset;
}
#endif

/* Count local UI ticks by polling SysTick. Kept as-is for legacy gestures; the
 * BLE shared phase uses the independent mcycle-based clock above. */
static uint32_t LED_Millis(void)
{
    /* Delay_Us() in the USB driver reprograms and then disables SysTick, so
     * re-arm whenever it left the counter stopped. */
    if ((SysTick->CTLR & CIRNO_SYSTICK_STE) == 0U)
    {
        LED_TickStart();
    }
    if ((SysTick->SR & 1U) != 0U)
    {
        SysTick->SR = 0; /* STK_SR.CNTIF is cleared by writing 0 */
        ++elapsed_ms;
    }
    return elapsed_ms;
}

/* ---- colour -------------------------------------------------------------- */

/* 16-bit maximal-length Fibonacci LFSR, taps x^16 + x^14 + x^13 + x^11 + 1
 * (measured period 65535, which is the theoretical maximum for 16 bits).
 *
 * The previous feedback, bit0 ^ bit1, was a two-tap shift register: its period
 * was 255 and its output range excluded 0 entirely, so every "random() % N == 0"
 * roll (the icy flare chance, the ripple event timer) was unsatisfiable and the
 * strip sat at its resting colour forever. */
/* 16-bit murmur3 finalizer.
 *
 * Fibonacci LFSR states are linearly related -- the next state is the current
 * one shifted left -- so consuming a variable number of draws per frame drags
 * the sample point along with the event rate. Measured on the icy roll: every
 * flare burned two extra draws for its hue, which pulled the hit density down
 * to 0.38% against an ideal 0.50%. Mixing the output restores it to 0.487%.
 *
 * Every step here is invertible (odd multiplies and right shifts), so this is a
 * bijection and the LFSR's full period survives. The one value it can never
 * produce is 0, which costs the 1-in-200 rolls a single candidate out of 327. */
static uint16_t MixRandom(uint16_t value)
{
    value ^= (uint16_t)(value >> 7U);
    value = (uint16_t)((uint32_t)value * 0x9E5BU);
    value ^= (uint16_t)(value >> 9U);
    value = (uint16_t)((uint32_t)value * 0x85E9U);
    value ^= (uint16_t)(value >> 8U);
    return value;
}

static uint16_t NextRandom(void)
{
    uint16_t feedback = (uint16_t)(((random_state >> 15U) ^
                                    (random_state >> 13U) ^
                                    (random_state >> 12U) ^
                                    (random_state >> 10U)) & 1U);

    random_state = (uint16_t)((random_state << 1U) | feedback);
    return MixRandom(random_state);
}

static uint16_t HueFromDegrees(uint32_t degrees)
{
    return (uint16_t)((degrees * CIRNO_HUE_STEPS) / CIRNO_HUE_DEGREES);
}

/* Inherent hue for a resting slot: spread across the cyan-blue band. */
static uint16_t CirnoBaseHue(uint8_t index)
{
    return HueFromDegrees(CIRNO_BASE_HUE_DEG +
                          ((uint32_t)index * CIRNO_BASE_HUE_SPAN_DEG) /
                              (WS2812_LED_COUNT - 1U));
}

/* Sparkles stay inside the same band so the strip never shifts off-colour. */
static uint16_t CirnoSparkleHue(void)
{
    return HueFromDegrees(CIRNO_BASE_HUE_DEG +
                          (NextRandom() % (CIRNO_BASE_HUE_SPAN_DEG + 1U)));
}

/* Reduce a difference into 0..period-1.
 *
 * C's % keeps the dividend's sign, so (uint8_t)((counter - phase) % period)
 * turns a negative difference into a huge value -- 0-4 mod 40 becomes 252, not
 * 36 -- and the branch it guards never fires. Python's % is floor-based and
 * non-negative, so a Python check of this arithmetic will happily disagree with
 * the firmware. Normalise before narrowing. */
static uint8_t WrapDelta(int32_t value, uint32_t period)
{
    int32_t result = value % (int32_t)period;

    if (result < 0)
    {
        result += (int32_t)period;
    }
    return (uint8_t)result;
}

static uint8_t Blend8(uint8_t from, uint8_t to, uint8_t fraction)
{
    int32_t span = (int32_t)to - (int32_t)from;

    /* The result always lands between the two endpoints, so no clamp needed. */
    return (uint8_t)((int32_t)from + (span * (int32_t)fraction) / 255);
}

/* Scale the flash amount onto a 0..255 fraction of a table entry, saturating
 * instead of wrapping.
 *
 * flash[] is shared by four renderers and each divides it by its own table, so
 * the numerator/size ratio is not bounded by the table the writer had in mind.
 * A MIDI Note On, for instance, writes a value chosen for its own look while
 * the icy renderer divides by (flare - base), which at level 0 is 39 -- 100/39
 * is 2.6 turns, and narrowing that to uint8_t lands on 135 rather than a full
 * flare. The arithmetic was already widened; only the narrowing was wrong. */
static uint8_t Fraction8(uint32_t amount, uint8_t full)
{
    uint32_t fraction;

    if (full == 0U)
    {
        return 0U;
    }
    fraction = (amount * 255U) / (uint32_t)full;
    return (fraction > 255U) ? (uint8_t)255U : (uint8_t)fraction;
}

/* Fold any hue back onto the wheel. Needed because the flow modes compute
 * counter minus phase, which goes negative -- and the reference's own single
 * wrap in update() is exactly why its rainbow sub-mode with a 300 degree phase
 * step produces garbage (see the pitfall list). */
static uint16_t HueWrap(int32_t hue)
{
    int32_t result = hue % (int32_t)CIRNO_HUE_STEPS;

    if (result < 0)
    {
        result += (int32_t)CIRNO_HUE_STEPS;
    }
    return (uint16_t)result;
}

/* Interpolate along the shorter arc of the colour wheel, which is the same rule
 * MoePCB's morph() uses for its mood overlays. */
static uint16_t HueBlend(uint16_t from, uint16_t to, uint8_t fraction)
{
    int32_t half = (int32_t)(CIRNO_HUE_STEPS / 2U);
    int32_t span = (int32_t)to - (int32_t)from;

    if (span > half)
    {
        span -= (int32_t)CIRNO_HUE_STEPS;
    }
    else if (span < -half)
    {
        span += (int32_t)CIRNO_HUE_STEPS;
    }

    return HueWrap((int32_t)from + (span * (int32_t)fraction) / 255);
}

/* MoePCB::morph(), the mood overlay's hue blend.
 *
 * The reference is
 *   Gauge == 0 ? H : H*(255-Gauge)/255 + T*(Gauge/255)
 * where T is whichever representation of the target sits within half a wheel
 * of H: it tests "(180 + target) > H" and uses target itself in that case and
 * target+360 otherwise. That test is a shortest-arc rule in disguise, which is
 * exactly what HueBlend() already implements on this board's 0..1535 hue steps,
 * so the arithmetic is not repeated here.
 *
 * Reusing HueBlend() also folds the result back onto the wheel, where the
 * reference hands update() a value that can be negative and leans on a single
 * wrap there. That single wrap is the bug behind its rainbow sub-mode garbage
 * (see the pitfall list), and a mood that keeps re-wrapping would put an angry
 * strip back in the same place as an icy one. */
static uint16_t MorphHue(uint16_t hue, uint32_t target_degrees, uint8_t gauge)
{
    if (gauge == 0U)
    {
        return hue;
    }
    return HueBlend(hue, HueFromDegrees(target_degrees), gauge);
}

/* HSV -> RGB, the reference's own arithmetic.
 *
 * MoePCB::update() ends with Adafruit_NeoPixel::ColorHSV(map(H_raw,0,360,0,65535),
 * S_raw, V_raw), so the reference never converts HSV itself. This function is
 * that conversion, and it follows Adafruit_NeoPixel.cpp's ColorHSV() closely
 * enough to be the same operation: the hue is turned into the 0..1529 hexcone
 * first, the six slices are read off it, and only THEN are saturation and value
 * applied.
 *
 * Why the order matters, and why this used to be wrong
 * ----------------------------------------------------
 * The previous version scaled first: it computed
 *   q = value * (255 - sat*position/255) / 255
 * i.e. it multiplied by value before dividing by 255. At value 1 -- which is
 * icy_base_table[0], so the whole strip at the dimmest level -- that truncates
 * every channel to 0 or 1, and which one it lands on is decided purely by
 * whether sat*position/255 happened to round down:
 *   LED 0  hue 180deg -> position 0   -> q = 1*255/255 = 1   green survives
 *   LED 1  hue 188deg -> position 34  -> q = 1*221/255 = 0   green gone
 * so one LED read as cyan and the other five as dark blue. The fault is not
 * low-level quantisation, which the reference suffers from too; it is that
 * scaling before the hexcone throws the hue away whenever value is small.
 *
 * Adafruit's form has no such cliff because saturation enters as an additive
 * term (s2 = 255 - sat) rather than a multiplier on the finished channel:
 *   v1 = 1 + value     (1..256, so >>8 replaces /255)
 *   s1 = 1 + sat
 *   s2 = 255 - sat
 *   channel = (((raw * s1) >> 8) + s2) * v1 >> 8
 * The +s2 lifts every channel off zero before the value scaling, so a dim strip
 * stays a dim version of the hue instead of collapsing to whichever channel got
 * lucky. At value 1, sat 60 the reference renders (1,1,1) for all six resting
 * hues; this function now does too.
 *
 * The hexcone is Adafruit's 0..1529 one (its own comment explains why it is not
 * 1536: the last entry of each slice equals the first of the next, so those are
 * dropped rather than producing six small discontinuities). Reproducing that
 * quirk is the point -- it is what makes 180 degrees and 220 degrees both land
 * in the slice they do on the reference. */
static void ColorFromHue(uint16_t hue, uint8_t saturation, uint8_t value,
                         uint8_t *red, uint8_t *green, uint8_t *blue)
{
    /* 0..CIRNO_HUE_STEPS -> 0..1529, centred on the rollover the way Adafruit
     * does it: pure red is at the wrap point, not at zero. */
    uint32_t h = ((uint32_t)(hue % CIRNO_HUE_STEPS) * 1530U +
                  (CIRNO_HUE_STEPS * 32768U / 65536U)) /
                 CIRNO_HUE_STEPS;
    uint16_t raw_r;
    uint16_t raw_g;
    uint16_t raw_b;
    uint16_t v1 = (uint16_t)(1U + value);
    uint16_t s1 = (uint16_t)(1U + saturation);
    uint16_t s2 = (uint16_t)(255U - saturation);

    if (h < 510U) /* red -> green-1 */
    {
        raw_b = 0U;
        if (h < 255U)
        {
            raw_r = 255U;
            raw_g = (uint16_t)h;
        }
        else
        {
            raw_r = (uint16_t)(510U - h);
            raw_g = 255U;
        }
    }
    else if (h < 1020U) /* green -> blue-1 */
    {
        raw_r = 0U;
        if (h < 765U)
        {
            raw_g = 255U;
            raw_b = (uint16_t)(h - 510U);
        }
        else
        {
            raw_g = (uint16_t)(1020U - h);
            raw_b = 255U;
        }
    }
    else if (h < 1530U) /* blue -> red-1 */
    {
        raw_g = 0U;
        if (h < 1275U)
        {
            raw_r = (uint16_t)(h - 1020U);
            raw_b = 255U;
        }
        else
        {
            raw_r = 255U;
            raw_b = (uint16_t)(1530U - h);
        }
    }
    else /* the last half step of red */
    {
        raw_r = 255U;
        raw_g = 0U;
        raw_b = 0U;
    }

    /* Saturation and value last, in Adafruit's order. The result is bounded by
     * 255 at every step (raw <= 255, s1 <= 256, so raw*s1>>8 <= 256 and the +s2
     * and *v1>>8 keep it inside), so no clamp is needed. */
    *red = (uint8_t)(((((uint16_t)(raw_r * s1) >> 8U) + s2) * v1) >> 8U);
    *green = (uint8_t)(((((uint16_t)(raw_g * s1) >> 8U) + s2) * v1) >> 8U);
    *blue = (uint8_t)(((((uint16_t)(raw_b * s1) >> 8U) + s2) * v1) >> 8U);
}

/* ---- the update() layer --------------------------------------------------- */

/* Copy a LED's commanded triple straight onto its actual triple. MoePCB
 * styles call this whenever they want the change to land this frame instead of
 * easing into it -- every instant flare in the library does. */
static void LedSnap(uint8_t index)
{
    /* The hue snap is suppressed while an ease is in flight.
     *
     * A snap is "arrive now", and that is right for a style that strikes a point
     * (icy flare, twinkle, star) -- those are new content, not a transition. But
     * a snap landing during a menu open/close or a key release would defeat the
     * whole eased window: the hue would jump to the target on the very frame the
     * ease was armed, and the transition the user asked for would never be
     * visible. Brightness still snaps, because that is what makes a struck point
     * read as struck. */
    if (hue_ease_frames == 0U)
    {
        raw_hue[index] = (uint16_t)(cmd_hue[index] % CIRNO_HUE_STEPS);
    }
    raw_sat[index] = cmd_sat[index];
    raw_val_half[index] = (uint16_t)cmd_val[index] * 2U;
    value_fraction[index] = 0U;
    saturation_fraction[index] = 0U;
    if (snap_to_zero[index] != 0U)
    {
        snap_to_zero[index] = 0U;
        raw_val_half[index] = 0U;
        raw_sat[index] = 0U;
    }
    snap_pending[index] = 0U;
}

/* Command one LED as a blend between its resting colour and a sparkle colour.
 * fraction is 0 at rest and 255 fully flared.
 *
 * The blend runs in HSV rather than on finished RGB, which is what lets
 * LedUpdate() own the interpolation afterwards. Blending finished RGB, as this
 * used to, forced every style to hand-roll its own easing and left nowhere for
 * a global overlay to attach. */
static void LedCommandBlend(uint8_t index, uint8_t fraction,
                            uint16_t hue, uint8_t sat, uint8_t val)
{
    cmd_hue[index] = HueBlend(CirnoBaseHue(index), hue, fraction);
    cmd_sat[index] = Blend8(CIRNO_BASE_SATURATION, sat, fraction);
    cmd_val[index] = Blend8(icy_base_table[brightness], val, fraction);
}

/* The single place commanded values become pixels: the MoePCB update() chase
 * plus the mood-overlay hook.
 *
 * Follow the reference exactly -- H hard-cut with one wrap, S one tenth per
 * frame, V one thirtieth per frame except near black where a proportional
 * chase would crawl, so a fixed half-step takes over below V_raw 16.
 *
 * The reference holds S_raw and V_raw as float. Integer division truncates, so
 * a plain delta / 30 rounds every gap under 30 half-levels to zero and the
 * chase would freeze for good once the two values sat within 15 levels of each
 * other. The one-step floor on both chases is what keeps the float behaviour
 * without an FPU. */
#ifdef MOEPCB_RUNTIME_DEVICE_ID
#include "web_sequence.h"
static WebSequence web_sequence;
uint8_t LED_Animation_WebSequence(const uint8_t *data)
{
    if (menu_active && data[0]) return 0;
    return WebSequence_Start(&web_sequence, data);
}
#endif

static void LedUpdate(void)
{
    uint8_t i;
    uint16_t target;
    int16_t delta;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    /* The shared timebase counters are stepped here, inside update(), exactly
     * as the library does it -- not inside the styles. That way switching
     * pattern does not restart them and every style reads the same clock.
     *
     * rainbow_cnt is the slow wheel: 0.6 degrees per frame, which is half the
     * reference's 1.2 at 50 Hz and so keeps its 6.0 s revolution at 100 Hz.
     * 0.6 degrees is 2.56 hue steps, carried as 655/256 of a step.
     * gaming_cnt is the fast wheel. It stays a uint8_t because the reference
     * depends on it wrapping at 256, and it steps by 3 rather than 1: the
     * reference steps by 6 at 50 Hz, and halving the step is what keeps its
     * 0.85 s revolution at 100 Hz. Stepping by 1 here would stretch a turn into
     * 2.56 s and throw away the only thing that makes gaming "gaming". */
    if (sync_animation.active != 0U)
    {
        /* These counters previously advanced by fixed increments once per
         * rendered frame. Deriving them from the common frame index keeps
         * rainbow, gaming, pulse phases and cursor time aligned despite local
         * ADC/USB stalls. */
        uint32_t frame = sync_animation.rendered_frame;
        rainbow_cnt_q8 = (uint32_t)(((uint64_t)frame * 655U) %
                                    ((uint32_t)CIRNO_HUE_STEPS << 8U));
        gaming_cnt = (uint8_t)(frame * 3U);
        general_cnt = (uint8_t)frame;
        breath_cnt = (uint8_t)frame;
        flare_phase = (uint8_t)(frame & 1U);
        decay_phase = (uint8_t)(frame % CIRNO_DECAY_STEPS);
    }
    else
    {
        rainbow_cnt_q8 += 655U;
        if (rainbow_cnt_q8 >= ((uint32_t)CIRNO_HUE_STEPS << 8))
        {
            rainbow_cnt_q8 -= (uint32_t)CIRNO_HUE_STEPS << 8;
        }
        gaming_cnt = (uint8_t)(gaming_cnt + 3U);

        /* general_cnt is the position-driven clock the pulse patterns read. */
        ++general_cnt;
        ++breath_cnt;
    }

    /* Mood overlay: the block MoePCB::update() puts at the top of its per-LED
     * loop, applied to cmd_* at the head of the loop below. See there. */

    /* Resolve the frame's single lift before any LED is drawn. Max, not sum:
     * the pulse and the charge are the same signal at different intensities, and
     * adding them would make releasing a fully charged press twice as bright as
     * any other confirmation. */
    press_lift = (pulse_level > press_gauge) ? pulse_level : press_gauge;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        int16_t step_q;
        uint8_t background_lit;
        uint16_t background_half;
        uint16_t draw_half;

        /* Mood overlay, the hue half. The reference morphs H[] at the top of
         * its per-LED loop, i.e. on the commanded value, and the hard cut below
         * carries it out -- so this is the same position and the same layer.
         *
         * The saturation and brightness halves are NOT here. The reference
         * applies those to S_raw / V_raw with max(), which is a lift on the
         * actual layer, and that is what makes a chest touch land instantly
         * instead of easing in. Doing it on cmd_* (as this file used to) made
         * the anger a fade, which is a different effect. The lift therefore
         * lives further down, after the chase and after a style's snap.
         *
         * Deliberate deviation: the reference morphs H[] in place, and its
         * styles that only write H on a hit (icy, twinklestar) never restore it
         * -- so one chest touch leaves such a strip permanently magenta. This
         * file re-derives the hue from the style every frame, so the colour
         * comes back when the mood settles. Reproducing the accumulation would
         * mean letting icy stop writing its resting hue, which is the same
         * behaviour that gives the strip its colour band.
         *
         * Held off during acknowledge(), because the lift raises the actual
         * value and would light the strip right back up out of the blackout the
         * moment the chest was held across a skirt touch. The reference never
         * has that conflict: its acknowledge() masks the timer interrupt, so
         * update() does not run at all while the strip is blank. */
        if (fury_gauge != 0U)
        {
            cmd_hue[i] = MorphHue(cmd_hue[i], CIRNO_ANGRY_TARGET_DEG,
                                  fury_gauge);
        }

        /* Hue is the one channel the reference cuts rather than eases. The one
         * exception is the frames just after a key release, where a cut would
         * land on the same frame the pulse starts falling -- see
         * hue_ease_frames. Shortest-arc either way, so the ease never takes the
         * long way round the wheel. */
        {
            uint16_t target_hue = (uint16_t)(cmd_hue[i] % CIRNO_HUE_STEPS);

            if (hue_ease_frames != 0U)
            {
                int32_t diff = (int32_t)target_hue - (int32_t)raw_hue[i];
                int32_t half = (int32_t)CIRNO_HUE_STEPS / 2;

                if (diff > half)
                {
                    diff -= (int32_t)CIRNO_HUE_STEPS;
                }
                else if (diff < -half)
                {
                    diff += (int32_t)CIRNO_HUE_STEPS;
                }

                /* One eighth of the remaining distance per frame, but never more
                 * than CIRNO_HUE_EASE_MAX_STEP.
                 *
                 * The proportional term alone made the first frame of a wide
                 * transition jump: the menu's red sits near hue 0 and the icy
                 * pattern's resting blue near hue 1400, so an eighth of that gap
                 * is 175 steps in one frame -- a visible cut at the start of what
                 * is supposed to be a fade. Capping the step makes a wide
                 * transition start slowly and a narrow one finish quickly, which
                 * is what an ease is supposed to look like. */
                if (diff != 0)
                {
                    int32_t step = diff / 8;
                    if (step > CIRNO_HUE_EASE_MAX_STEP)
                    {
                        step = CIRNO_HUE_EASE_MAX_STEP;
                    }
                    else if (step < -CIRNO_HUE_EASE_MAX_STEP)
                    {
                        step = -CIRNO_HUE_EASE_MAX_STEP;
                    }
                    if (step == 0)
                    {
                        step = (diff > 0) ? 1 : -1;
                    }
                    raw_hue[i] = (uint16_t)(((int32_t)raw_hue[i] + step +
                                             (int32_t)CIRNO_HUE_STEPS) %
                                            (int32_t)CIRNO_HUE_STEPS);
                }
            }
            else
            {
                raw_hue[i] = target_hue;
            }
        }

        /* The saturation target and the value share one clock in the styles that
         * follow the reference's 50 Hz (the icy ones and twinklestar B): their
         * advance functions write the target once per reference frame, so the
         * chase has to run once per reference frame too instead of tracking a
         * target that is only refreshed every other frame. */
        if (reference_chase == CHASE_REFERENCE)
        {
            int32_t actual = (int32_t)raw_sat[i] * 256 + saturation_fraction[i];
            actual += ((int32_t)cmd_sat[i] * 256 - actual) / 10;
            raw_sat[i] = (uint8_t)(actual >> 8);
            saturation_fraction[i] = (uint8_t)actual;
        }
        else if (reference_chase == CHASE_NORMAL)
        {
            saturation_fraction[i] = 0U;
            value_fraction[i] = 0U;
            delta = (int16_t)cmd_sat[i] - (int16_t)raw_sat[i];
            step_q = (int16_t)(delta / 10);
            if ((step_q == 0) && (delta != 0))
            {
                step_q = (delta > 0) ? 1 : -1;
            }
            raw_sat[i] = (uint8_t)((int16_t)raw_sat[i] + step_q);
        }

        target = (uint16_t)cmd_val[i] * 2U;
        delta = (int16_t)target - (int16_t)raw_val_half[i];

        /* During a menu transition the brightness follows the same eased window
         * as the hue, instead of the chase's own rate.
         *
         * The two had very different durations: the hue ease ran 64 frames while
         * the chase needed ~95 to bring a menu-level pixel down to a pattern's
         * resting V3 (below V16 it can only step one half-level per frame). The
         * colour therefore finished changing while the strip was still most of
         * the way up, and the eye read the remainder as "the colour snapped and
         * then the light faded" -- two events instead of one. Sharing the window
         * makes them one. */
        /* Menu and confirmation easing still run at the full display rate. */
        if (hue_ease_frames != 0U)
        {
            /* A FIXED step, not a fraction of what is left.
             *
             * A proportional step made leaving the menu roughly six times faster
             * than entering it, which the user noticed ("the colour and brightness
             * transition leaving the menu is faster than entering"). The cause is
             * the sizes: entering is a short climb (V3 -> V90, ~87 levels) while
             * leaving is a long fall (V255 -> V3, ~252), and delta/4 is
             * proportional to that difference -- one frame moved 24 half-levels
             * on the way out and only 2 on the way in.
             *
             * The step is now sized so the WHOLE range fits inside the eased
             * window: 510 half-levels / CIRNO_HUE_EASE_FRAMES (64) is 8, and the
             * floor of one half-level keeps the last few levels moving. Both
             * directions therefore take the same 64 frames. */
            int16_t div = (int16_t)CIRNO_VAL_EASE_DIV;
            int16_t cap = (int16_t)CIRNO_VAL_EASE_MAX_STEP;
            int16_t eased = (delta > 0)
                                ? (int16_t)((delta + div - 1) / div)
                                : (int16_t)((delta - div + 1) / div);

            if (eased > cap)
            {
                eased = cap;
            }
            else if (eased < (int16_t)(-cap))
            {
                eased = (int16_t)(-cap);
            }
            if ((eased == 0) && (delta != 0))
            {
                eased = (delta > 0) ? 1 : -1;
            }
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] + eased);
            value_fraction[i] = 0U;
        }
        else if (brightness_ease_frames != 0U)
        {
            /* A brightness change is a deliberate fade in its own right, and
             * it must look the same on every pattern: advance the level target
             * every 10 ms frame, evenly, over CIRNO_BRIGHTNESS_EASE_FRAMES.
             * Dividing by the remaining frames makes the whole transition
             * finish on the last frame instead of leaving an exponential tail.
             * This runs before the style's reference-chase gate so icy and
             * STAR-B also move at the 100 Hz display rate during the fade. */
            int16_t div = (int16_t)brightness_ease_frames;
            int16_t eased = (delta > 0)
                                ? (int16_t)((delta + div - 1) / div)
                                : (int16_t)((delta - div + 1) / div);

            if ((eased == 0) && (delta != 0))
            {
                eased = (delta > 0) ? 1 : -1;
            }
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] + eased);
            value_fraction[i] = 0U;
        }
        else if (reference_chase == CHASE_REFERENCE)
        {
            int32_t actual = (int32_t)raw_val_half[i] * 256 + value_fraction[i];
            int32_t gap = (int32_t)target * 256 - actual;

            if (actual >= 32 * 256)
            {
                actual += gap / 30;
            }
            else if (gap > 0)
            {
                actual += (gap < 256) ? gap : 256;
            }
            else if (gap < 0)
            {
                actual += (gap > -256) ? gap : -256;
            }
            raw_val_half[i] = (uint16_t)(actual >> 8);
            value_fraction[i] = (uint8_t)actual;
        }
        else if (reference_chase == CHASE_HOLD)
        {
            /* Repeat the previous reference frame. */
        }
        else if (raw_val_half[i] < 32U) /* V_raw below 16 */
        {
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] +
                                          ((delta > 0) ? 1 : ((delta < 0) ? -1 : 0)));
        }
        else
        {
            step_q = (int16_t)(delta / 30);
            if ((step_q == 0) && (delta != 0))
            {
                step_q = (delta > 0) ? 1 : -1;
            }
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] + step_q);
        }

        if (snap_pending[i] != 0U)
        {
            LedSnap(i);
        }
        if (star_hit_sat_pending[i] != 0U)
        {
            /* STAR-B writes S_raw from the random draw, then S=180 from its
             * colour branch. LedSnap() handles the value/hue hit; restore the
             * independently assigned actual saturation after that snap. */
            raw_sat[i] = (uint8_t)(star_hit_sat_value[i] >> 8);
            saturation_fraction[i] = (uint8_t)star_hit_sat_value[i];
            star_hit_sat_pending[i] = 0U;
        }

        /* The menu cursor's breath, on the ACTUAL layer. Only the cursor: the
         * other items must hold still so the eye has something steady to compare
         * the moving one against.
         *
         * ASSIGNED, not max()ed. The max() version could not breathe: RenderMenu
         * writes cmd_val = CURSOR_VALUE every frame, so the chase kept parking
         * raw_val_half at V160 while the breath only raised it when the target
         * exceeded what was already there. Measured, a whole breath cycle moved
         * the cursor 192 -> 185 -- 7 levels where the design asks for 40, which
         * on the strip is indistinguishable from a steady light. Assigning makes
         * the breath the authority on this one LED's level, which is what it has
         * to be for a motion of known amplitude. */
        /* Gated on the MENU, not on menu_breath being non-zero.
         *
         * The breath is a triangle that passes through 0 twice per cycle, and the
         * old guard skipped those frames entirely -- so the cursor's level was
         * only written on the way up and the trough frames kept whatever the
         * chase had left there. The swing then measured 0 in the held case, which
         * is why "the cursor does not breathe" survived a fix that looked
         * correct. */
        /* The breath is frozen while the key is charging.
         *
         * Running both at once made the charge unreadable: the breath swings 110
         * levels, the charge can only add about 34 inside the menu (the breath's
         * peak already sits near the ceiling), so the breath dominated and a hold
         * looked like "the cursor is breathing" rather than "the press is being
         * measured". The user described the result as "no colour change, only
         * brightness, and it reaches maximum almost at once".
         *
         * Freezing the breath at its centre while press_target is non-zero gives
         * the charge the whole visible range to move in, and the breath resumes
         * the moment the finger comes up -- which is also when the release pulse
         * takes over. Nothing is lost: the breath is a property of "selected at
         * rest", and a press is not rest. */
        /* What the background wanted for this LED, before any overlay. Taken
         * here so the press lift can ask "was this lit on its own merits" rather
         * than "is it lit now", which after one frame of lifting is always yes. */
        background_lit = (raw_val_half[i] != 0U) ? 1U : 0U;
        background_half = raw_val_half[i];
        draw_half = raw_val_half[i];

        if ((menu_active != 0U) && (i == menu_cursor))
        {
            uint8_t breath_now = (press_target != 0U)
                                     ? (uint8_t)(CIRNO_MENU_BREATH_DEPTH / 2U)
                                     : menu_breath;

            /* The breath is an OFFSET on top of the chase, not a replacement for
             * it.
             *
             * It used to assign raw_val_half outright, which overrode the chase
             * entirely: entering the menu, the cursor jumped from the pattern's
             * resting V3 to V145 within one frame (measured, 60 ms later it was
             * already at V148). The whole point of not snapping the menu is that
             * the strip tells the user "something changed" before it tells them
             * what -- and that was silently defeated by this one assignment.
             *
             * Adding the offset instead lets the chase carry the level in over
             * the eased window while the breath rides on top of wherever it has
             * got to. The amplitude is scaled by how far the chase has travelled
             * toward the cursor's base, so the breath itself also grows in rather
             * than appearing at full size on the first frame. */
            {
                /* The chase is already walking raw_val_half toward the cursor's
                 * base (CIRNO_MENU_CURSOR_VALUE) because RenderMenu() writes it
                 * into cmd_val. So the breath is only the offset ABOVE that base:
                 * adding the base again here is what sent the cursor to V255
                 * instead of the intended V90..V200.
                 *
                 * The offset is scaled by how far the chase has travelled, so the
                 * breath grows in with the level rather than appearing at full
                 * amplitude on the first frame of a half-lit cursor. */
                /* Written to draw_half, NOT back into raw_val_half.
                 *
                 * Writing it back is the same self-feeding mistake the press lift
                 * made: the breath would be added to last frame's breath, and the
                 * cursor climbed to the ceiling within three frames (measured
                 * V255 instead of the intended V90..V200). raw_val_half is the
                 * layering state the chase owns; the breath is a draw-time
                 * offset on top of it.
                 *
                 * The offset is scaled by how far the chase has travelled, so the
                 * breath grows in with the level instead of appearing at full
                 * amplitude on a half-lit cursor. */
                uint16_t base_half = (uint16_t)CIRNO_MENU_CURSOR_VALUE * 2U;
                uint16_t offset = (uint16_t)breath_now * 2U;
                uint32_t level = (uint32_t)raw_val_half[i];
                uint32_t out;

                if (level < base_half)
                {
                    offset = (uint16_t)(((uint32_t)offset * level) / base_half);
                }

                out = level + offset;
                if (out > (uint32_t)CIRNO_PULSE_CEILING * 2U)
                {
                    out = (uint32_t)CIRNO_PULSE_CEILING * 2U;
                }
                if (out > (uint32_t)draw_half)
                {
                    draw_half = (uint16_t)out;
                }
            }
        }


        /* The press lift, on the ACTUAL layer and after the chase -- the same
         * place, and for the same reason, as the anger gauge's lift just below.
         *
         * This was originally written against cmd_val[], one layer up, and it
         * did not work. cmd_val is a target: the chase walks raw_val_half toward
         * it at delta/30 per frame, so a lift applied there arrives over about
         * thirty frames. Measured on the host harness, a full charge took two
         * seconds to reach its value and a threshold pulse peaked ~400 ms late
         * and only ~50 levels above where it started. Both are far outside what
         * an eye reads as "the board answered", which is exactly the complaint.
         *
         * Writing raw here makes the confirmation instant, like the chest pad's
         * anger, which is the only other held input on this board. */
        /* The press gauge, built the same way the chest pad's anger is.
         *
         * The user asked for this explicitly: holding the key should look like
         * holding the chest -- a sustained lift that settles into a tremor --
         * rather than the single flash it used to be. Both are held inputs, so
         * both get the same shape, and only the colour differs (the press keeps
         * whatever the layer underneath is drawing; the chest forces magenta).
         *
         * The anger pattern, for reference (MoePCB::update()):
         *     S_raw = max(S_raw, FuryGauge);
         *     V_raw = max(V_raw, FuryGauge) - pulsation;
         * with the gauge rising to 255 and pulsation sawtoothing once it arrives.
         * This is the same arithmetic with press_gauge in place of fury_gauge.
         *
         * Why a gauge and not the decaying pulse that was here
         * ---------------------------------------------------
         * pulse_level decays on its own clock and knows nothing about whether the
         * finger is still down, so a hold showed exactly one flash at the
         * threshold and then sat still. A gauge is driven by the hold: it climbs
         * while the key is down, tremors at the ceiling, and falls on release.
         * That is the whole difference between "the board beeped" and "the board
         * is listening". */
        /* The press overlay, written as the chest pad's anger is written.
         *
         * The anger does three things per LED, in this order:
         *     S_raw = max(S_raw, gauge);
         *     V_raw = max(V_raw, gauge);
         *     V_raw = max(V_raw - pulsation, 0);
         * i.e. a lift followed by a subtraction, so the strip arrives at the
         * ceiling and then trembles around it. The press does the same, and the
         * only differences are the ceiling (this gauge tops out lower, so the
         * release can be the brightest instant) and the colour (the chest forces
         * magenta; the press keeps whatever is underneath).
         *
         * What this replaced, and why the previous shape could not work
         * -------------------------------------------------------------
         * The block here used to treat the press as a FLOOR and then clamp the
         * tremor back up to the cursor's breath level. Both halves were wrong in
         * the same way: a floor cannot produce a sawtooth, because subtracting
         * from a floored value and then re-applying the floor cancels the
         * subtraction out. Measured on the host with the menu open, the cursor
         * moved 185 -> 180 over a full second -- not a tremor, and not the
         * breathing the user was asking for either, because the gauge's floor sat
         * above the breath and hid it entirely (192 -> 185 over a whole breath
         * cycle instead of the designed 40-level swing).
         *
         * The fix is to let the two be what they are: the breath moves the base
         * value, the gauge lifts above it, and the tremor subtracts from the
         * result without a floor clamping it back. In the menu the tremor's floor
         * is the cursor's own breath level, which is what keeps "selected" and
         * "trembling" legible at once.
         *
         * Nothing dark gets lit: the menu's spare LEDs, a star pattern's unstruck
         * points and a boot ramp's not-yet-lit slots are all V_raw == 0, and a
         * confirmation must not invent content. */
        if (press_lift != 0U)
        {
            /* Inside the menu the press lifts EVERY lit item, not just the
             * cursor.
             *
             * Restricting it to the cursor was deliberate and wrong. The idea was
             * that lifting all four shrinks the cursor's lead while the user is
             * deciding where to let go -- but on the bench it read as the panel
             * ignoring the press everywhere except one LED, which is what the
             * user reported ("inside the menu pressing only makes the cursor
             * blink, I expected all the lit LEDs to respond"). A held input on
             * this board has always answered across the whole strip (the chest
             * pad's anger does), and the cursor stays distinguishable because it
             * is the only one that also breathes and tremors.
             *
             * Items that are dark stay dark: the lift is still gated on
             * raw_val_half being non-zero below, so the two spare LEDs of a
             * four-item menu are never invented. */
            uint8_t applies = 1U;

            /* A lift may only raise what is ALREADY lit.
             *
             * raw_val_half[i] != 0 is not enough on the frame the menu closes:
             * the pattern's own values are still being chased down from the
             * menu's, so LEDs 4 and 5 hold a non-zero level for a few frames and
             * the lift -- which suddenly applies to every LED once menu_active
             * clears -- drove them to V138 and then V150. That is the reported
             * "LEDs that were never lit jump to their brightest the instant the
             * finger comes up".
             *
             * The test is against the level the underlying layer is asking for:
             * if the background wants this LED dark, a confirmation must not
             * invent it. */
            /* The gate is "was this LED lit BEFORE the lift", captured at the top
             * of the frame.
             *
             * Checking cmd_val fails because the pattern's own target for LEDs 4
             * and 5 is not zero -- icy draws a dim base there -- so the gate
             * never closed and those LEDs jumped to V65 the instant the menu
             * closed: exactly the reported "LEDs that were never lit go to their
             * brightest the moment the finger comes up".
             *
             * The background's level is what decides whether a confirmation may
             * touch this LED, and once the lift has run there is no way to tell
             * what the background said. So it is captured per frame instead. */
            /* No confirmation while a mode transition is in flight.
             *
             * Closing the menu raises a release pulse on the same frame the
             * menu's own values are still being chased down, so the background
             * for that frame is still V251 -- the lift then adds to a level that
             * is about to fall anyway, and the strip sits at the ceiling for the
             * whole fade. The user saw exactly that: "the instant the finger
             * comes up everything is at its brightest, and only then does it
             * come back down".
             *
             * The transition already IS the feedback for leaving the menu, so a
             * confirmation on top of it is redundant as well as wrong. */
            if ((applies != 0U) && (background_lit != 0U) &&
                (menu_transition == 0U))
            {
                /* One rule for both inside and outside the menu: ADD a bounded
                 * amount, scaled by the charge.
                 *
                 * Every earlier version of this block set an absolute level, and
                 * that is what produced the reports:
                 *   - setting every lit LED to the same level made the menu
                 *     items identical, so the selection vanished mid-press;
                 *   - setting them to the strip ceiling made a nearly-dark icy
                 *     flare jump to V243 on release -- "LEDs that were never lit
                 *     go to their brightest when the finger comes up";
                 *   - capping the cursor at its breath peak left it unable to
                 *     answer at all -- "the hold pulse does not include the
                 *     cursor".
                 *
                 * An addition answers all three. What was almost off gains a
                 * little and stays almost off; the cursor, already high, gains
                 * the same amount and stays clearly above the rest; and nothing
                 * is ever set DOWN, so a confirmation can never darken.
                 *
                 * The addition is CIRNO_LIFT_MAX_ADD half-levels at full charge
                 * (CIRNO_CHARGE_PEAK, not 255 -- that is the largest value
                 * panel_key.c ever pushes), so the ceiling is reached only by
                 * something already near the top. */
                /* Half of the remaining headroom, so every lit LED gains the
                 * same FRACTION of what it could still reach.
                 *
                 * A fixed addition is wrong in the other direction: an idle menu
                 * item at V24 gains the same 100 V as the cursor at V145, which
                 * took the idle items to V253 while the cursor was at V207 -- the
                 * menu inverting exactly while it was being read. Proportion
                 * keeps the order: the cursor stays the brightest at every point
                 * in the charge, which is the one thing the menu must never lose.
                 *
                 * The floor of one half-level keeps a nearly-dark lit pixel
                 * visibly touched without inventing brightness for one that the
                 * background wants dark (background_lit already excluded those). */
                uint32_t room;
                uint32_t add;
                uint32_t out;

                room = (uint32_t)CIRNO_PULSE_CEILING * 2U -
                       (uint32_t)background_half;

                /* Inside the menu the cursor leads and the others follow.
                 *
                 * Proportional-alone was still not enough: the cursor's frozen
                 * breath centre is V145 while an idle item sits at V87, so the
                 * same fraction of a larger room gave the idle items a bigger
                 * absolute gain and they overtook the cursor (measured idle V172
                 * against cursor V156). The menu's entire read is "the bright one
                 * is selected", so the cursor additionally takes the press at
                 * FULL strength and the others at a quarter -- the selection stays
                 * unambiguous at every point in the charge, and the others still
                 * visibly answer. */
                if ((menu_active != 0U) && (i != menu_cursor))
                {
                    add = (room * (uint32_t)press_lift) /
                          ((uint32_t)255U * 4U);
                }
                else if (pulse_level > press_gauge)
                {
                    /* The one-shot pulse is a standalone lift, not a fraction of
                     * the LED's room.
                     *
                     * Tying it to the room made the drawn level RISE during the
                     * first 200 ms of the release -- room grows as the background
                     * fades, and that growth outran the decaying pulse (measured
                     * 205 -> 230). A confirmation that brightens before it fades
                     * is not a confirmation.
                     *
                     * Being standalone also matters for what it must not do: a
                     * pulse landing on an almost-dark pixel would take it to the
                     * ceiling if it were absolute, so the value is scaled by the
                     * LED's own room AND its decay is taken from pulse_level
                     * alone, which is the only term that changes over time. */
                    add = ((uint32_t)CIRNO_PULSE_MAX_HALF *
                           (uint32_t)pulse_level) / 255U;
                }
                else
                {
                    add = (room * (uint32_t)press_lift) /
                          ((uint32_t)255U * 2U);

                    /* At least one half-level once the press is real, or the
                     * integer division swallows the first third of the ramp: on a
                     * pixel with a small room the product rounds to zero for many
                     * consecutive frames, and the "staircase" reappears as flat
                     * stretches -- measured 33 of 143 samples stood still. */
                    /* One half-level whenever the press is real, so the ramp
                     * stays monotonic all the way to the plateau.
                     *
                     * The proportional term shrinks toward the top, and a pixel
                     * whose remaining room is small gains a fraction of a
                     * half-level per frame -- which rounds to zero, so the drawn
                     * level sits on the same value for two or three frames and
                     * then jumps two: measured 220,221,221,222,222,... That reads
                     * as steps again, which is the exact fault this whole change
                     * set out to remove. */
                    if ((add < 2U) && (press_lift > 8U))
                    {
                        add = 2U;
                    }
                }
                out = (uint32_t)background_half + add;

                if (out > (uint32_t)CIRNO_PULSE_CEILING * 2U)
                {
                    out = (uint32_t)CIRNO_PULSE_CEILING * 2U;
                }

                /* Written to the DRAW value, not back into raw_val_half.
                 *
                 * raw_val_half is the layering state the chase owns, and it is
                 * also what background_half is read from at the top of the next
                 * frame. Storing the lifted value there made the lift feed on
                 * itself: each frame added to last frame's lift, and the strip
                 * reached the ceiling within three frames (measured
                 * (58,240,240) after 20 ms from a resting (3,3,3)). Keeping the
                 * lift out of the state means every frame lifts the background
                 * exactly once. */
                draw_half = (uint16_t)out;

                /* Saturation follows the press only up to what the pixel was
                 * already showing.
                 *
                 * Driving it straight to press_lift desaturated every lit pixel
                 * to white at full strength, which is what made the confirmation
                 * read as "the whole strip flashes W H I T E" rather than as the
                 * existing colours getting brighter: saturation is what carries
                 * the hue, so raising it to 255 removed the hue. Raising it only
                 * toward its own level keeps the colours and still answers. */
                if ((raw_sat[i] < press_lift) && (menu_transition == 0U))
                {
                    uint16_t cap_sat = (uint16_t)(raw_sat[i] +
                                                  (uint16_t)(((uint32_t)
                                                   (255U - raw_sat[i]) *
                                                   (uint32_t)press_lift) / 510U));
                    if (cap_sat > raw_sat[i])
                    {
                        raw_sat[i] = (uint8_t)cap_sat;
                        saturation_fraction[i] = 0U;
                    }
                }
            }

            /* The tremor, subtracted from the lifted value with no floor in the
             * way -- that ordering is the whole effect.
             *
             * Inside the menu it is deliberately DEEPER than outside. The menu's
             * gauge starts at CURSOR_VALUE and the breath is raising the same
             * pixel, so the same absolute swing competes with a signal that is
             * already moving: measured, a menu hold swung V174..V219 while the
             * idle breath alone swung V161..V198, i.e. the tremor was barely
             * distinguishable from not holding at all. Scaling it up inside the
             * menu gives the press something the breath does not have. */
            if ((press_pulsation != 0U) && (applies != 0U) &&
                (raw_val_half[i] != 0U))
            {
                uint16_t depth = (uint16_t)CIRNO_PRESS_PULSATION_DEPTH;
                uint16_t cut;

                if (menu_active != 0U)
                {
                    depth = (uint16_t)CIRNO_PRESS_PULSATION_DEPTH_MENU;
                }

                /* The cut is a FRACTION of what this LED is showing, not a fixed
                 * number of levels.
                 *
                 * A fixed depth is what drove the menu to black. The cursor sits
                 * at V255 after a full charge but an idle item only reaches V87,
                 * so a constant 60-level cut took 24% off the cursor and 69% off
                 * the idle items -- and at a slightly deeper value it took them
                 * all the way out, which is the "alternates between off and full
                 * brightness" report. Scaling by the LED's own level makes every
                 * item tremble by the same PROPORTION, which is what the anger
                 * does (its depth is a fraction of a 255 gauge, not a level). */
                cut = (uint16_t)(((uint32_t)draw_half * press_pulsation *
                                  depth) /
                                 ((uint32_t)CIRNO_PRESS_PULSATION_MAX * 255U));

                draw_half = (draw_half > cut) ? (uint16_t)(draw_half - cut) : 0U;

                /* Only the CURSOR has a floor, and it is its own breath level.
                 *
                 * "Selected" has to stay readable through the tremor, so the
                 * cursor may never be cut below what the breath is showing. The
                 * other items get no floor: they were lifted by their own
                 * headroom above, and flooring them at the cursor's level would
                 * hand them the selection's brightness -- the exact fault this
                 * change set out to avoid. */
                if ((menu_active != 0U) && (i == menu_cursor))
                {
                    /* The floor is the cursor's FROZEN breath centre, matching
                     * what the breath layer itself writes while charging. Using
                     * the live menu_breath here pulled the cursor back down to a
                     * level the breath layer was no longer drawing, so the
                     * tremor's floor and the lift's target disagreed and the lift
                     * was largely cancelled -- the charge measured
                     * V145 -> V158 across a full press. */
                    /* The floor is the cursor's DIM base, not its breath level.
                     *
                     * Flooring at the breath level cancelled the tremor outright:
                     * the cut pulled the value down and the floor pushed it
                     * straight back up to where the breath had it, so a full hold
                     * measured a 4-level swing instead of a visible one. The floor
                     * exists to keep the cursor recognisable, which the dim base
                     * already does -- it does not need to preserve the breath's
                     * instantaneous value, and preserving it is exactly what
                     * removes the motion. */
                    uint16_t floor_half =
                        (uint16_t)CIRNO_MENU_CURSOR_VALUE * 2U;
                    if (draw_half < floor_half)
                    {
                        draw_half = floor_half;
                    }
                }
            }
        }

        /* Anger's hard lift, the other half of the overlay and the reason a
         * chest touch is instant. MoePCB::update() ends its per-LED work with
         *   S_raw = max(S_raw, FuryGauge);
         *   V_raw = max(V_raw, FuryGauge) - pulsation;
         * i.e. it writes the actual layer, after the chase, which is exactly
         * where this sits -- after the chase and after a style's snap, so a
         * flare cannot hand back a value below the gauge and make a held chest
         * flicker.
         *
         * pulsation only moves once the gauge is at its ceiling, so the strip
         * holds full magenta first and starts trembling after it gets there. */
        if (fury_gauge != 0U)
        {
            if (raw_sat[i] < fury_gauge)
            {
                raw_sat[i] = fury_gauge;
                saturation_fraction[i] = 0U;
            }
            /* max() first, then subtract -- that order matters. Taking the max
             * only would leave a LED that is already at 255 (a hakkero pin, a
             * flare) untouched, and the strip would stop trembling wherever it
             * happens to be brightest. The reference subtracts from every LED,
             * so the whole strip sawtooths together. */
            if (raw_val_half[i] < (uint16_t)fury_gauge * 2U)
            {
                raw_val_half[i] = (uint16_t)fury_gauge * 2U;
                value_fraction[i] = 0U;
            }
            if (raw_val_half[i] > (uint16_t)pulsation * 2U)
            {
                raw_val_half[i] = (uint16_t)(raw_val_half[i] -
                                             (uint16_t)pulsation * 2U);
            }
            else
            {
                raw_val_half[i] = 0U;
                value_fraction[i] = 0U;
            }
        }

        ColorFromHue(raw_hue[i], raw_sat[i],
                     (uint8_t)(draw_half / 2U), &red, &green, &blue);

        /* Activity overlay: blend the already-chased base output toward the
         * activity stage's own RGB. Blending finished RGB is deliberate here:
         * the charge ramp must stay immediate and smooth at the frame rate, not
         * be slowed again by the pattern chase, and the pattern keeps its own
         * raw state underneath so leaving the overlay lands on a live pattern. */
        if ((activity_mix != 0U) &&
            (boot_frames >= CIRNO_BOOT_FRAMES) &&
            (menu_active == 0U))
        {
            uint16_t act_hue = activity_hue[i];
            uint8_t act_sat = activity_sat[i];
            uint16_t act_val_half = (uint16_t)activity_val[i] * 2U;
            uint8_t act_red;
            uint8_t act_green;
            uint8_t act_blue;

            if (fury_gauge != 0U)
            {
                act_hue = MorphHue(act_hue, CIRNO_ANGRY_TARGET_DEG, fury_gauge);
                if (act_sat < fury_gauge)
                {
                    act_sat = fury_gauge;
                }
                if (act_val_half < (uint16_t)fury_gauge * 2U)
                {
                    act_val_half = (uint16_t)fury_gauge * 2U;
                }
                if (act_val_half > (uint16_t)pulsation * 2U)
                {
                    act_val_half = (uint16_t)(act_val_half -
                                              (uint16_t)pulsation * 2U);
                }
                else
                {
                    act_val_half = 0U;
                }
            }

            ColorFromHue(act_hue, act_sat, (uint8_t)(act_val_half / 2U),
                         &act_red, &act_green, &act_blue);
            red = Blend8(red, act_red, activity_mix);
            green = Blend8(green, act_green, activity_mix);
            blue = Blend8(blue, act_blue, activity_mix);
        }

        drawn_rgb[i * 3U + 0U] = red;
        drawn_rgb[i * 3U + 1U] = green;
        drawn_rgb[i * 3U + 2U] = blue;
        WS2812_SetPixel(i, red, green, blue);
    }

#ifdef MOEPCB_RUNTIME_DEVICE_ID
    if (menu_active || fury_active) web_sequence.left = 0;
    if (web_sequence.left)
    {
        WebSequence_Tick(&web_sequence, drawn_rgb);
        for (unsigned j = 0; j < WS2812_LED_COUNT; ++j)
            WS2812_SetPixel(j, drawn_rgb[3*j], drawn_rgb[3*j+1], drawn_rgb[3*j+2]);
    }
#endif

    /* The press gauge walks here too, at the same place and for the same
     * reason as the anger gauge below: after the pixels, so the ramp is tied to
     * the frame clock rather than to how often the key is polled. */
    if (press_target != 0U)
    {
        /* Climbs on its own clock, exactly as the anger gauge does -- it does
         * NOT chase press_target.
         *
         * Chasing was the cause of the stair-stepping the user reported. The
         * target arrives from panel_key.c once per 20 ms service pass and is a
         * linear ramp of 160 levels over 1250 ms, i.e. it jumps ~2.56 levels at
         * a time. The gauge's own step is 3 per frame, so it caught up within a
         * single frame and then sat still until the next service pass: the strip
         * was fed a 50 Hz staircase and drew it faithfully. The anger never had
         * this fault because fury_gauge adds to itself every frame and never
         * looks at an external target.
         *
         * So the target is now only a permission-to-rise and a ceiling. The ramp
         * is continuous at the frame rate, which is what makes it read as a
         * charge rather than as a countdown of 2.56-level steps. */
        /* Rise at a FIXED rate every frame, and let press_target be nothing but
         * a ceiling. The gauge deliberately does not snap up to the ceiling when
         * the ceiling jumps.
         *
         * This is the difference between a ramp and a staircase, and it is the
         * whole reason the press looked stepwise next to the anger. press_target
         * is recomputed once per 20 ms key service pass as hold_ms * 160 / 1250,
         * so it moves in 2.56-level jumps 50 times a second. A gauge that follows
         * it -- whether by catching up within one frame or by walking at 3 per
         * frame -- reproduces those 50 Hz steps exactly. The anger has never had
         * this problem because fury_gauge adds to itself and never consults a
         * target.
         *
         * Here the gauge climbs at CIRNO_PRESS_RISE_STEP per frame on its own
         * clock and stops when it reaches the ceiling. The ceiling still bounds
         * how far the charge can go before the threshold, so the release is still
         * the brightest instant, but the motion between two ceilings is smooth. */
        /* Rise at a fixed rate every frame, and let press_target be nothing but
         * a CEILING that is approached rather than snapped to.
         *
         * press_target is recomputed once per 20 ms key service pass as
         * hold_ms * 160 / 1250, so it moves in 2.56-level jumps 50 times a
         * second. Clamping the gauge to that value each frame reproduced the
         * jumps exactly: measured on the host, the drawn level went
         * 8, 8, 11, 11, 14, 14, 16, 16 -- every value repeated twice, because
         * the gauge reached the ceiling on one frame and had to wait for the
         * next service pass. That is the stair-stepping the user reported.
         *
         * The ceiling is now only consulted to decide whether the gauge may keep
         * rising, and the gauge walks at CIRNO_PRESS_RISE_STEP regardless. When
         * the ceiling is a little ahead the gauge keeps moving; when it is behind
         * (the threshold was reached and the target clamped) the gauge stops.
         * The anger has always worked this way: fury_gauge adds to itself and
         * never reads a target. */
        /* Smooth approach, not a clamp.
         *
         * press_target arrives once per 20 ms service pass and moves in
         * 2.56-level jumps. With a plain "+3 then clamp to the ceiling" the gauge
         * reached the ceiling within ONE frame and then had to wait, so the
         * drawn level was exactly the 20 ms target: measured 3,3,6,6,8,8,11,11,
         * 14,14 -- every value repeated twice, which is the stair-stepping the
         * user reported.
         *
         * Taking a fraction of the remaining gap instead makes the gauge trail
         * the target by a few frames and interpolate between its steps, so the
         * strip is fed a continuous ramp at the frame rate. The gap term is
         * bounded below by 1 so the gauge always converges (an integer fraction
         * of a small gap rounds to zero and would stall), and bounded above by
         * CIRNO_PRESS_RISE_STEP so a big step in the target cannot jump.
         *
         * The anger has never needed this because fury_gauge adds to itself every
         * frame and reads no target at all. This is the smallest change that
         * gives the press the same property while keeping the target as the
         * authority on how far the charge may go before the threshold. */
        uint8_t ceiling = press_target;

        if (press_gauge < ceiling)
        {
            uint8_t gap = (uint8_t)(ceiling - press_gauge);
            uint8_t step = (uint8_t)(gap / 2U);

            if (step == 0U)
            {
                step = 1U;
            }
            if (step > CIRNO_PRESS_RISE_STEP)
            {
                step = (uint8_t)CIRNO_PRESS_RISE_STEP;
            }
            if (step > gap)
            {
                step = gap;
            }
            press_gauge = (uint8_t)(press_gauge + step);
        }
    }
    else if (press_gauge > press_target)
    {
        /* Falls at its own rate, not the rise rate. A release should be felt as a
         * release -- slower than the catch, faster than the anger's lazy decay,
         * because a key press is a deliberate act and the finger wants to see it
         * land. */
        if (press_gauge > CIRNO_PRESS_FALL_STEP)
        {
            press_gauge = (uint8_t)(press_gauge - CIRNO_PRESS_FALL_STEP);
        }
        else
        {
            press_gauge = 0U;
        }
    }

    /* Tremor, armed only at the ceiling -- the same guard the anger uses
     * ("if (250 < FuryGauge)"). Below the ceiling the gauge is still rising, and
     * a strip that trembled during the ramp would make the ramp unreadable. */
    if (press_gauge > CIRNO_PRESS_PULSATION_ARM)
    {
        press_pulsation = (uint8_t)(press_pulsation + CIRNO_PRESS_PULSATION_STEP);
        if (press_pulsation > CIRNO_PRESS_PULSATION_MAX)
        {
            press_pulsation = 0U;
        }
    }
    else
    {
        /* Disarmed on the way down, so the release starts from a steady level
         * rather than from wherever the sawtooth happened to be. */
        press_pulsation = 0U;
    }

    /* The anger gauge walks at the bottom of update(), where the reference has
     * it -- after the pixels have been sent, so this frame is drawn at the
     * previous gauge and the ramp starts on the next one. Stepping it here
     * rather than in the touch handler is what keeps the ramp tied to the
     * frame clock: LED_Animation_SetAngry() only ever raises or clears a
     * flag, and how fast the strip gets angry is not its business. */
    if (fury_active != 0U)
    {
        if (fury_gauge <= (uint8_t)(255U - CIRNO_ANGRY_RISE_STEP))
        {
            fury_gauge = (uint8_t)(fury_gauge + CIRNO_ANGRY_RISE_STEP);
        }
        else
        {
            fury_gauge = 255U;
        }
        if (fury_gauge < 255U)
        {
            fury_gauge = (uint8_t)(fury_gauge + CIRNO_ANGRY_FLOOR_STEP);
        }
        /* Tremor, armed only at the ceiling -- the reference's "if (250 <
         * FuryGauge)" guard. Note it is not reset when the gauge dips back
         * under 250 while the chest is still held; the reference keeps the last
         * phase too, and the gauge is back at 255 within a frame. */
        if (fury_gauge > CIRNO_PULSATION_ARM_GAUGE)
        {
            pulsation = (uint8_t)(pulsation + CIRNO_PULSATION_STEP);
            if (pulsation > CIRNO_PULSATION_MAX)
            {
                pulsation = 0U;
            }
        }
    }
    else
    {
        /* Releasing the chest clears the tremor immediately, as the reference's
         * else branch does, so the strip stops trembling on the frame the
         * finger leaves rather than after the brightness has decayed. */
        pulsation = 0U;

        if (fury_gauge != 0U)
        {
            /* The reference's falling arm is "if (0 < FuryGauge - 12) -= 12; if
             * (0 < FuryGauge) -= 1;", which leaves a gauge of 12 or less to be
             * walked down by the floor step alone. Kept as-is so the tail of the
             * fall looks the same as the reference's. */
            if (fury_gauge > CIRNO_ANGRY_FALL_STEP)
            {
                fury_gauge = (uint8_t)(fury_gauge - CIRNO_ANGRY_FALL_STEP);
            }
            if (fury_gauge > 0U)
            {
                fury_gauge = (uint8_t)(fury_gauge - CIRNO_ANGRY_FLOOR_STEP);
            }
        }
    }

    /* One frame's lease: a 50 Hz style raises it again on the next frame it
     * wants the state held, and every other renderer gets the ordinary chase. */
    reference_chase = CHASE_NORMAL;

    if (skip_ws2812_show == 0U)
    {
        WS2812_Show();
    }
}

/* ---- ripple pattern (LED_PATTERN_RIPPLE) ---------------------------------- */

static void DecayFlash(void)
{
    uint8_t i;

    /* Step down one level every CIRNO_DECAY_STEPS frames, which stretches the
     * fade to exactly that multiple of its original length while keeping the
     * original linear ramp. */
    decay_phase = (uint8_t)((decay_phase + 1U) % CIRNO_DECAY_STEPS);
    if (decay_phase != 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash[i] > 0U)
        {
            --flash[i];
        }
    }
}

/* Command one LED of the ripple. A hard switch back to the base colour made
 * every sparkle end in a visible pop, so the flash amount drives a continuous
 * mix of brightness, saturation and hue back down to the resting state. */
static void RippleStyle(uint8_t index)
{
    uint8_t amount = flash[index];
    uint8_t mix = Fraction8(amount, ripple_flash_max_table[brightness]);

    LedCommandBlend(index, mix, flash_hue[index], CIRNO_FLASH_SATURATION,
                    amount);
}

static void RenderRipple(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        RippleStyle(i);
    }
}

static uint8_t RandomFlashValue(uint16_t value)
{
    uint8_t low = ripple_flash_min_table[brightness];
    uint8_t high = ripple_flash_max_table[brightness];
    /* Widened deliberately: a full 0..255 range would make high - low + 1
     * equal 256, which wraps to 0 in uint8_t and turns the modulo below into a
     * division by zero. */
    uint16_t width = (uint16_t)high - (uint16_t)low + 1U;

    return (uint8_t)(low + (value % width));
}

static void StartRipple(void)
{
    uint16_t value = NextRandom();

    ripple_head = (uint8_t)(value % WS2812_LED_COUNT);
    /* Clockwise (increasing logical index) is the common case. */
    ripple_direction = ((value & 3U) == 0U) ? 0U : 1U;
    ripple_remaining = (uint8_t)(1U + ((value >> 3U) & 3U));
    flash[ripple_head] = RandomFlashValue((uint16_t)(value >> 5U));
    flash_hue[ripple_head] = CirnoSparkleHue() & 0x7FFU;
    snap_pending[ripple_head] = 1U; /* a sparkle lands, it does not swell */
}

static void AdvanceRipple(uint16_t random_value)
{
    uint8_t next = ripple_head;

    if (ripple_remaining == 0U)
    {
        return;
    }

    if (ripple_direction != 0U)
    {
        if (next + 1U >= WS2812_LED_COUNT)
        {
            ripple_remaining = 0U;
            return;
        }
        ++next;
    }
    else
    {
        if (next == 0U)
        {
            ripple_remaining = 0U;
            return;
        }
        --next;
    }

    ripple_head = next;
    flash[next] = RandomFlashValue(random_value);
    flash_hue[next] = CirnoSparkleHue() & 0x7FFU;
    snap_pending[next] = 1U;
    --ripple_remaining;
}

static void StartSweep(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = 0U;
    }
    /* Light the first slot immediately so the mode change has no blank frame. */
    flash[0] = RandomFlashValue(NextRandom());
    flash_hue[0] = CirnoBaseHue(0);
    snap_pending[0] = 1U;
    sweep_index = 1U;
    sweep_wait = CIRNO_SWEEP_HOLD_FRAMES;
}

static void AdvanceSweep(uint16_t random_value)
{
    if (sweep_wait > 0U)
    {
        --sweep_wait;
        return;
    }

    /* Do NOT clear the other slots: DecayFlash already fades them out, which
     * gives the sweep the same soft recovery as a sparkle instead of a snap
     * back to the base colour. The result is a short comet trail. */
    if (sweep_index < WS2812_LED_COUNT)
    {
        flash[sweep_index] = RandomFlashValue(random_value);
        flash_hue[sweep_index] = CirnoBaseHue(sweep_index);
        snap_pending[sweep_index] = 1U;
        ++sweep_index;
        sweep_wait = CIRNO_SWEEP_HOLD_FRAMES;
    }
}

static void AdvanceRippleMode(void)
{
    DecayFlash();

    if (sweep_active != 0U)
    {
        AdvanceSweep(NextRandom());
        if (sweep_index >= WS2812_LED_COUNT && sweep_wait == 0U)
        {
            sweep_active = 0U;
            ripple_events = 0U;
            event_wait = CIRNO_EVENT_MIN_FRAMES;
        }
    }
    else if (ripple_remaining != 0U)
    {
        if (ripple_wait > 0U)
        {
            --ripple_wait;
        }
        else
        {
            AdvanceRipple(NextRandom());
            ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
        }
    }
    else if (event_wait > 0U)
    {
        --event_wait;
    }
    else if (ripple_events >= CIRNO_RIPPLE_EVENTS)
    {
        sweep_active = 1U;
        StartSweep();
    }
    else
    {
        StartRipple();
        ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
        ++ripple_events;
        event_wait = (uint8_t)(CIRNO_EVENT_MIN_FRAMES +
                              (NextRandom() %
                               (CIRNO_EVENT_MAX_FRAMES -
                                CIRNO_EVENT_MIN_FRAMES + 1U)));
    }
}

/* ---- icy patterns (KNMK-0002A_Cirduino_Basic modes 0 and 1) --------------- */

/* The reference's icy() writes V[] and, on a hit, V_raw[]; update() then chases
 * V_raw toward V by (V - V_raw) / 30, with a fixed half-level step below V_raw
 * 16. That chase is the shared one in LedUpdate() and it is already the
 * reference's formula -- what the icy styles need on top of it is the RATE. The
 * reference runs it at 50 Hz and this board at 100 Hz, so the icy value is
 * stepped on every other board frame and stands on the frame between.
 *
 * The style therefore writes the ACTUAL value, which is exactly what icy() does
 * (V_raw[led] = V[led] on a hit, V_raw[led] = V_last[led] on a sub-mode B
 * miss); every other part of the two-layer model is unchanged. */
static void AdvanceIcyMode(void)
{
    uint8_t i;
    uint8_t stepped = (pattern_mode == LED_PATTERNICY_STEPPED) ? 1U : 0U;
    uint16_t odds = stepped ? CIRNO_ICY_B_FLARE_ODDS : CIRNO_ICY_FLARE_ODDS;

    /* Let the menu's return transition reach the pattern before resuming hits. */
    if (menu_transition != 0U)
    {
        return;
    }

    /* One reference frame per two board frames. The frame in between is the one
     * that makes the output 100 Hz, so it shows what the reference frame
     * produced: CHASE_HOLD stops LedUpdate() from chasing a second time and
     * halving the reference's time constants. */
    flare_phase ^= 1U;
    if (flare_phase == 0U)
    {
        reference_chase = CHASE_HOLD;
        return;
    }
    reference_chase = CHASE_REFERENCE;

    /* S[] decays toward zero, once per reference frame, for every LED and for
     * both sub-modes -- the reference does this above its sub-mode branches.
     * The floor is zero because S[] is float and update()'s constrain() is what
     * ends the decay: nothing here wraps back to the top, and the eight-bit
     * underflow an earlier note in this repository assumed does not exist. */
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash_sat[i] > CIRNO_ICY_SAT_DECAY)
        {
            flash_sat[i] = (uint8_t)(flash_sat[i] - CIRNO_ICY_SAT_DECAY);
        }
        else
        {
            flash_sat[i] = 0U;
        }
    }

    /* Quiet mode is the reference's icy sub-mode C: no roll for a new flare.
     * Nothing else has to be aged here any more -- the value the style wrote
     * lives in raw_val_half, so update()'s chase walks an existing flare (and a
     * Note On, which is the same field) down to the base on its own, and
     * sub-mode B's hold is inside the loop this branch skips. That is why the
     * old decay of its own is gone rather than merely moved. */
    if (quiet_mode != 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if ((NextRandom() % odds) != 0U)
        {
            /* Sub-mode B's hold: V_raw[led] = V_last[led] is an assignment to
             * the actual value, so the point freezes at the level its last hit
             * gave it instead of fading. Sub-mode A leaves the value to the
             * chase. */
            if (stepped != 0U)
            {
                raw_val_half[i] = (uint16_t)icy_last_value[i] * 2U;
                value_fraction[i] = 0U;
            }
            continue;
        }
        if ((i == icy_last_led) || (snap_pending[i] != 0U))
        {
            icy_last_led = i;
            continue;
        }
        icy_last_led = i;

        /* The hit's level. Sub-mode B draws from the whole base..twinkle range
         * rather than always jumping to the top, and the draw is max-exclusive
         * (Arduino's random(min,max)); the width is widened so that a table
         * whose top is 255 cannot wrap it to zero. */
        flash[i] = stepped
                       ? (uint8_t)(icy_base_table[brightness] +
                                   (NextRandom() %
                                    (uint16_t)(icy_flare_table[brightness] -
                                               icy_base_table[brightness])))
                       : icy_flare_table[brightness];
        icy_last_value[i] = flash[i];
        /* Both V and V_raw equal the hit level for this reference frame. */
        snap_pending[i] = 1U;

        uint16_t draw = (uint16_t)(CIRNO_ICY_SAT_MIN +
                                   (NextRandom() % CIRNO_ICY_SAT_WIDTH));
        if ((NextRandom() % 100U) >= 100U - CIRNO_ICY_ACCENT_ODDS)
        {
            flash_hue[i] = HueFromDegrees(CIRNO_ICY_ACCENT_HUE_DEG);
            flash_sat[i] = CIRNO_ICY_ACCENT_SAT;
        }
        else
        {
            flash_sat[i] = (draw > CIRNO_ICY_SAT_MAX) ? (uint8_t)CIRNO_ICY_SAT_MAX
                                                      : (uint8_t)draw;
            flash_hue[i] = HueFromDegrees(CIRNO_ICY_HUE_MIN_DEG +
                                          (NextRandom() % CIRNO_ICY_HUE_SPAN_DEG));
        }
    }
}

static void RenderIcyMode(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t base = icy_base_table[brightness];
        uint8_t level = (snap_pending[i] != 0U) ? flash[i]
                                               : (uint8_t)(raw_val_half[i] / 2U);

        /* Keep the selected hue during the flash and restore this board's
         * standby palette when the flash has settled. */
        cmd_hue[i] = (level > base) ? flash_hue[i] : CirnoBaseHue(i);
        /* The saturation is the reference's own number with the board's resting
         * saturation as its floor. icy() writes S and V independently, so the
         * colour must not ride the value's fade; the floor is what keeps the
         * standby band at CIRNO_BASE_SATURATION once S has decayed to zero. */
        cmd_sat[i] = (flash_sat[i] > CIRNO_BASE_SATURATION)
                         ? flash_sat[i]
                         : (uint8_t)CIRNO_BASE_SATURATION;
        /* A Note On -- and a brightness change -- arrive as flash[] plus
         * snap_pending, so they reach the actual layer through cmd_val the way
         * they always have. Everything else is the base, i.e. the reference's
         * V[led] = icy_brightnessTable[_brightness]. */
        cmd_val[i] = (snap_pending[i] != 0U) ? flash[i]
                                            : icy_base_table[brightness];
    }
}

/* ---- flow patterns: rainbow and gaming (the phase fan) ------------------- */

/* Both flow patterns are one style with a different phase per LED. All of the
 * sense of flow comes from that per-LED phase offset -- the style itself never
 * moves anything by itself.
 *
 * Phase is allocated along the logical index, which on this board already is the
 * physical chain order (logical 0 is the fourth LED along the wire). Getting
 * this wrong is the classic symptom: a segment that sits still or jumps. */

static void RenderRainbow(void)
{
    uint8_t i;
    int32_t wheel = (int32_t)(rainbow_cnt_q8 >> 8);

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        /* The twinkle amount stands in for the commanded value, so it has to
         * blend down onto the base rather than switch to it: a plain
         * "flash or base" choice drops from V 1 to V 25 in one frame. */
        uint8_t fraction = Fraction8(flash[i], rainbow_twinkle_table[brightness]);

        cmd_hue[i] = HueWrap(wheel - (int32_t)HueFromDegrees(
                                        ((uint32_t)i *
                                         CIRNO_RAINBOW_PHASE_STEP_DEG)));
        cmd_sat[i] = CIRNO_RAINBOW_SAT;
        cmd_val[i] = Blend8(rainbow_base_table[brightness], flash[i], fraction);
    }
}

static void AdvanceRainbow(void)
{
    uint8_t i;

    /* The slow wheel is stepped by LedUpdate(), not here. Only the twinkle needs
     * per-frame work: one roll per LED, gated to every other frame for the same
     * 100 Hz reason as the icy flare, and it fades on its own because the
     * commanded value drops back to the base and update() chases it down. */
    flare_phase ^= 1U;
    if (flare_phase == 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if ((NextRandom() % CIRNO_RAINBOW_TWINKLE_ODDS) != 0U)
        {
            continue;
        }
        if (i == icy_last_led)
        {
            continue; /* the reference guards against the same LED twice */
        }
        icy_last_led = (uint8_t)i;
        flash[i] = rainbow_twinkle_table[brightness];
        snap_pending[i] = 1U;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash[i] > 0U)
        {
            --flash[i];
        }
    }
}

static void RenderGaming(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        /* The reference maps a uint8_t counter that has already had the per-LED
         * phase subtracted onto 0..255 -> 0..360 degrees. The subtraction is
         * meant to wrap mod 256: that wrap is what spreads the hues, and it is
         * also why its "multiply the step" trick silently breaks in this
         * domain. */
        uint8_t phase = (uint8_t)((uint32_t)i * CIRNO_GAMING_PHASE_UNITS);
        uint8_t position = (uint8_t)(gaming_cnt - phase);
        uint32_t degrees = ((uint32_t)position * 360U) / 255U;
        uint16_t wheel_hue;
        uint8_t  amount = flash[i];
        uint8_t  mix;

        /* The reference's map(0,255 -> 0,360) lands on 360 for position 255.
         * Its own wrap only catches values strictly above 360, so 360 survives
         * there and relies on the pixel library aliasing it back to red. Fold it
         * explicitly rather than leaning on the modulo further downstream. */
        wheel_hue = HueFromDegrees((degrees >= 360U) ? 0U : degrees);

        /* A Note On has to be visible here too. The reference's gaming() reads
         * no flash state at all -- it is a pure function of gaming_cnt -- so
         * porting it literally made LED_Animation_NoteOn() a no-op whenever
         * this pattern was selected, and gaming is on the skirt-touch cycle
         * (icy A -> icy B -> gaming), i.e. one press away from the default.
         * The USB-MIDI personality can be switched to while gaming is running,
         * so a silent note is a real state, not a corner case.
         *
         * The blend is the same one RenderRainbow() uses: the flash amount
         * drives a mix from the wheel colour to the note's own colour, so a hit
         * reads as the flowing strip briefly catching a different hue rather
         * than as a new effect layered on top. */
        mix = Fraction8(amount, gaming_value_table[brightness]);

        cmd_hue[i] = HueBlend(wheel_hue, flash_hue[i], mix);
        cmd_sat[i] = Blend8(CIRNO_GAMING_SAT, flash_sat[i], mix);
        cmd_val[i] = Blend8(gaming_value_table[brightness], amount, mix);
    }
}

static void AdvanceGaming(void)
{
    uint8_t i;

    /* The fast wheel is stepped by LedUpdate(), so there is no per-frame work
     * for the flow itself. What does need work is the flash counter: now that
     * RenderGaming() reads it, something has to take it back down, or a Note On
     * would leave one LED permanently tinted -- the same "never goes out"
     * failure that quiet mode had. Same schedule as the icy decay (one level
     * every CIRNO_DECAY_STEPS frames) and the same floor, so a note fades at a
     * rate that matches every other pattern's sparkle. */
    if (decay_phase != 0U)
    {
        decay_phase = (uint8_t)((decay_phase + 1U) % CIRNO_DECAY_STEPS);
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash[i] > icy_base_table[brightness])
        {
            --flash[i];
        }
    }

    decay_phase = (uint8_t)((decay_phase + 1U) % CIRNO_DECAY_STEPS);
}

/* ---- probe activity: MoePCB::masterspark, three stages -------------------- */

/* Stable warm hue for one LED of the activity charge. The reference redraws a
 * random hue per LED per frame; that is the flicker the user reported. Here the
 * hue sits at a fixed position in the same 30..90 degree warm band, with a slow
 * triangle wave travelling along the chain so the glow still breathes without
 * ever jumping colour. */
static uint16_t ActivityChargeHue(uint8_t index)
{
    uint32_t period = (uint32_t)CIRNO_ACTIVITY_CHARGE_WAVE_HALF * 2U;
    uint32_t phase = ((uint32_t)general_cnt + (uint32_t)index * 8U) % period;
    uint32_t base_deg = CIRNO_ACTIVITY_CHARGE_HUE_MIN +
                        ((uint32_t)index * CIRNO_ACTIVITY_CHARGE_HUE_SPAN) /
                        (WS2812_LED_COUNT - 1U);
    int32_t wave;

    if (phase >= CIRNO_ACTIVITY_CHARGE_WAVE_HALF)
    {
        phase = period - phase;
    }
    wave = (int32_t)((phase * (2U * CIRNO_ACTIVITY_CHARGE_WAVE_STEPS)) /
                     CIRNO_ACTIVITY_CHARGE_WAVE_HALF) -
           (int32_t)CIRNO_ACTIVITY_CHARGE_WAVE_STEPS;
    return (uint16_t)(((int32_t)HueFromDegrees(base_deg) + wave +
                       (int32_t)CIRNO_HUE_STEPS) % (int32_t)CIRNO_HUE_STEPS);
}

/* masterspark_charge(): the whole strip winds up towards a warm glow. */
static void ActivityCharge(void)
{
    uint8_t i;
    uint8_t target = (uint8_t)(((uint32_t)activity_gauge *
                                CIRNO_ACTIVITY_CHARGE_VALUE) /
                               CIRNO_ACTIVITY_RELEASE_GAUGE);
    int32_t target_q8 = (int32_t)target * 256;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        int32_t level = (int32_t)activity_level_q8[i];
        int32_t gap = target_q8 - level;
        int32_t step;

        if (gap != 0)
        {
            step = gap / (int32_t)CIRNO_ACTIVITY_CHARGE_SMOOTH_DIV;
            if (step == 0)
            {
                step = (gap > 0) ? 1 : -1;
            }
            if (step > (int32_t)CIRNO_ACTIVITY_CHARGE_MAX_STEP_Q8)
            {
                step = (int32_t)CIRNO_ACTIVITY_CHARGE_MAX_STEP_Q8;
            }
            else if (step < -(int32_t)CIRNO_ACTIVITY_CHARGE_MAX_STEP_Q8)
            {
                step = -(int32_t)CIRNO_ACTIVITY_CHARGE_MAX_STEP_Q8;
            }
            if (((gap > 0) && (step > gap)) || ((gap < 0) && (step < gap)))
            {
                step = gap;
            }
            level += step;
            if (level < 0)
            {
                level = 0;
            }
            else if (level > (int32_t)CIRNO_ACTIVITY_HAKKERO_VALUE * 256)
            {
                /* Upper bound is the display ceiling, not the charge target:
                 * when the release burst hands back to the charge tail, each
                 * LED must keep its brightness and ease down, not clamp to 80
                 * in one frame. */
                level = (int32_t)CIRNO_ACTIVITY_HAKKERO_VALUE * 256;
            }
            activity_level_q8[i] = (uint16_t)level;
        }

        activity_hue[i] = ActivityChargeHue(i);
        activity_sat[i] = CIRNO_ACTIVITY_CHARGE_SAT;
        activity_val[i] = (uint8_t)(activity_level_q8[i] >> 8U);
    }
}

/* masterspark(): a bright pulse travelling the chain, with one LED pinned
 * super-bright for the whole release. The reference emits one-frame full-bright
 * turns and re-rolls every hue each frame; on the strip that read as a strobe
 * rather than a release. This keeps the same 400 ms period and 20-frame release
 * window, but turns each LED's peak into a smooth triangular travelling wave and
 * low-passes its brightness at the 100 Hz frame rate, so the burst builds and
 * collapses continuously instead of jumping 0/244 levels in one frame. */
static void ActivityRelease(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t phase = (uint8_t)(((uint32_t)i * CIRNO_ACTIVITY_PHASE_MAX) /
                                  (WS2812_LED_COUNT - 1U));
        /* Per-LED phase subtraction off the shared counter is what makes the
         * pulse travel; the uint8_t counter's wrap at 256 is load-bearing, and
         * the difference can go negative, hence WrapDelta. */
        uint8_t local = WrapDelta((int32_t)general_cnt - (int32_t)phase,
                                  CIRNO_ACTIVITY_PULSE_PERIOD);
        uint8_t dist = (local > (uint8_t)(CIRNO_ACTIVITY_PULSE_PERIOD / 2U))
                           ? (uint8_t)(CIRNO_ACTIVITY_PULSE_PERIOD - local)
                           : local;
        uint8_t frac = 0U;
        uint8_t target_val;
        uint16_t target_hue = ActivityChargeHue(i);
        uint8_t target_sat = CIRNO_ACTIVITY_CHARGE_SAT;
        int32_t level = (int32_t)activity_level_q8[i];
        int32_t target_q8;
        int32_t gap;
        int32_t step;
        uint8_t level_v;
        uint8_t rise;

        if (i == CIRNO_ACTIVITY_HAKKERO_INDEX)
        {
            target_val = (uint8_t)CIRNO_ACTIVITY_HAKKERO_VALUE;
            target_hue = HueFromDegrees(CIRNO_ACTIVITY_PULSE_HUE_MIN +
                                        (CIRNO_ACTIVITY_PULSE_HUE_SPAN / 2U));
            target_sat = (uint8_t)CIRNO_ACTIVITY_HAKKERO_SAT;
            frac = 255U;
        }
        else
        {
            if (dist < CIRNO_ACTIVITY_RELEASE_PULSE_WIDTH)
            {
                frac = (uint8_t)(((uint16_t)(CIRNO_ACTIVITY_RELEASE_PULSE_WIDTH -
                                             dist) * 255U) /
                                 CIRNO_ACTIVITY_RELEASE_PULSE_WIDTH);
            }
            target_val = (uint8_t)(CIRNO_ACTIVITY_PULSE_BASE +
                                   (((uint32_t)(CIRNO_ACTIVITY_HAKKERO_VALUE -
                                                CIRNO_ACTIVITY_PULSE_BASE) *
                                     frac) / 255U));
        }

        target_q8 = (int32_t)target_val * 256;
        gap = target_q8 - level;
        if (gap != 0)
        {
            step = gap / (int32_t)CIRNO_ACTIVITY_RELEASE_SMOOTH_DIV;
            if (step == 0)
            {
                step = (gap > 0) ? 1 : -1;
            }
            if (step > (int32_t)CIRNO_ACTIVITY_RELEASE_MAX_STEP_Q8)
            {
                step = (int32_t)CIRNO_ACTIVITY_RELEASE_MAX_STEP_Q8;
            }
            else if (step < -(int32_t)CIRNO_ACTIVITY_RELEASE_MAX_STEP_Q8)
            {
                step = -(int32_t)CIRNO_ACTIVITY_RELEASE_MAX_STEP_Q8;
            }
            if (((gap > 0) && (step > gap)) || ((gap < 0) && (step < gap)))
            {
                step = gap;
            }
            level += step;
            if (level < 0)
            {
                level = 0;
            }
            else if (level > (int32_t)CIRNO_ACTIVITY_HAKKERO_VALUE * 256)
            {
                level = (int32_t)CIRNO_ACTIVITY_HAKKERO_VALUE * 256;
            }
            activity_level_q8[i] = (uint16_t)level;
        }

        level_v = (uint8_t)(activity_level_q8[i] >> 8U);
        if (level_v <= CIRNO_ACTIVITY_PULSE_BASE)
        {
            rise = 0U;
        }
        else
        {
            rise = (uint8_t)(((uint32_t)(level_v - CIRNO_ACTIVITY_PULSE_BASE) *
                              255U) /
                             (CIRNO_ACTIVITY_HAKKERO_VALUE -
                              CIRNO_ACTIVITY_PULSE_BASE));
        }

        {
            uint16_t base_hue = ActivityChargeHue(i);
            uint16_t bright_hue = (i == CIRNO_ACTIVITY_HAKKERO_INDEX)
                                      ? target_hue
                                      : HueFromDegrees(CIRNO_ACTIVITY_PULSE_HUE);
            uint8_t bright_sat = (i == CIRNO_ACTIVITY_HAKKERO_INDEX)
                                     ? target_sat : 255U;

            activity_hue[i] = HueBlend(base_hue, bright_hue, rise);
            activity_sat[i] = Blend8(CIRNO_ACTIVITY_CHARGE_SAT, bright_sat, rise);
        }
        activity_val[i] = level_v;
    }
}

static void RenderActivity(void)
{
    if (activity_gauge >= CIRNO_ACTIVITY_RELEASE_GAUGE)
    {
        /* Latch the release stage until the gauge finishes decaying. Without
         * the latch the tail dropped back into ActivityCharge at gauge 39,
         * changing both the palette and the brightness source in one frame
         * (measured as a 31-level jump on the strip). */
        activity_release_latched = 1U;
    }
    if (activity_release_latched != 0U)
    {
        ActivityRelease();
    }
    else
    {
        ActivityCharge();
    }
}

static void ResetActivityPresentation(void)
{
    uint8_t i;

    activity_mix = 0U;
    activity_release_latched = 0U;
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        activity_hue[i] = 0U;
        activity_sat[i] = 0U;
        activity_val[i] = 0U;
        activity_level_q8[i] = 0U;
    }
}

/* Advance the pattern <-> activity crossfade once per rendered frame.
 *
 * Both directions use a fixed per-frame step so the transition has the same
 * duration regardless of distance, and because it is stepped here every
 * 10 ms frame the blend itself cannot fall back to the touch/network service
 * cadence. The activity stage is hidden while the boot ramp or the menu owns
 * the strip, so the mixer is parked at zero in those modes. */
static void AdvanceActivityPresentation(void)
{
    uint8_t i;
    uint8_t visible = (boot_frames >= CIRNO_BOOT_FRAMES) && (menu_active == 0U);

    if (visible == 0U)
    {
        if (activity_mix != 0U)
        {
            ResetActivityPresentation();
        }
        else
        {
            for (i = 0U; i < WS2812_LED_COUNT; ++i)
            {
                activity_level_q8[i] = 0U;
            }
        }
        return;
    }
    if (activity_gauge != 0U)
    {
        uint16_t next = (uint16_t)activity_mix + CIRNO_ACTIVITY_FADE_STEP;
        activity_mix = (next >= 255U) ? 255U : (uint8_t)next;
    }
    else if (activity_mix != 0U)
    {
        if (activity_mix > CIRNO_ACTIVITY_FADE_STEP)
        {
            activity_mix = (uint8_t)(activity_mix - CIRNO_ACTIVITY_FADE_STEP);
        }
        else
        {
            activity_mix = 0U;
            activity_release_latched = 0U;
            for (i = 0U; i < WS2812_LED_COUNT; ++i)
            {
                activity_level_q8[i] = 0U;
            }
        }
    }
}

static void AdvanceActivity(void)
{
    uint8_t hold = (local_charge_gauge > remote_charge_gauge)
                       ? local_charge_gauge : remote_charge_gauge;

    /* A held charge meter is an explicit level; an existing release burst
     * (gauge above the hold) still fades down to it instead of being cut. */
    if (activity_gauge > hold)
    {
        --activity_gauge;
    }
    else if (activity_gauge < hold)
    {
        activity_gauge = hold;
    }
}

/* ---- twinklestar patterns (LED_PATTERN_STAR, LED_PATTERN_STAR_B) ---------- */

/* There is no amount counter here, which is what makes this style cheap: a hit
 * writes the level into the commanded value and snaps it, and the very next
 * frame commands the base again and lets the update() chase do the fading.
 * flash_hue / flash_sat are borrowed for the per-point colour and its
 * saturation "burn off"; both are idle whenever this pattern is not selected.
 *
 * The two sub-modes of the reference differ in one line: B assigns
 * V_raw[led] = V_last[led] on a miss. A fades; B is pulled back to the level its
 * last hit drew on every miss and then chased down from there again, which is
 * what makes a struck point sit near its hit instead of fading out. They are
 * otherwise the same style, which is why they share the renderer and the colour
 * helper and differ only in the advance function. */
static void RenderStar(void)
{
    uint8_t i;
    /* B's strikes land on the level the hit drew (it is the only place that
     * level is stored), while A's always land on the twinkle table's top. */
    uint8_t holds = (pattern_mode == LED_PATTERN_STAR_B) ? 1U : 0U;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        cmd_hue[i] = flash_hue[i];
        cmd_sat[i] = flash_sat[i];
        /* The advance functions have already run this beat, so snap_pending is
         * the record of "struck on this very frame" -- LedUpdate clears it after
         * the snapshot is taken. Reading it here is what stops this renderer from
         * overwriting the level the advance just asked for; without it the
         * commanded value would go straight back to the base and no point would
         * ever be struck. */
        if (snap_pending[i] != 0U)
        {
            cmd_val[i] = (holds != 0U) ? star_hold_value[i]
                                       : star_twinkle_table[brightness];
        }
        else
        {
            /* The base is the chase target on every other frame, for B as well
             * as A: B's "hold" is an assignment the advance makes to the ACTUAL
             * value (the reference's V_raw = V_last), and update() then chases it
             * toward this base. Targeting the hold here instead would freeze the
             * point exactly at V_last, one chase step above what the reference
             * draws. */
            cmd_val[i] = star_base_table[brightness];
        }
    }
}

/* The hit's colour, shared by both sub-modes because the reference's two
 * branches are the same code down to the draw order.
 *
 * `exclusive` selects the reference's max-exclusive ranges -- random(30,60) is
 * 30..59 and random(140,250) is 140..249. Sub-mode B passes 1, because B is
 * being aligned with the reference here. Sub-mode A keeps the inclusive ranges
 * this port was written with: changing them would alter STAR-A, which the
 * alignment freezes.
 *
 * STAR-A retains its prior color path. STAR-B follows the reference draw order:
 * random S=210..329 is assigned to S_raw and clamped to 255, then either hue
 * branch sets the commanded saturation to 180. */
static void StarHitColour(uint8_t index, uint8_t exclusive)
{
    uint8_t blue_span = (exclusive != 0U)
                            ? (uint8_t)CIRNO_STAR_BLUE_HUE_SPAN_DEG
                            : (uint8_t)(CIRNO_STAR_BLUE_HUE_SPAN_DEG + 1U);
    uint8_t yellow_span = (exclusive != 0U)
                              ? (uint8_t)CIRNO_STAR_HUE_SPAN_DEG
                              : (uint8_t)(CIRNO_STAR_HUE_SPAN_DEG + 1U);

    uint16_t sat_draw = 0U;
    if (exclusive != 0U)
    {
        sat_draw = (uint16_t)(CIRNO_ICY_SAT_MIN +
                              (NextRandom() % CIRNO_ICY_SAT_WIDTH));
    }

    uint16_t colour_roll = NextRandom() % 100U;
    uint8_t blue = (exclusive != 0U) ? (colour_roll >= 100U - CIRNO_STAR_BLUE_ODDS)
                                      : (colour_roll < CIRNO_STAR_BLUE_ODDS);
    if (exclusive != 0U)
    {
        uint32_t actual = (9U * (uint32_t)sat_draw +
                           CIRNO_STAR_SATURATION) * 256U / 10U;
        uint32_t ceiling = CIRNO_ICY_SAT_MAX * 256U;
        star_hit_sat_value[index] =
            (uint16_t)((actual > ceiling) ? ceiling : actual);
        star_hit_sat_pending[index] = 1U;
    }

    if (blue != 0U)
    {
        flash_hue[index] = HueFromDegrees(CIRNO_STAR_BLUE_HUE_MIN_DEG +
                                         (NextRandom() % blue_span));
    }
    else
    {
        flash_hue[index] = HueFromDegrees(CIRNO_STAR_HUE_MIN_DEG +
                                         (NextRandom() % yellow_span));
    }
    flash_sat[index] = CIRNO_STAR_SATURATION;
    snap_pending[index] = 1U; /* a point is struck, it does not swell */
}

/* The reference drops the commanded saturation by three per frame so a point
 * desaturates as it fades. Both sub-modes do it, before their own branch; A
 * calls this every frame, B once per reference frame (see AdvanceStarHold). */
static void StarSaturationDecay(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash_sat[i] > CIRNO_STAR_SAT_DECAY)
        {
            flash_sat[i] = (uint8_t)(flash_sat[i] - CIRNO_STAR_SAT_DECAY);
        }
        else
        {
            flash_sat[i] = 0U;
        }
    }
}

static void AdvanceStar(void)
{
    uint8_t i;
    uint16_t odds = star_odds_table[brightness];

    StarSaturationDecay();

    /* One roll per LED, gated to every other frame for the same 100 Hz reason as
     * the icy flare. */
    flare_phase ^= 1U;
    if (flare_phase == 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if ((NextRandom() % odds) != 0U)
        {
            continue;
        }
        if (i == icy_last_led)
        {
            continue; /* never strike the same LED twice running */
        }
        icy_last_led = (uint8_t)i;

        StarHitColour(i, 0U);
    }
}

/* Sub-mode B: the reference's twinklestar(led, B).
 *
 * A miss restores the level this LED's last hit drew (V_raw = V_last) and then
 * leaves the chase to take it one step toward the zero base, in that order --
 * exactly the reference's sequence, where the style runs first and update()
 * chases afterwards. What is drawn is therefore a plateau one chase step under
 * V_last, not V_last itself, and a hit is the only frame that snaps.
 *
 * The hit draws from base..twinkle rather than always taking the top, with the
 * top excluded (Arduino's random(min,max)).
 *
 * Value and saturation are stepped once per reference frame, with
 * CHASE_HOLD repeating the result on the intervening frame, so this sub-mode
 * runs at the reference's rate rather than at this board's 100 Hz. A does not get
 * that gating; it is left exactly as it was. */
static void AdvanceStarHold(void)
{
    uint8_t i;

    if (menu_transition != 0U)
    {
        return;
    }

    /* One reference frame per two board frames, the same shape as
     * AdvanceIcyMode(). */
    flare_phase ^= 1U;
    if (flare_phase == 0U)
    {
        reference_chase = CHASE_HOLD;
        return;
    }
    reference_chase = CHASE_REFERENCE;

    StarSaturationDecay();

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        /* Widened before the modulo so a 0..255 range cannot wrap the width to
         * zero; the tables are compile-time constants with twinkle above base at
         * every level, so the width is never zero either. */
        uint16_t width = (uint16_t)(star_twinkle_table[brightness] -
                                    star_base_table[brightness]);

        if ((NextRandom() % CIRNO_STAR_HOLD_ODDS) != 0U)
        {
            /* V_raw[led] = V_last[led]: an assignment to the actual value, not a
             * command. The chase in LedUpdate() takes it one step down from here
             * on this same frame, which is why the point sits a step under
             * V_last rather than exactly on it. */
            raw_val_half[i] = (uint16_t)star_hold_value[i] * 2U;
            value_fraction[i] = 0U;
            continue;
        }
        if ((i == icy_last_led) || (snap_pending[i] != 0U))
        {
            icy_last_led = i;
            continue;
        }
        icy_last_led = i;

        star_hold_value[i] = (uint8_t)(star_base_table[brightness] +
                                       (NextRandom() % width));
        StarHitColour(i, 1U);
    }
}

/* ---- rendering ----------------------------------------------------------- */

/* Switch on the runtime pattern, the same shape as the reference's
 * PATTERN_MODE switch in MoePCB_Task(). Only one style group runs per beat. */
static void RenderPattern(void)
{
    switch (pattern_mode)
    {
        case LED_PATTERNICY_STEPPED:
        case LED_PATTERNICY:
            RenderIcyMode();
            break;
        case LED_PATTERN_RAINBOW:
            RenderRainbow();
            break;
        case LED_PATTERN_GAMING:
            RenderGaming();
            break;
        case LED_PATTERN_STAR:
        case LED_PATTERN_STAR_B:
            RenderStar();
            break;
        default:
            RenderRipple();
            break;
    }
}

/* Boot ramp: two passes along the chain. The first lights each LED to a neutral
 * highlight, one after another, until the whole chain is lit; the second walks
 * the same order again and settles each LED into the colour the selected
 * pattern rests at. The pattern takes the strip once the last LED of the second
 * pass has arrived.
 *
 * RenderPattern() still supplies the resting triple, and it has to be read
 * before this pass overwrites cmd_*: the second walk would otherwise descend to
 * whatever the first walk left behind. Every LED is snapped, so this schedule
 * alone decides the picture and the result does not depend on the pattern's
 * brightness. */
static void RenderBootRamp(void)
{
    uint8_t i;
    uint16_t frame = (uint16_t)boot_frames;

    /* AdvancePattern() is not running yet, so this is the pattern's own still
     * image: same resting values every boot frame, no sparkles arriving while
     * the walk is still going. (LedUpdate() keeps stepping its shared counters
     * regardless, which only shifts where a rotating style happens to start
     * once the hand-over comes.) */
    RenderPattern();

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint16_t rest_hue = cmd_hue[i];
        uint8_t rest_sat = cmd_sat[i];
        uint8_t rest_val = cmd_val[i];
        uint16_t start = (uint16_t)((uint16_t)i * CIRNO_BOOT_STAGGER);
        uint16_t local;
        uint8_t top;

        /* The highlight is never dimmer than where the LED is going. At the
         * default brightness no pattern rests above it, but gaming at level 3
         * rests at 250 -- without this, that combination would walk up to a
         * dimmer white and then brighten again, which reads as a glitch. */
        top = (rest_val > CIRNO_BOOT_HIGHLIGHT) ? rest_val
                                               : (uint8_t)CIRNO_BOOT_HIGHLIGHT;

        /* The hue is the resting one on both passes. During the highlight it is
         * invisible (saturation is zero) and during the settle it is what the
         * LED is arriving at, so there is no colour jump at either end. */
        cmd_hue[i] = rest_hue;

        if (frame < CIRNO_BOOT_ROUND)
        {
            /* Pass one: dark -> neutral highlight. */
            cmd_sat[i] = 0U;
            if (frame < start)
            {
                cmd_val[i] = 0U;
            }
            else
            {
                local = (uint16_t)(frame - start);
                cmd_val[i] = (local < CIRNO_BOOT_RAMP)
                                 ? (uint8_t)(((uint16_t)top * local) /
                                             CIRNO_BOOT_RAMP)
                                 : top;
            }
        }
        else
        {
            /* Pass two: highlight -> the pattern's resting triple. Both level and
             * saturation walk, so a saturated resting colour appears as the
             * highlight dims instead of popping on above it. */
            uint16_t f = (uint16_t)(frame - CIRNO_BOOT_ROUND);
            int32_t span;

            if (f < start)
            {
                cmd_sat[i] = 0U;
                cmd_val[i] = top;
            }
            else if ((local = (uint16_t)(f - start)) >= CIRNO_BOOT_RAMP)
            {
                cmd_sat[i] = rest_sat;
                cmd_val[i] = rest_val;
            }
            else
            {
                /* The span is negative for every resting level below the
                 * highlight, which is all of them except gaming at level 3.
                 * Either direction is exact: the division truncates toward zero
                 * and local == CIRNO_BOOT_RAMP is handled by the branch above,
                 * so the last step never overshoots the target. */
                span = (int32_t)rest_val - (int32_t)top;
                cmd_val[i] = (uint8_t)((int32_t)top +
                                       (span * (int32_t)local) /
                                           (int32_t)CIRNO_BOOT_RAMP);
                cmd_sat[i] = (uint8_t)(((uint16_t)rest_sat * local) /
                                       CIRNO_BOOT_RAMP);
            }
        }

        /* The schedule above *is* the ramp, so the chase must not add its own
         * half-level per frame on top of it. */
        LedSnap(i);
    }
}

static void AdvancePattern(void)
{
    switch (pattern_mode)
    {
        case LED_PATTERNICY_STEPPED:
        case LED_PATTERNICY:
            AdvanceIcyMode();
            break;
        case LED_PATTERN_RAINBOW:
            AdvanceRainbow();
            break;
        case LED_PATTERN_GAMING:
            AdvanceGaming();
            break;
        case LED_PATTERN_STAR:
            AdvanceStar();
            break;
        case LED_PATTERN_STAR_B:
            AdvanceStarHold();
            break;
        default:
            AdvanceRippleMode();
            break;
    }
}

/* The USB-MIDI personality's hit level. The reference has a dedicated table for
 * this: rainbow() sub-mode D ("強制キラッ", its forced-twinkle mode, documented
 * as "MIDIとかで使う" -- what MIDI uses) reads midi_twinkleTable
 * (MoePCB.cpp:183), 65/155/255/255. Reproduced verbatim, including the fact
 * that level 0 is the *dimmest* of the four: the D table does not start high,
 * it reaches high, and flooring it would flatten the level selector that the
 * head-touch brightness control drives. */
static const uint8_t midi_twinkle_table[4] = { 65U, 155U, 255U, 255U };
/* Hue rotation per key: a chromatic step moves one degree, so an octave walks
 * twelve and a four-octave keyboard covers the wheel once. */
#define CIRNO_NOTE_HUE_PER_KEY_DEG 1U

/* ---- USB-MIDI note hits ----------------------------------------------------- */

/* A Note On lights one LED, the reference's rainbow(phase, "D") forced twinkle
 * (KNMK-0002A_Cirduino_MIDI_Twinkle). It is a second user of flash[] /
 * flash_hue[] / flash_sat[] / snap_pending[], NOT a second effect layer:
 * whichever pattern is selected already renders a flash amount into its output
 * (icy and rainbow as a fraction of their own level, ripple as a full blend
 * back to the resting colour), so a note only has to write those arrays and the
 * running pattern shows it.
 *
 * The one pattern that cannot share them is twinklestar. RenderStar() reads
 * snap_pending[] as "struck on this very frame" and never looks at flash[] at
 * all, so an amount written there would be invisible. A note during STAR
 * therefore writes the strike fields directly, with the pattern's own hue and
 * saturation, and reads exactly like one of its struck points.
 *
 * Nothing here touches the pulse or the backlight: those belong to the
 * panel gestures, and a MIDI stream that blanked the strip for 60 ms per note
 * would turn a chord into a strobe. */
static const uint8_t note_led_order[WS2812_LED_COUNT] = {
    /* Chain order, starting at logical index 3. Logical index 3 is LED5, the
     * top-right LED, which is where the animation cycle starts on this board
     * (see AGENTS.md, "cirno 分支硬件事实"). The reference's random(0, 6)
     * walks its own LED1..LED7 list in that board's wiring order; walking this
     * board's chain order from the same starting point reproduces "a random
     * LED", not "one of six uniformly random indices", and the difference
     * is what keeps a sweep of notes from looking like a sweep along the wire.
     * Wrapped through the array so a chain shorter than the count would still
     * index inside it. */
    (uint8_t)((0U + 3U) % WS2812_LED_COUNT),
    (uint8_t)((1U + 3U) % WS2812_LED_COUNT),
    (uint8_t)((2U + 3U) % WS2812_LED_COUNT),
    (uint8_t)((3U + 3U) % WS2812_LED_COUNT),
    (uint8_t)((4U + 3U) % WS2812_LED_COUNT),
    (uint8_t)((5U + 3U) % WS2812_LED_COUNT),
};

/* Hue of a hit, in degrees: the reference fans 60 degrees per LED along the
 * chain, and the note number rotates the whole fan one step per chromatic
 * degree. Folding the note in is a deliberate deviation -- the reference draws
 * purely at random and never looks at the message, so on a six-LED board the
 * same key pressed twice in a row often lights the same LED in the same colour,
 * which is indistinguishable from a dropped note. */
void LED_Animation_NoteOn(uint8_t note)
{
    uint16_t draw = NextRandom();
    uint16_t slot;
    uint8_t  index;
    uint32_t degrees;

    /* Widened before the modulo for the same reason RandomFlashValue() does it:
     * a 0..255 range would wrap `high - low + 1` to zero in uint8_t. One draw
     * is spent per call, always, so the LFSR's sample point stays put (see
     * NextRandom()). */
    slot = (uint16_t)(draw % (uint16_t)WS2812_LED_COUNT);
    index = note_led_order[slot];

    degrees = (uint32_t)note * CIRNO_NOTE_HUE_PER_KEY_DEG +
              (uint32_t)slot * CIRNO_RAINBOW_PHASE_STEP_DEG;
    degrees %= CIRNO_HUE_DEGREES;

    if ((pattern_mode == LED_PATTERN_STAR) ||
        (pattern_mode == LED_PATTERN_STAR_B))
    {
        flash_hue[index] = HueFromDegrees(degrees);
        flash_sat[index] = CIRNO_STAR_SATURATION;
        snap_pending[index] = 1U; /* a point is struck, it does not swell */
        /* A held star draws the level each point is holding, so the note has to
         * become that level: written to flash[] alone it would only recolour
         * whatever the last random hit left on that LED, because the next miss
         * would put the hold straight back. */
        if (pattern_mode == LED_PATTERN_STAR_B)
        {
            star_hold_value[index] = midi_twinkle_table[brightness];
        }
        return;
    }

    /* The reference's D mode writes the table value straight into V and snaps
     * V_raw, i.e. the hit is immediate and the fade is the chase's. That is
     * exactly what the renderers below get from flash[] plus snap_pending[]. */
    flash[index] = midi_twinkle_table[brightness];
    flash_hue[index] = HueFromDegrees(degrees);
    flash_sat[index] = CIRNO_FLASH_SATURATION;
    snap_pending[index] = 1U; /* a note lands, it does not swell */
}

/* ---- acknowledge() ---------------------------------------------------------- */

/* Blank the strip for the acknowledge window, with the backlight on.
 *
 * Instant, the way the reference's _pixels.clear() + show() is instant. Left to
 * the chase it would take the V walk three frames to get from a lit pattern
 * down to black and another few seconds to climb back, which is not a
 * confirmation blink. snap_pending is the mechanism this file already uses for
 * "land this value on the actual layer this frame", so nothing here writes raw_*
 * and WS2812_Show() still happens exactly once, inside LedUpdate(). */
/* The brightest value the current pattern would ever command for a flare.
 *
 * The pulse reuses flash[], and each style maps that field onto its own value
 * with its own denominator, so the ceiling has to come from the style that is
 * running. Falling back to 255 for the styles that do not use flash[] as a
 * blend amount is harmless: they either ignore it (gaming, star) or treat it as
 * a raw level (ripple). */
static uint8_t CirnoAckCeiling(void)
{
    switch (pattern_mode)
    {
        case LED_PATTERNICY_STEPPED:
        case LED_PATTERNICY:
            return icy_flare_table[brightness];
        case LED_PATTERN_RAINBOW:
            return rainbow_twinkle_table[brightness];
        default:
            return 255U;
    }
}

/* ---- the press pulse ------------------------------------------------------
 *
 * One mechanism now serves every confirmation the key produces: the flash on a
 * short press, the one at the menu threshold, and the one on release. It is an
 * ADDITIVE layer over whatever was drawn this frame, not a renderer of its own.
 *
 * Why it had to stop being a renderer
 * -----------------------------------
 * As its own branch in RenderFrame() it took the strip for a number of frames
 * and then gave it back, and that ownership caused three separate defects:
 *
 *   - a dark LED could be lit, because "which LEDs are lit" was decided by the
 *     renderer rather than by the thing underneath it;
 *   - the menu's cursor could not breathe, because the menu was not drawing
 *     while the pulse owned the frame;
 *   - a press inside the menu produced a slightly different brightness on every
 *     press, because the flash went through the chase on the way in and out and
 *     so depended on where the chase happened to be.
 *
 * As an overlay, all three go away by construction: the layer underneath draws
 * its frame exactly as it always does, the pulse lifts it, and dark stays dark
 * because "dark" is a property of the layer underneath.
 *
 * `pulse` is the lift, 0..255, decayed on the twinkle's own schedule (one level
 * every CIRNO_DECAY_STEPS frames) so a press fades like a flare rather than
 * vanishing after 60 ms. */


/* Raise the pulse to `level`, never lowering one already running.
 *
 * Never lowering, because the gestures nest: the threshold flash fires while the
 * finger is still down and the release flash follows a moment later, and the
 * second must not restart the fade from a dimmer value than the first reached.
 * The phase is deliberately not reset either -- restarting the decay would make
 * a press that lands during another press's fade hold the strip up for the sum
 * of both. */
static void PulseRaise(uint8_t level)
{
    if (level > pulse_level)
    {
        pulse_level = level;
    }
}

/* Walk the pulse back down on the twinkle's schedule.
 *
 * Its own phase counter, not the styles': only ripple calls DecayFlash(), icy
 * decays only up to its base and only in some sub-modes, and star does not use
 * flash[] at all, so an overlay cannot borrow their bookkeeping. */
static void PulseDecay(void)
{
    if (pulse_level == 0U)
    {
        return;
    }

    /* Fast at the top, slow at the tail.
     *
     * Steps were uniform (one level every CIRNO_DECAY_STEPS frames), which is
     * the twinkle's rate -- correct for a flare that has to sit on the strip a
     * while, wrong for a confirmation. At 255 it took 7.65 s to fall silent,
     * which is so far past the press that the strip reads as stuck rather than
     * as answering. The user's "feedback feels bad" was mostly this.
     *
     * The step now scales with the level: 8 levels per frame while the pulse is
     * bright (the drop is unmistakable and fast), 1 per frame in the tail (the
     * last part fades rather than switching off). Full range settles in about
     * 180 ms, the same order as a person's sense of "that was a response".
     *
     * Not shared with DecayFlash()/decay_phase: those belong to the patterns and
     * are timed for drifting flare brightness, not for acknowledging a press. */
    if (pulse_level > 96U)
    {
        pulse_level = (uint8_t)(pulse_level - 12U);
    }
    else if (pulse_level > 24U)
    {
        pulse_level = (uint8_t)(pulse_level - 4U);
    }
    else
    {
        --pulse_level;
    }
}

/* Breathe the menu's cursor.
 *
 * The cursor is the one thing in the menu that can change while the finger is
 * off the key, and a static brightest-LED is a poor answer to "which item will I
 * toggle": the eye is drawn to motion, not to level, so the cursor is the one
 * LED that keeps moving.
 *
 * A triangle rather than a sine: the strip has no trig to spare and the shape of
 * the wave is not the point -- what has to read is "this one is alive".
 *
 * It rides on cmd_val[] like everything else in the menu, so it goes through the
 * same chase as the rest of the transition and cannot fight the pulse: the pulse
 * is applied after this and takes the max.
 *
 * Held still while the key is down. The breath and the charge both move
 * brightness, and together they read as a flicker -- the user should be able to
 * attribute every change to the finger. */
static void RenderMenuCursorBreath(void)
{
    uint8_t cursor = (menu_cursor < CIRNO_MENU_ITEMS) ? menu_cursor
                                                      : (CIRNO_MENU_ITEMS - 1U);
    uint32_t period;
    uint32_t phase;
    uint8_t offset;

    if (menu_active == 0U || cursor >= WS2812_LED_COUNT)
    {
        menu_breath = 0U;
        return;
    }

    /* The breath keeps running while the key is down.
     *
     * It used to be suppressed, on the reasoning that two things moving
     * brightness at once read as a flicker. On the bench that was simply wrong,
     * and it removed the only motion the menu had: holding a key inside the menu
     * produced a static level with nothing happening, which is why "the menu does
     * nothing when I hold" and "the cursor does not breathe" arrived together.
     *
     * The two motions are at different rates and different scales -- the breath
     * is a 2.4 s triangle over 40 levels, the press gauge rises within 1.5 s and
     * tremors -- so they do not read as one confused signal, they read as "this
     * is selected" plus "your press is being heard". The chest pad has always run
     * its own tremor under a rising gauge for the same reason.
     *
     * The breath is applied first and the gauge after, and the gauge is a floor,
     * so the press always wins where the two overlap: a charge in progress is
     * never pulled back down to the breath. */
    /* 2.4 s round trip: slow enough to be a breath rather than a blink, and
     * slower than the chase so the breath is not smoothed away by it. */
    period = (uint32_t)CIRNO_MENU_BREATH_FRAMES;
    phase = (uint32_t)breath_cnt % period;
    if (phase >= (period / 2U))
    {
        phase = period - phase;
    }
    offset = (uint8_t)((phase * (uint32_t)CIRNO_MENU_BREATH_DEPTH) /
                       (period / 2U));

    /* Remembered rather than written to cmd_val[]: the breath goes on the
     * ACTUAL layer in LedUpdate(), beside the press lift.
     *
     * Writing cmd_val made the breath chase-dependent and visibly wrong: the
     * chase attenuates an oscillation (it can only move delta/30 per frame) and
     * lags it, so the measured swing was 133..198 instead of 160..200, and the
     * cursor sat below its own level. Anything that has to be seen moving at a
     * known amplitude belongs on the layer that is not smoothed. */
    menu_breath = offset;
}

static void RenderMenu(void)
{
    uint8_t i;
    uint8_t cursor = (menu_cursor < CIRNO_MENU_ITEMS) ? menu_cursor
                                                      : (CIRNO_MENU_ITEMS - 1U);

    /* No snap_pending anywhere in here, on purpose.
     *
     * Snapping made opening and closing the menu a cut: the strip jumped from
     * the pattern's dim resting values straight to the menu's, which reads as the
     * board resetting rather than as a mode change. Leaving snap_pending clear
     * hands the frame to the chase that LedUpdate() already runs for every
     * other transition, so brightness eases toward the menu's values and the
     * strip tells the user "something changed" before it tells them what.
     *
     * Saturation eases on the same chase (delta/10 per frame). Hue does not --
     * the reference cuts hue everywhere and this file follows it -- so the
     * colour arrives one frame after the mode switch while the brightness walks
     * in. That asymmetry is the existing behaviour for pattern changes and is
     * left alone: inventing a hue ease for the menu alone would make the menu
     * the one thing on this board that transitions differently. */
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (i >= CIRNO_MENU_ITEMS)
        {
            /* LEDs past the last item stay dark. Writing 0 and letting the chase
             * take them down means closing a pattern into the menu fades those
             * two out instead of blinking them off. */
            cmd_hue[i] = 0U;
            cmd_sat[i] = 0U;
            cmd_val[i] = 0U;
            continue;
        }

        /* Colour carries on/off; brightness carries "is the cursor here". A
         * disabled item is still lit, so the count of items never changes as
         * the user toggles them -- it is the colour that changes. */
        cmd_hue[i] = HueFromDegrees(((menu_enabled_mask & (uint8_t)(1U << i)) != 0U)
                                        ? CIRNO_MENU_ON_HUE_DEG
                                        : CIRNO_MENU_OFF_HUE_DEG);
        cmd_sat[i] = CIRNO_MENU_SAT;
        cmd_val[i] = (i == cursor) ? CIRNO_MENU_CURSOR_VALUE
                                   : CIRNO_MENU_IDLE_VALUE;
    }
}

/* Reimu "Musou Fuuin" (夢想封印) burst duration in 10 ms frames (~2.4 s). */
#define REIMU_MUSOU_FRAMES       240U
#define REIMU_MUSOU_CHARGE_END   30U
#define REIMU_MUSOU_BURST_END    180U

static uint16_t musou_frames;

static void RenderMusouFuuin(void)
{
    uint8_t i;
    uint16_t step = (uint16_t)(REIMU_MUSOU_FRAMES - musou_frames);

    if (step < REIMU_MUSOU_CHARGE_END)
    {
        /* Phase 1: crisp white/crimson Yin-Yang charge. */
        uint8_t v = (uint8_t)(80U + (step * 175U) / REIMU_MUSOU_CHARGE_END);
        for (i = 0U; i < WS2812_LED_COUNT; ++i)
        {
            uint8_t white_core = (uint8_t)((i == 0U) || (i == (WS2812_LED_COUNT / 2U)));
            cmd_hue[i] = HueFromDegrees((i & 1U) ? 350U : 10U);
            cmd_sat[i] = white_core ? 40U : 230U;
            cmd_val[i] = white_core ? 255U : v;
        }
    }
    else if (step < REIMU_MUSOU_BURST_END)
    {
        /* Phase 2: swirling high-saturation danmaku orbs with white sparks. */
        uint16_t spin = (uint16_t)((step - REIMU_MUSOU_CHARGE_END) * 18U);
        for (i = 0U; i < WS2812_LED_COUNT; ++i)
        {
            uint32_t deg = (spin + ((uint32_t)i * 360U) / WS2812_LED_COUNT) % 360U;
            uint8_t spark = (uint8_t)((NextRandom() % 18U) == 0U);
            uint8_t pulse = (uint8_t)(160U + (((step + i * 5U) & 7U) * 12U));
            cmd_hue[i] = HueFromDegrees(deg);
            cmd_sat[i] = spark ? 30U : 255U;
            cmd_val[i] = spark ? 255U : pulse;
        }
    }
    else
    {
        /* Phase 3: fade out smoothly back to the active pattern. */
        uint16_t rem = musou_frames;
        uint8_t v = (uint8_t)((rem * 200U) / (REIMU_MUSOU_FRAMES - REIMU_MUSOU_BURST_END));
        uint16_t spin = (uint16_t)((step - REIMU_MUSOU_CHARGE_END) * 12U);
        for (i = 0U; i < WS2812_LED_COUNT; ++i)
        {
            uint32_t deg = (spin + ((uint32_t)i * 360U) / WS2812_LED_COUNT) % 360U;
            cmd_hue[i] = HueFromDegrees(deg);
            cmd_sat[i] = 240U;
            cmd_val[i] = v;
        }
    }
}

static void RenderFrame(void)
{
    /* The reference lights its single-colour LED for as long as the chest
     * is held: update() ends every frame with digitalWrite(LED0, HIGH)
     * (off) and then re-asserts LOW (on) inside the angly_flag branch, so
     * the light is effectively on for the whole hold. Anger therefore stays
     * visible on the backlight even when the strip happens to be dim.
     *
     * The touch lock shares this one LED, and it is the persistent half of
     * the lock signal: on for as long as the pads are muted, so "the pads do
     * not answer" is always accompanied by a light that says so. Driving it
     * from "angry or locked" and never from fury_active alone keeps the
     * steady light from being interrupted by confirmations that pass through.
     *
     * A confirmation never takes the strip over -- see press_lift in
     * LedUpdate() -- so this is the only thing that decides the backlight. */
    if (locate_frames)
    {
        Backlight_Set((locate_frames-- / 15U) & 1U);
    }
    else Backlight_Set(((fury_active != 0U) || (lock_indicator != 0U)) ? 1U : 0U);

    AdvanceActivityPresentation();

    {
        if (boot_frames < CIRNO_BOOT_FRAMES)
        {
            RenderBootRamp();
        }
        else if (menu_active != 0U)
        {
            /* The menu outranks both the activity gauge and the pattern: it is
             * a mode the user opened deliberately, and DAP traffic arriving
             * mid-menu must not replace the feedback the finger is steering.
             * acknowledge() still outranks it (the branch above), because a
             * press has to be confirmed even from inside the menu. */
            RenderMenu();
        }
        else if (musou_frames > 0U)
        {
            RenderMusouFuuin();
        }
        else
        {
            /* Always render the selected pattern. The activity overlay draws
             * into its own arrays and LedUpdate() crossfades to it, so the
             * normal effect stays alive underneath instead of being replaced
             * with a hard cut. */
            RenderPattern();
        }
    }

    if ((activity_mix != 0U) && (boot_frames >= CIRNO_BOOT_FRAMES) &&
        (menu_active == 0U) && (activity_gauge != 0U))
    {
        RenderActivity();
    }

    /* The breath rides on the menu's cursor level, before the pulse lifts it. */
    RenderMenuCursorBreath();

    /* Last, so it lifts whatever was just drawn -- pattern, menu or activity --
     * by one rule, and so the confirmation can never be dimmed by the layer
     * underneath finishing its own transition afterwards. */

    LedUpdate();
}

static void AdvanceFrame(void)
{
    /* The confirmation fades on its own clock, above every style: only ripple
     * calls DecayFlash(), icy decays only up to its base and only in some
     * sub-modes, and star does not use flash[] at all, so an overlay cannot
     * borrow their bookkeeping. Stepped before RenderFrame() so a pulse raised
     * during this pass is drawn at full strength before it starts falling. */
    PulseDecay();

    if (hue_ease_frames != 0U)
    {
        --hue_ease_frames;
    }
    if (brightness_ease_frames != 0U)
    {
        --brightness_ease_frames;
    }

    if (menu_transition != 0U)
    {
        --menu_transition;
    }

    if (musou_frames != 0U)
    {
        --musou_frames;
    }

#ifdef MOEPCB_LED_SYNC
    if (sync_animation.active)
    {
        /* Keep the shared pattern moving underneath local feedback. */
        AdvancePattern();
        AdvanceActivity();
        RenderFrame();
        return;
    }
#endif
    if (boot_frames < CIRNO_BOOT_FRAMES)
    {
        /* A fixed schedule, not a settle check: RenderBootRamp() snaps every
         * LED onto its slot of the ramp, so "all six arrived" is simply
         * CIRNO_BOOT_FRAMES frames after power-up and the pattern can be handed
         * the strip without another transition. AdvancePattern() stays off
         * until then, so no sparkle lands mid-ramp. */
        ++boot_frames;
    }
    else if (activity_gauge > 0U)
    {
        AdvanceActivity();
    }
    else if (menu_active != 0U)
    {
        /* The pattern is frozen while the menu is open, not merely hidden.
         * Letting AdvancePattern() run would keep stepping the icy flare
         * counters and the shared wheels underneath, so closing the menu would
         * land on a strip that jumped several seconds ahead while the user was
         * reading it. The wheels still step in LedUpdate() (that is the shared
         * clock, and freezing it would also freeze the boot ramp's own
         * hand-over), which is why a rotating pattern resumes slightly ahead --
         * the same thing that already happens across a boot ramp. */
    }
    else
    {
        AdvancePattern();
    }
    RenderFrame();
}

static void ServiceDueFrames(void)
{
#ifdef MOEPCB_LED_SYNC
    if ((sync_animation.pending != 0U) && (sync_animation.active == 0U))
    {
        uint32_t shared_frame = (LED_Animation_SyncMillis() +
                                  (uint32_t)sync_animation.offset_ms) /
                                 CIRNO_FRAME_MS;
        ApplyPendingSyncAtFrame(shared_frame);
    }
    if (sync_animation.active != 0U)
    {
        /* Deterministic base style: derive phase and random stream from one
         * shared frame number. The animation's chases still run exactly once
         * per rendered 10 ms frame. */
        uint32_t local = LED_Animation_SyncMillis();
        uint32_t due = (local + (uint32_t)sync_animation.offset_ms) /
                       CIRNO_FRAME_MS;
        uint8_t catchup = 0U;
        while ((int32_t)(due - sync_animation.rendered_frame) > 0 &&
               catchup < 16U)
        {
            uint32_t frame = sync_animation.rendered_frame;
            random_state = MixRandom((uint16_t)(sync_animation.seed ^
                                      (uint16_t)frame ^ (uint16_t)(frame >> 16U)));
            if (random_state == 0U)
            {
                random_state = 1U;
            }
            pattern_mode = sync_animation.pattern;
            brightness = sync_animation.brightness;
            boot_frames = CIRNO_BOOT_FRAMES;
            flare_phase = (uint8_t)(frame & 1U);
            decay_phase = (uint8_t)(frame % CIRNO_DECAY_STEPS);
            /* These clocks previously advanced by fixed increments once per
             * LED update; compute their equivalent absolute phase. */
            rainbow_cnt_q8 = (uint32_t)(((uint64_t)frame * 655U) %
                                         ((uint32_t)CIRNO_HUE_STEPS << 8U));
            gaming_cnt = (uint8_t)(frame * 3U);
            general_cnt = (uint8_t)frame;
            breath_cnt = (uint8_t)frame;
            reference_chase = CHASE_NORMAL;
            skip_ws2812_show = (uint8_t)((due - sync_animation.rendered_frame) > 1U);
            AdvanceFrame();
            sync_animation.rendered_frame++;
            catchup++;
        }
        return;
    }
#endif
    AdvanceFrame();
}

void LED_Animation_Init(void)
{
    host_control_active = locate_frames = 0U;
    uint8_t i;

    /* Also in the diagnostic build: the backlight is the board's only
     * acknowledgement channel and acknowledge() must not be able to leave it
     * floating just because the survey mode skipped the animation state. */
    Backlight_Init();

#ifdef CIRNO_LED_DIAG
    WS2812_Clear();
    for (i = 0U; i < (uint8_t)(sizeof(cirno_diag_slots) /
                               sizeof(cirno_diag_slots[0])); ++i)
    {
        /* Full white on each surveyed slot: a slot that stays dark is a
         * hardware fault, not a mapping or brightness question. */
        WS2812_SetPhysicalPixel(cirno_diag_slots[i], 255U, 255U, 255U);
    }
    WS2812_Show();
    elapsed_ms = 0U;
    next_frame_ms = CIRNO_FRAME_MS;
    LED_TickStart();
    return;
#else
#ifdef MOEPCB_LED_SYNC
    sync_animation.pending = 0U;
    sync_animation.active = 0U;
    skip_ws2812_show = 0U;
    sync_local_saved = 0U;
#endif
    random_state = 0xA57BU;
    pattern_mode = CIRNO_BOOT_PATTERN;
    brightness = CIRNO_BOOT_BRIGHTNESS;
    fury_gauge = 0U;
    fury_active = 0U;
    local_fury_active = 0U;
    remote_fury_active = 0U;
    pulsation = 0U;
    pulse_level = 0U;
    pulse_phase = 0U;
    press_target = 0U;
    press_gauge = 0U;
    press_pulsation = 0U;
    breath_cnt = 0U;
    hue_ease_frames = 0U;
    brightness_ease_frames = 0U;
    menu_transition = 0U;
    boot_frames = 0U;
    decay_phase = 0U;
    flare_phase = 0U;
    reference_chase = CHASE_NORMAL;
    quiet_mode = 0U;
    menu_active = 0U;
    menu_cursor = 0U;
    menu_enabled_mask = 0U;
    icy_last_led = WS2812_LED_COUNT - 1U;
    rainbow_cnt_q8 = 0U;
    gaming_cnt = 0U;
    general_cnt = 0U;
    press_lift = 0U;
    press_target = 0U;
    press_gauge = 0U;
    press_pulsation = 0U;
    menu_breath = 0U;
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        snap_to_zero[i] = 0U;
    }
    activity_gauge = 0U;
    local_charge_gauge = 0U;
    remote_charge_gauge = 0U;
    ResetActivityPresentation();
    event_wait = 4U; /* first sparkle lands almost immediately */
    ripple_head = 0U;
    ripple_direction = 1U;
    ripple_remaining = 0U;
    ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
    ripple_events = 0U;
    sweep_active = 0U;
    sweep_index = 0U;
    sweep_wait = 0U;
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        /* The ripple treats 0 as "fully at rest", so its amount counter has to
         * start there; the icy styles rest at the base level instead. Anything
         * other than the ripple starts from the icy base, which is a superset:
         * a ripple that begins mid-flare would just look like a stale frame. */
        flash[i] = (pattern_mode == LED_PATTERN_RIPPLE)
                       ? 0U
                       : icy_base_table[brightness];
        flash_hue[i] = CirnoBaseHue(i);
        flash_sat[i] = (pattern_mode == LED_PATTERN_STAR_B) ? 0U : 255U;
        if ((pattern_mode == LED_PATTERNICY) ||
            (pattern_mode == LED_PATTERNICY_STEPPED))
        {
            flash_sat[i] = CIRNO_BASE_SATURATION;
        }
        /* V_last[] starts at the resting level rather than at the reference's
         * zero. The reference's B assigns V_raw = V_last = 0 to a point that has
         * never been hit and re-chases it every frame, so its unhit LEDs sit at
         * base/30; this board's resting brightness is a deliberate deviation
         * the alignment has to keep, so the hold starts on the base instead. A
         * star's hold starts at zero, which is its base. */
        icy_last_value[i] = icy_base_table[brightness];
        star_hold_value[i] = star_base_table[brightness];
        star_hit_sat_pending[i] = 0U;
        value_fraction[i] = 0U;
        saturation_fraction[i] = 0U;
        snap_pending[i] = 0U;
        /* Power-up is dark. The first rendered frame is the boot ramp's, and it
         * starts with every value at 0, so the strip never shows a colour that
         * the boot stage then has to take away again. Both layers start at 0:
         * the ramp snaps the actual value itself, so leaving cmd at the resting
         * level here would only matter if something else rendered first. */
        cmd_hue[i] = CirnoBaseHue(i);
        cmd_sat[i] = CIRNO_BASE_SATURATION;
        cmd_val[i] = 0U;
        raw_hue[i] = CirnoBaseHue(i);
        raw_sat[i] = CIRNO_BASE_SATURATION;
        raw_val_half[i] = 0U;
    }
    RenderFrame();
    elapsed_ms = 0U;
    next_frame_ms = CIRNO_FRAME_MS;
    LED_TickStart();
#ifdef MOEPCB_LED_SYNC
    LED_SyncClockInit();
#endif
#endif
}


static void ResetSyncedBaseStyle(void)
{
    uint8_t i;
    uint8_t target_val;

    boot_frames = CIRNO_BOOT_FRAMES; /* synchronized peers start in steady state */
    flare_phase = (uint8_t)(sync_animation.rendered_frame & 1U);
    decay_phase = (uint8_t)(sync_animation.rendered_frame % CIRNO_DECAY_STEPS);
    reference_chase = CHASE_NORMAL;
    icy_last_led = WS2812_LED_COUNT - 1U;
    switch (sync_animation.pattern)
    {
    case LED_PATTERN_RAINBOW:
        target_val = rainbow_base_table[sync_animation.brightness];
        break;
    case LED_PATTERN_GAMING:
        target_val = gaming_value_table[sync_animation.brightness];
        break;
    case LED_PATTERN_STAR:
    case LED_PATTERN_STAR_B:
        target_val = star_base_table[sync_animation.brightness];
        break;
    case LED_PATTERN_RIPPLE:
    case LED_PATTERNICY:
    case LED_PATTERNICY_STEPPED:
    default:
        target_val = icy_base_table[sync_animation.brightness];
        break;
    }
    event_wait = CIRNO_EVENT_MIN_FRAMES;
    ripple_head = 0U;
    ripple_direction = 1U;
    ripple_remaining = 0U;
    ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
    ripple_events = 0U;
    sweep_active = 0U;
    sweep_index = 0U;
    sweep_wait = 0U;
    ResetActivityPresentation();
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = (sync_animation.pattern == LED_PATTERN_RIPPLE)
                       ? 0U : icy_base_table[sync_animation.brightness];
        flash_hue[i] = CirnoBaseHue(i);
        flash_sat[i] = ((sync_animation.pattern == LED_PATTERNICY) ||
                        (sync_animation.pattern == LED_PATTERNICY_STEPPED) ||
                        (sync_animation.pattern == LED_PATTERN_RIPPLE))
                           ? CIRNO_BASE_SATURATION
                           : ((sync_animation.pattern == LED_PATTERN_STAR_B)
                                  ? 0U : 255U);
        icy_last_value[i] = icy_base_table[sync_animation.brightness];
        star_hold_value[i] = star_base_table[sync_animation.brightness];
        star_hit_sat_pending[i] = 0U;
        value_fraction[i] = 0U;
        saturation_fraction[i] = 0U;
        snap_pending[i] = 0U;
        snap_to_zero[i] = 0U;
        raw_hue[i] = CirnoBaseHue(i);
        raw_sat[i] = CIRNO_BASE_SATURATION;
        cmd_hue[i] = CirnoBaseHue(i);
        cmd_sat[i] = (sync_animation.pattern == LED_PATTERN_RAINBOW ||
                      sync_animation.pattern == LED_PATTERN_GAMING)
                         ? 255U : CIRNO_BASE_SATURATION;
        cmd_val[i] = target_val;
        raw_val_half[i] = (uint16_t)target_val * 2U;
    }
}


static void ApplyPendingSyncAtFrame(uint32_t shared_frame)
{
#ifdef MOEPCB_LED_SYNC
    if ((sync_animation.pending != 0U) &&
        ((int32_t)(shared_frame - sync_animation.apply_frame) >= 0))
    {
        sync_animation.pending = 0U;
        sync_animation.active = 1U;
        pattern_mode = sync_animation.pattern;
        brightness = sync_animation.brightness;
        sync_animation.phase_frame = sync_animation.apply_frame;
        sync_animation.rendered_frame = sync_animation.apply_frame;
        ResetSyncedBaseStyle();
    }
#else
    (void)shared_frame;
#endif
}

void LED_Animation_SyncSet(uint8_t mode, uint8_t level, uint16_t seed,
                           int32_t offset_ms, uint32_t shared_frame)
{
    EndHostPreview();
    if (mode >= LED_PATTERN_COUNT)
    {
        mode = LED_PATTERNICY;
    }
    if (level > 3U)
    {
        level = 3U;
    }
    /* Re-arming an active clock must also re-enter the pending path:
     * AdvanceFrame only resets the base style for inactive -> active. */
    if (sync_animation.active || sync_animation.pending)
    {
        LED_Animation_SyncClear();
    }
    sync_local_pattern = pattern_mode;
    sync_local_brightness = brightness;
    sync_local_saved = 1U;
    sync_animation.pattern = mode;
    sync_animation.brightness = level;
    sync_animation.seed = (seed == 0U) ? 1U : seed;
    sync_animation.offset_ms = offset_ms;
    sync_animation.apply_frame = shared_frame;
    sync_animation.phase_frame = shared_frame;
    sync_animation.rendered_frame = shared_frame;
    sync_animation.pending = 1U;
}

void LED_Animation_SyncClear(void)
{
#ifdef MOEPCB_LED_SYNC
    sync_animation.pending = 0U;
    sync_animation.active = 0U;
    skip_ws2812_show = 0U;
    if (sync_local_saved != 0U)
    {
        pattern_mode = sync_local_pattern;
        brightness = sync_local_brightness;
        sync_local_saved = 0U;
    }
    boot_frames = CIRNO_BOOT_FRAMES;
    flare_phase = 0U;
    reference_chase = CHASE_NORMAL;
#endif
}

uint8_t LED_Animation_DisplayPattern(void) { return pattern_mode; }
uint8_t LED_Animation_DisplayBrightness(void) { return brightness; }
void LED_Animation_HostLocate(void) { locate_frames = 180U; }

static void EndHostPreview(void)
{
    if (!host_control_active) return;
    host_control_active = 0U;
    pattern_mode = local_pattern;
    LED_Animation_SetBrightness(local_level);
}

int LED_Animation_HostControlSet(uint8_t mode, uint8_t level)
{
    if (mode == 255U) mode = pattern_mode;
    if (level == 255U) level = brightness;
    if (mode >= LED_PATTERN_COUNT || level > 3U) return -1;
    if (sync_animation.active || sync_animation.pending) LED_Animation_SyncClear();
    EndHostPreview();
    local_pattern = pattern_mode;
    local_level = brightness;
    LED_Animation_SetPattern(mode);
    LED_Animation_SetBrightness(level);
    host_control_active = 1U;
    return 0;
}

void LED_Animation_SetPattern(uint8_t mode)
{
#ifdef MOEPCB_RUNTIME_DEVICE_ID
    web_sequence.left = 0;
#endif
    EndHostPreview();
    if (mode >= LED_PATTERN_COUNT)
    {
        mode = LED_PATTERNICY;
    }
#ifdef MOEPCB_LED_SYNC
    if (sync_animation.pending || (sync_animation.active && mode != sync_animation.pattern))
    {
        /* Local touch/key change detaches this board until a fresh central SYNC. */
        LED_Animation_SyncClear();
    }
#endif
    pattern_mode = mode;
}

void LED_Animation_NextPattern(void)
{
#ifdef MOEPCB_RUNTIME_DEVICE_ID
    web_sequence.left = 0;
#endif
    EndHostPreview();
#ifdef MOEPCB_LED_SYNC
    /* A local skirt press is a local preference change: drop the peer's
     * palette first, then cycle from the saved local pattern. */
    if (sync_animation.active || sync_animation.pending)
    {
        LED_Animation_SyncClear();
    }
#endif
    /* The reference cycles 0 -> 1 -> 2 on a skirt-touch rising edge: icy sub-
     * mode A, icy sub-mode B, gaming, then back to A. Only those three take
     * part. rainbow, ripple and the two twinklestar sub-modes are reachable
     * through SetPattern() or -DCIRNO_BOOT_PATTERN but stay off the touch cycle,
     * because a skirt press that walked seven states is no longer the reference's
     * gesture. A mode outside the cycle -- booted straight into rainbow, say --
     * enters it at icy A on the first press. */
    switch (pattern_mode)
    {
        case LED_PATTERNICY:
            pattern_mode = LED_PATTERNICY_STEPPED;
            break;
        case LED_PATTERNICY_STEPPED:
            pattern_mode = LED_PATTERN_GAMING;
            break;
        default:
            pattern_mode = LED_PATTERNICY;
            break;
    }
}

uint8_t LED_Animation_Pattern(void)
{
    if (host_control_active) return local_pattern;
#ifdef MOEPCB_LED_SYNC
    return (sync_animation.active != 0U) ? sync_local_pattern
                                         : pattern_mode;
#else
    return pattern_mode;
#endif
}

uint8_t LED_Animation_Brightness(void)
{
    if (host_control_active) return local_level;
#ifdef MOEPCB_LED_SYNC
    return (sync_animation.active != 0U) ? sync_local_brightness
                                         : brightness;
#else
    return brightness;
#endif
}

void LED_Animation_SetBrightness(uint8_t level)
{
#ifdef MOEPCB_RUNTIME_DEVICE_ID
    web_sequence.left = 0;
#endif
    EndHostPreview();
#ifdef MOEPCB_LED_SYNC
    if (sync_animation.pending) LED_Animation_SyncClear();
#endif
    uint8_t i;

    if (level > 3U)
    {
        level = 3U;
    }
    if (level == brightness)
    {
        return;
    }
#ifdef MOEPCB_LED_SYNC
    if (sync_animation.active != 0U)
    {
        LED_Animation_SyncClear();
    }
#endif
    brightness = level;
    brightness_ease_frames = CIRNO_BRIGHTNESS_EASE_FRAMES;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        /* Reset the flare counter to the new level's resting amount instead of
         * rescaling the old one.
         *
         * flash[] is an AMOUNT read against the CURRENT level's table --
         * every renderer divides it by (icy_flare_table[b] - icy_base_table[b])
         * -- so a value carried across a level change does not mean the same
         * thing on the other side. The same 32 is 79% of full at level 0 and
         * 9% at level 3. Carrying it over therefore leaves a LED whose flare
         * happens to be in flight rendered far brighter than the new level's
         * own ceiling while its neighbours sit at the base: at level 0 that is
         * one cyan LED next to five dark-blue ones, for as long as the decay
         * takes to walk it down.
         *
         * Clamping the value was the first attempt and it is not enough: it
         * only catches values above the new ceiling, while the real fault is
         * that the value is measured in the wrong unit. Rescaling by the old
         * fraction would keep "which LEDs are mid-flare", but the reference
         * has nothing to preserve here -- its styles rewrite V[] every frame
         * from the current level, so a level change lands instantly and the
         * only thing that eases is V_raw. Dropping the in-flight flares is the
         * closest integer-domain equivalent, and a level change already plays
         * as a deliberate action, not as something that has to blend.
         *
         * The ripple is the one exception, exactly as it is for the floor
         * below: its counter is an amount bounded by ripple_flash_max_table and
         * 0 means fully at rest, so resetting it to the icy base would put a
         * permanent floor under a style that is supposed to return to black. */
        flash[i] = (pattern_mode == LED_PATTERN_RIPPLE)
                       ? 0U
                       : icy_base_table[brightness];

        /* The two sub-mode B holds are ABSOLUTE levels, so they cannot survive a
         * level change either, for the same reason and with the same fix: an icy
         * point would keep the old base and a struck star would keep the old
         * absolute level, so the strip's resting picture would no longer be the
         * new level's. The reference leaves its V_last[] alone and therefore
         * shows exactly that stale level until the next hit; this board's rule is
         * that a level change carries nothing over. */
        icy_last_value[i] = icy_base_table[brightness];
        star_hold_value[i] = star_base_table[brightness];
        star_hit_sat_pending[i] = 0U;
        value_fraction[i] = 0U;
        saturation_fraction[i] = 0U;

        /* Reset the hit colour too: while the value is easing between levels,
         * RenderIcyMode() still treats a momentarily-higher raw value as a
         * flare, so a stale warm/blue flash colour must not survive the level
         * change and tint the fade. */
        flash_hue[i] = CirnoBaseHue(i);
        flash_sat[i] = CIRNO_BASE_SATURATION;

        /* The reference changes brightness with easing deliberately ignored
         * ("イージングを無視してすぐに明るさを変更する") and plays an
         * acknowledge() afterwards. On this board the user asked for a
         * continuous change instead, so the actual layer is NOT snapped here:
         * the usual chase in LedUpdate() walks raw_val_half from wherever the
         * strip currently is to the new level's table value, frame by frame at
         * 100 Hz. The commanded tables and in-flight state are still reset per
         * level (flash/holds), so the destination is the new level's picture;
         * only the arrival is now continuous. The acknowledge is not played
         * here: on this board it belongs to the skirt touch, which cannot both
         * change the level and confirm itself. */
    }
}

void LED_Animation_AddBrightness(void)
{
    /* The reference's brightness_add() cycle, which its head touch drives.
     * While synced, cycle from the board's LOCAL level: SetBrightness() drops
     * the sync, and the local value is what the user expects to return to. */
    uint8_t base = LED_Animation_Brightness();
#ifdef MOEPCB_LED_SYNC
    if (sync_animation.active != 0U)
    {
        LED_Animation_SyncClear();
    }
#endif
    LED_Animation_SetBrightness((uint8_t)((base + 1U) & 3U));
}

void LED_Animation_SetAngry(uint8_t angry)
{
    /* The reference's angry(bool), which only raises or clears a flag; the
     * gauge itself walks in LedUpdate() so the ramp is tied to the frame
     * clock. Setting the flag again while it is already up is a no-op, which
     * is why the chest can be a plain level input. */
    local_fury_active = (angry != 0U) ? 1U : 0U;
    UpdateFuryActive();
}

void LED_Animation_SetRemoteAngry(uint8_t angry)
{
    /* A peer's ANGRY state is a separate source: local touch release must not
     * clear it, and the peer's own timeout must not clear a held chest. */
    remote_fury_active = (angry != 0U) ? 1U : 0U;
    UpdateFuryActive();
}

uint8_t LED_Animation_Angry(void)
{
    return fury_active;
}

void LED_Animation_SetLocked(uint8_t locked)
{
    /* Push-only, like LED_Animation_SetAngry(): the state lives in the module
     * that owns the input (touch_input.c) and this one just renders it. The
     * backlight is repainted on the next frame; nothing is forced here, because
     * a lock can arrive from a key press at any point in the frame cycle and
     * the frame clock is the one place that owns the LED. */
    lock_indicator = (locked != 0U) ? 1U : 0U;
}

void LED_Animation_SetQuiet(uint8_t quiet)
{
    /* Also push-only. Nothing is snapped: the first frame in quiet mode simply
     * stops rolling for new flares, and any flare already burning fades on its
     * own schedule, so entering the mode is a decay rather than a cut. Leaving
     * it needs no snap for the same reason. */
    quiet_mode = (quiet != 0U) ? 1U : 0U;
}

uint8_t LED_Animation_Quiet(void)
{
    return quiet_mode;
}

uint8_t LED_Animation_Locked(void)
{
    return lock_indicator;
}

void LED_Animation_SetMenu(uint8_t active, uint8_t cursor, uint8_t enabled_mask)
{
    /* No snap on entry or exit, deliberately. Entering: the render path snaps
     * every LED itself (RenderMenu sets snap_pending), so the menu appears on
     * the next frame instead of easing up from the pattern's values. Exiting:
     * the pattern's own values are already correct underneath -- AdvancePattern
     * was frozen, not reset -- so the frame after the menu closes draws the
     * resting picture, and the usual chase carries it from wherever the menu
     * left the pixels. Snapping on the way out would make closing the menu a
     * flash, which reads as a confirmation rather than as a return. */
    /* The cursor moving must drop the old cursor's highlight at once.
     *
     * RenderMenu() writes cmd_val, and cmd_val is a chase target: when the cursor
     * leaves an item its value falls 160 -> 24 at delta/30 per frame, i.e. about
     * fifteen frames. On the bench that is visible as the previous item staying
     * lit for a beat after the selection has moved -- the highlight appears to
     * lag the cursor, and with two bright LEDs it is briefly ambiguous which one
     * is selected.
     *
     * Only the item losing the cursor is snapped. Snapping all four would make
     * the newly selected item jump too, and the menu's whole read is "the bright
     * one moves", which needs the move to be a transition on the arrival and an
     * instant on the departure. */
    if ((menu_active != 0U) && (active != 0U) && (cursor != menu_cursor) &&
        (menu_cursor < CIRNO_MENU_ITEMS) && (menu_cursor < WS2812_LED_COUNT))
    {
        /* Snap to the item's DIM level, not to zero.
         *
         * Zero was the first attempt and it produced a visible bounce: the LED
         * was cut to black, then the chase pulled it back up to IDLE_VALUE over
         * about fifteen frames, so the item that had just lost the cursor
         * darkened, went out and then brightened again -- the user read that as
         * "the previous LED gets brighter when the cursor moves". It also left a
         * dark hole in the ring for a moment, which makes the menu look like it
         * lost an item.
         *
         * Snapping straight to the level the item is supposed to hold means the
         * departure is one instant, with nothing to bounce back from. The
         * ARRIVAL still eases: that is the half of the move that should be seen. */
        snap_pending[menu_cursor] = 1U;
        snap_to_zero[menu_cursor] = 0U;
    }

    /* Opening and closing both change what colour the strip is showing --
     * green/red item colours in, the pattern's own hues out -- and a hard cut
     * there reads as the strip being replaced rather than as a mode changing.
     * The same eased window the release uses covers it. */
    if ((menu_active != 0U) != (active != 0U))
    {
        hue_ease_frames = CIRNO_HUE_EASE_FRAMES;
        menu_transition = (uint8_t)CIRNO_HUE_EASE_FRAMES;
    }

    menu_active = (active != 0U) ? 1U : 0U;
    menu_cursor = cursor;
    menu_enabled_mask = enabled_mask;
}

uint8_t LED_Animation_MenuActive(void)
{
    return menu_active;
}

void LED_Animation_SetCharge(uint8_t progress)
{
    /* A target, not an event: panel_key.c pushes the current fraction of the
     * hold on every service pass, and zero when the key is up.
     *
     * The gauge chases this rather than adopting it, so the release falls over a
     * few frames instead of cutting, and so the tremor has something to be armed
     * against. Setting it to zero is how the caller releases the strip, which is
     * the right failure direction for a signal whose whole meaning is "the finger
     * is still down". */
    press_target = progress;
}

void LED_Animation_DebugState(uint8_t *out14)
{
    /* Order matters here -- the host tool decodes by offset. Anything that
     * changes it must change firmware/tools/led_diag.py in the same commit. */
    out14[0]  = menu_active;
    out14[1]  = menu_cursor;
    out14[2]  = menu_breath;
    out14[3]  = press_target;
    out14[4]  = press_gauge;
    out14[5]  = press_pulsation;
    out14[6]  = press_lift;
    out14[7]  = pulse_level;
    out14[8]  = fury_gauge;
    out14[9]  = activity_gauge;
    out14[10] = (uint8_t)(hue_ease_frames);
    out14[11] = (uint8_t)(boot_frames < CIRNO_BOOT_FRAMES ? boot_frames : 0xFFU);
    out14[12] = pattern_mode;
    out14[13] = (uint8_t)(LED_Millis() >> 10);
}

void LED_Animation_DebugPixels(uint8_t *out18)
{
    uint8_t i;

    /* Six LEDs x RGB, in logical index order (the same order WS2812_SetPixel
     * takes; the physical rotation lives in the driver). */
    for (i = 0U; i < (WS2812_LED_COUNT * 3U); ++i)
    {
        out18[i] = drawn_rgb[i];
    }
}

void LED_Animation_Acknowledge(void)
{
    /* Non-blocking stand-in for MoePCB::acknowledge().
     *
     * The reference blocks for 60 ms and blanks the strip; this raises a lift
     * that the next frames walk back down on the twinkle's schedule. See
     * press_lift in LedUpdate() for why it is a lift on the actual layer.
     *
     * Raising, never assigning: a second confirmation arriving mid-fade must
     * not shorten the first one's tail, and the phase is left alone for the
     * same reason. */
    PulseRaise(CIRNO_PULSE_MAX);

    /* And ease the hue for the first stretch of the fade. 24 frames is 240 ms:
     * long enough to cover the visible part of the pulse's fall at the dimmer
     * brightness levels, short enough that a quick double press does not have
     * two eases overlapping. */
    hue_ease_frames = CIRNO_HUE_EASE_FRAMES;
}

void LED_Animation_MusouFuuin(void)
{
    musou_frames = REIMU_MUSOU_FRAMES;
    hue_ease_frames = CIRNO_HUE_EASE_FRAMES;
    PulseRaise(CIRNO_PULSE_MAX);
}

void LED_Animation_ReplayBootRamp(void)
{
    /* Re-run the power-up walk after a USB personality switch.
     *
     * The switch is a real detach and re-attach, but from the strip's point of
     * view nothing happened: it keeps drawing the icy resting frame at V3
     * straight through, which reads as "the board is still on and idling"
     * exactly when it has just become a different device. The power-up walk is
     * the only signal on this board that means "something restarted", so
     * replaying it is what tells the eye the switch landed.
     *
     * Resetting boot_frames is the whole implementation -- RenderFrame() and
     * AdvanceFrame() already run the schedule off that counter -- but the
     * ordering it relies on is worth stating: AdvancePattern() is skipped for
     * the whole ramp, so no sparkle can land mid-walk, and the styles' shared
     * counters keep stepping in LedUpdate() regardless (only shifting where a
     * rotating style resumes).
     *
     * One side effect is deliberate but easy to miss: boot_frames also gates
     * the boot stage on the *first* pass after this call, so a flare already in
     * flight when the switch happened is hidden for ~1.2 s and then reappears
     * at whatever flash[] decayed to. The alternative -- letting the pattern
     * run underneath the ramp -- means the first LED of the walk is drawn over a
     * lit strip, and the walk stops reading as "from black".
     *
     * Deliberately does not touch the ack sequence: if a confirmation blink is
     * in flight, RenderFrame() prefers it, and the ramp starts once it ends. */
    boot_frames = 0U;
}

void LED_Activity_Talk(void)
{
    /* Routine SWD traffic. The gain is chosen so a host streaming transfers
     * pins the gauge at its maximum and the strip holds the release stage,
     * while one stray command only produces a short flare that decays away. */
    if (activity_gauge >
        (uint8_t)(CIRNO_ACTIVITY_GAUGE_MAX - CIRNO_ACTIVITY_TALK_GAIN))
    {
        activity_gauge = CIRNO_ACTIVITY_GAUGE_MAX;
    }
    else
    {
        activity_gauge = (uint8_t)(activity_gauge + CIRNO_ACTIVITY_TALK_GAIN);
    }
}

void LED_Activity_Event(void)
{
    /* A discrete event worth showing immediately: the host enumerated, opened
     * or reset a session. Jumps straight to the release stage rather than
     * making the user wait through the charge. */
    activity_gauge = CIRNO_ACTIVITY_GAUGE_MAX;
}

void LED_Animation_SetLocalCharge(uint8_t gauge)
{
    local_charge_gauge = (gauge > CIRNO_CHARGE_HOLD_MAX)
                             ? CIRNO_CHARGE_HOLD_MAX : gauge;
    /* Promote immediately: a local-hold frame path only calls AdvanceActivity
     * once the gauge is already non-zero, and the head hold always clears sync
     * before the charge starts. */
    if (local_charge_gauge > activity_gauge)
    {
        activity_gauge = local_charge_gauge;
    }
}

void LED_Animation_SetRemoteCharge(uint8_t gauge)
{
    remote_charge_gauge = (gauge > CIRNO_CHARGE_HOLD_MAX)
                              ? CIRNO_CHARGE_HOLD_MAX : gauge;
    if (remote_charge_gauge > activity_gauge)
    {
        activity_gauge = remote_charge_gauge;
    }
}

uint32_t LED_Animation_Millis(void)
{
    /* The 1 kHz SysTick poll that already paces the frames, handed out so
     * other services in the cooperative main loop can pace themselves off the
     * same clock. It exists so the touch input does not have to open a second
     * timer: STK_CTLR's STRE bit has to stay exactly as LED_TickStart() left
     * it, and a second timebase is the one thing that would tempt anyone to
     * touch it. */
    return LED_Millis();
}

void LED_Animation_ResyncTimebase(void)
{
    /* Put SysTick back exactly as LED_TickStart() leaves it. Needed by callers
     * that hand the timer to SDK code which reprograms and then stops it -- the
     * USB driver's Delay_Us()/Delay_Ms() both do. LED_Millis() already repairs
     * that lazily on its next call, so this is not a correctness fix; it is so
     * the repair happens at a known point instead of inside whichever service
     * touches the clock first, and so the phase reference is reset together
     * with the counter. elapsed_ms is deliberately left alone: it is the
     * animation's monotonic clock, not a wall clock, and rewinding it would
     * restart frame scheduling from zero. */
    LED_TickStart();
}

#ifdef MOEPCB_LED_SYNC
uint32_t LED_Animation_LastSyncFrame(void)
{
    return sync_animation.active && sync_animation.rendered_frame != sync_animation.apply_frame
        ? sync_animation.rendered_frame - 1U : UINT32_MAX;
}
#endif

void LED_Animation_Service(void)
{
#if defined(MOEPCB_LED_SYNC) && !defined(CIRNO_LED_DIAG)
    if (sync_animation.active)
    {
        /* Keep local time serviced without gating shared frames on SysTick. */
        next_frame_ms = LED_Millis() + CIRNO_FRAME_MS;
        if ((int32_t)(LED_Animation_SyncFrame() - sync_animation.rendered_frame) > 0)
            ServiceDueFrames();
        return;
    }
#endif
    if ((int32_t)(LED_Millis() - next_frame_ms) < 0)
    {
        return;
    }
    next_frame_ms += CIRNO_FRAME_MS;

#ifdef CIRNO_LED_DIAG
    /* Steady survey output: resend so the LEDs never latch a stale frame.
     * Referencing the state machine keeps it compiled and warning-free. */
    (void)ServiceDueFrames;
    WS2812_Show();
#else
    ServiceDueFrames();
#endif
}
