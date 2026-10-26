/* touch_telemetry_main.c - touch readings as text on a virtual serial port
 *
 * What this replaces
 * ------------------
 * Every number this board's touch work has produced so far was read off the
 * WS2812 bar of the touch-selftest image: six LEDs, each carrying one base-4
 * digit, decoded by eye. That is a 2-bit-per-sample measurement with a human
 * in the loop, which is why "the head is difficult" took several flashes and
 * still has no delta, no noise figure, and no crosstalk figure behind it.
 *
 * This image streams the same quantities as ASCII over CDC-ACM, so
 * firmware/tools/touch_telemetry.py can report mean / sigma / max instead:
 *
 *   D,<ms>,<raw0>,<raw1>,<raw2>,<base0>,<base1>,<base2>,<d0>,<d1>,<d2>,<act>,<lock>
 *
 * pads are skirt, chest, head in that order (touch_input.h); d is raw - base
 * and may be negative; act is a bitmask of Touch_Input_Active(); lock is
 * Touch_Input_Locked() as 0/1. Format revision 2 added the lock column, which is
 * why the header says 2 -- a reader that sees "1" must expect twelve fields.
 * Under a lock the pads still stream exactly as before (they are still being
 * sampled, see touch_input.h); only the actions are muted, so a recording taken
 * with the pads locked is still a valid measurement of the pads.
 *
 * Why the full composite device and not a bare CDC device
 * ------------------------------------------------------
 * The DAP v1 + DAP v2 + CDC descriptor set is the one hardware enumeration is
 * on record for, and firmware/tools/check_cfg_desc.py gates it. A fresh
 * CDC-only descriptor set would need its own evidence before any reading it
 * produced could be trusted. So the USB side is exactly the runtime's; only
 * the application layer differs -- no DAP_Setup(), no DAP service, no BLE, no
 * UART bridge.
 *
 * What it deliberately does NOT do
 * --------------------------------
 * It calls Touch_Input_Poll() rather than Touch_Input_Service(), so the LED
 * actions and their post-action blanking window (TOUCH_ACTION_BLANK_MS) never
 * mask a press. The numbers are therefore the driver's raw behaviour, which is
 * what a threshold is fitted to; the runtime's extra blanking only ever makes
 * a press look *shorter*, never larger.
 *
 * USB driver and descriptors: firmware/dap/usb_hid_probe_device.c,
 * usb_hid_probe_desc.c. CDC class layer: firmware/dap/usb_cdc_acm.c.
 * CH32V20x SDK: openwch/ch32v20x
 * https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "usb_cdc_acm.h"
#include "DAP.h"
#include "ws2812.h"
#include "led_animation.h"
#include "touch_input.h"
#include "key_input.h"

#if !defined(REIMU_CDC_VCP)
#error "touch-telemetry needs -DREIMU_CDC_VCP (it has no other way to speak)"
#endif

/* One poll is about 1.1 ms of blocking ADC work with the stock windows (and
 * roughly twice that with the long head window), so 5 ms leaves the loop
 * comfortably more time than the conversions take while still giving the host
 * 200 samples/s -- enough for a sigma, not so fast that the ring overflows.
 * The line is rebuilt on every poll, so a period change costs nothing else. */
#ifndef TOUCH_TELEMETRY_PERIOD_MS
#define TOUCH_TELEMETRY_PERIOD_MS 5U
#endif

#define TELEMETRY_LINE_MAX 96U

