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
 *
 * WS2812 and animation layer: firmware/dap/ws2812.c, led_animation.c
 * Touch driver: firmware/dap/touch_input.c
 * CH32V20x SDK: openwch/ch32v20x
 * https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"
#include "touch_input.h"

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

    for (;;)
    {
        Touch_Input_Service();
        LED_Animation_Service();
    }
}
