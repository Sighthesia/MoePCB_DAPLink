/* lights_touch_main.c - lighting + touch only, no probe
 *
 * A standalone image for the board used as a decoration: the same WS2812
 * animation layer and the same three-pad capacitive touch as the probe
 * runtime, with USB never brought up. Nothing enumerates, nothing drives
 * SWCLK/SWDIO, so this can sit on a USB charger and still be re-flashed
 * through 4348:55e0 (wchisp's bootloader) without a working probe.
 *
 * The loop is the probe runtime's, minus every USB/DAP line: touch first, then
 * the animation. Both are cooperative and non-blocking apart from the ADC
 * conversions inside Touch_Input_Service(); a blocking conversion in an
 * interrupt would break the WS2812 timing, which is why this stays in main.
 *
 * Touch semantics are unchanged from the runtime (touch_input.h):
 *   skirt rising edge -> acknowledge() then cycle pattern
 *   chest level       -> angry()
 *   head rising edge  -> cycle brightness
 * and the PB8 key (key_input.c) mutes or restores all three of them, with the
 * backlight left on while they are muted. The key's gestures are tiered by
 * press duration (panel_key.c), but this image is built with
 * -DPANEL_KEY_NO_RADIO: it has no radio and no USB second personality, so the
 * long tiers are not part of its vocabulary and only the short press (the lock)
 * does anything. A long press here is deliberately silent -- it flashes nothing
 * and changes nothing -- rather than confirming a switch that does not exist.
 *
 * WS2812 and animation layer: firmware/dap/ws2812.c, led_animation.c
 * Touch driver: firmware/dap/touch_input.c
 * Key gesture tiers: firmware/dap/panel_key.c
 * CH32V20x SDK: openwch/ch32v20x
 * https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"
#include "touch_input.h"
#include "key_input.h"
#include "panel_key.h"

int main(void)
{
    SystemCoreClockUpdate();

    /* The animation has to be alive before the baseline runs: the calibration
     * itself costs ~5 ms of blocking conversions and the first frame should
     * not wait on it. Same order as the runtime. */
    WS2812_Init();
    LED_Animation_Init();

    /* Power-up baseline of untouched pads. Nobody may be resting on a pad
     * while the board boots -- this is the one measurement that cannot be
     * re-derived later. */
    Touch_Input_Init();
    Touch_Input_Calibrate();

    /* The physical key (PB8) that mutes the pads. After the touch init, because
     * its first poll is paced off the same LED_Animation_Millis() timebase the
     * touch service uses. */
    Key_Input_Init();
    /* The panel key, and the settings that outlive a power cycle. Init() loads
     * the record (or builds the defaults) and ApplySettings() puts the result
     * into the animation layer -- without the second call this image would
     * boot on its compile-time PATTERN=/BRIGHTNESS= every time and the menu's
     * memory item would do nothing at all, which is exactly the bug this
     * pairing exists to prevent. There is no USB personality to restore in this
     * image, so no Panel_Key_BootPersonality() call. */
    Panel_Key_Init();
    Panel_Key_ApplySettings();

    for (;;)
    {
        /* Key first and Touch_Input_Service() right behind it: the lock flip
         * lands before the poll it has to mute, so the press that locks cannot
         * also fire the pad under the same hand. Panel_Key_Service() asks the
         * key for its edges itself, and it acts on the RELEASE (that is what
         * duration tiering costs), so it still sits ahead of the touch poll. */
        Key_Input_Service();
        Panel_Key_Service();
        Touch_Input_Service();
        LED_Animation_Service();
    }
}