/* Buffers required by the reused probe driver (usb_hid_probe_class.h). */
__attribute__ ((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

static uint32_t telemetry_next_ms;

static char *AppendText(char *p, const char *s)
{
    while (*s != '\0')
    {
        *p++ = *s++;
    }
    return p;
}

static char *AppendU32(char *p, uint32_t value)
{
    char digits[10];
    uint8_t n = 0U;

    do
    {
        digits[n++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (value != 0U);

    while (n != 0U)
    {
        *p++ = digits[--n];
    }
    return p;
}

static char *AppendI32(char *p, int32_t value)
{
    if (value < 0)
    {
        *p++ = '-';
        /* Negate in the unsigned domain: -(-2147483648) is not representable. */
        return AppendU32(p, (uint32_t)0U - (uint32_t)value);
    }
    return AppendU32(p, (uint32_t)value);
}

/* Header, sent repeatedly until the host has read one: the script may attach
 * before or after enumeration, and a one-shot line printed before the CDC TX
 * ring exists is simply lost. Repeating it costs a few bytes a second. */
static void SendHeader(void)
{
    char line[TELEMETRY_LINE_MAX];
    char cfg[64];
    char *p = line;
    uint16_t len;

    Touch_Input_Describe(cfg, (uint16_t)sizeof(cfg));

    p = AppendText(p, "# cirno-touch-telemetry 2 cfg=");
    p = AppendText(p, cfg);
    p = AppendText(p, "\r\n");
    *p = '\0';

    len = (uint16_t)(p - line);
    (void)USB_CDC_PushTx((const uint8_t *)line, len);
}

static void SendSample(uint32_t now)
{
    char line[TELEMETRY_LINE_MAX];
    char *p = line;
    uint8_t pad;
    uint8_t act = 0U;
    uint16_t len;

    p = AppendText(p, "D,");
    p = AppendU32(p, now);

    for (pad = 0U; pad < TOUCH_PAD_COUNT; ++pad)
    {
        *p++ = ',';
        p = AppendU32(p, Touch_Input_Raw(pad));
    }
    for (pad = 0U; pad < TOUCH_PAD_COUNT; ++pad)
    {
        *p++ = ',';
        p = AppendU32(p, Touch_Input_Baseline(pad));
    }
    for (pad = 0U; pad < TOUCH_PAD_COUNT; ++pad)
    {
        *p++ = ',';
        p = AppendI32(p, Touch_Input_Delta(pad));
    }
    for (pad = 0U; pad < TOUCH_PAD_COUNT; ++pad)
    {
        if (Touch_Input_Active(pad) != 0U)
        {
            act |= (uint8_t)(1U << pad);
        }
    }
    *p++ = ',';
    p = AppendU32(p, act);
    /* Format revision 2: the lock column. Appended, not inserted, so a v1
     * reader of the older parsing would merely see one extra field -- and the
     * header version is what tells it to. */
    *p++ = ',';
    p = AppendU32(p, (uint32_t)Touch_Input_Locked());

    p = AppendText(p, "\r\n");
    *p = '\0';

    len = (uint16_t)(p - line);
    /* Never blocks and never retries: a host that is not reading is exactly
     * the case where the ring must stay shallow, so a refused line is dropped
     * rather than spun on. */
    (void)USB_CDC_PushTx((const uint8_t *)line, len);
}

int main(void)
{
    uint32_t now;
    uint32_t last_header_ms = 0U;

    SystemCoreClockUpdate();

    /* USB first, so a fault in the touch bring-up still leaves an identifiable
     * device on the bus instead of a port that pulls D+ up and says nothing. */
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    /* The animation is not part of the measurement, but it owns the 1 kHz
     * millisecond timebase this loop paces itself on (LED_Animation_Millis),
     * and it is what the runtime runs next to the touch poll -- keeping it
     * alive keeps the two images comparable. */
    WS2812_Init();
    LED_Animation_Init();

    Touch_Input_Init();
    /* Nothing may be resting on a pad here: the baseline is a power-up
     * measurement and a finger would be baked in for the whole session. */
    Touch_Input_Calibrate();
    Key_Input_Init();

    /* Best effort right away: if the host is already reading, the first line
     * it sees is the configuration, not a sample it cannot attribute. The
     * repeat below covers the usual case where it attached later. */
    SendHeader();

    for (;;)
    {
        /* The class layer publishes SERIAL_STATE and moves the TX ring onto
         * EP6; without it this image would fill its ring and go quiet. */
        USB_CDC_Service();

        /* The key's whole job in this image is to make the lock column
         * observable: press it and the last field must go 0 -> 1 -> 0. Only a
         * lock is meaningful here -- this image never performs an LED action,
         * so the acknowledge() and the backlight are left out on purpose, and
         * the backlight stays dark even while locked. That difference from the
         * shipped images is the only way to see the lock without being
         * distracted by the strip. */
        Key_Input_Service();
        if (Key_Input_Pressed())
        {
            Touch_Input_ToggleLock();
        }

        now = LED_Animation_Millis();
        if ((int32_t)(now - telemetry_next_ms) >= 0)
        {
            /* Resynchronise instead of bursting after a stall. */
            telemetry_next_ms = now + TOUCH_TELEMETRY_PERIOD_MS;

            Touch_Input_Poll();
            SendSample(now);

            if ((int32_t)(now - last_header_ms) >= 1000)
            {
                last_header_ms = now;
                SendHeader();
            }

            LED_Animation_Service();
        }
    }
}
