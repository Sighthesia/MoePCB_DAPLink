/* usb_dap_native_runtime_main.c - ReimuMoePCB CMSIS-DAP runtime entry
 *
 * Reuses the exact native CompatibilityHID USBFS driver, descriptors, endpoint
 * buffers and interrupt handler from the enumeration-verified probe image
 * (firmware/dap/usb_hid_probe_device.c, usb_hid_probe_desc.c), and replaces
 * only the HID application layer with the DAP request/response adapter.
 * USB driver base: openwch/ch32v20x
 * https://github.com/openwch/ch32v20x
 * CMSIS-DAP core: ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 */
#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "usb_dap_native_runtime.h"
#ifdef REIMU_DAP_V2
#include "usb_dap_v2.h"
#endif
#ifdef REIMU_MIDI_MODE
#include "usb_midi.h"
#endif
#ifdef REIMU_DUAL_TRANSPORT
/* Both transports are linked and one of them owns EP3/EP4 at a time. */
#include "usb_midi.h"
#include "usb_personality.h"
#endif
#ifdef REIMU_CDC_VCP
#include "usb_cdc_acm.h"
#include "uart_bridge.h"
#endif
#ifdef MOEPCB_BLE_RUNTIME
#include "moepcb_ble_wch.h"
#include "moepcb_ble_profile.h"
#include "moepcb_ble_central.h"
#include "moepcb_wireless_link.h"
#include "moepcb_peer_link.h"
#include "moepcb_ble_transport.h"
#include "moepcb_fault_report.h"
#endif
#include "DAP_config.h"
#include "DAP.h"
#include "led_animation.h"
#include "touch_input.h"
#include "key_input.h"
#include "panel_key.h"
#ifdef MOEPCB_OTA_ENABLE
#include "moepcb_ota.h"
#endif

#if defined(REIMU_RT_PAD_FLASH) || defined(REIMU_RT_PAD_BIG) || defined(REIMU_RT_PAD_HUGE)
/* Bisection debug-e/k/n: grow flash usage with inert padding while keeping
 * the RAM layout byte-identical to debug-a. NOTE: the pad must NOT be
 * volatile itself (GCC would move a volatile const into .data/RAM);
 * instead a volatile pointer holds the reference so --gc-sections keeps it.
 * RAM impact is one 4-byte pointer.
 * e = 3600 B (file ~8.9 KiB, 9 erase blocks, enumerates);
 * k = 3800 B (file ~9.1 KiB, still 9 blocks: separates file size from
 * block count and from DAP content);
 * n = 5800 B (file ~11.1 KiB, 11 blocks, no DAP: mirror of l, splits
 * rail-sag (long write) from DAP content). */
#ifdef REIMU_RT_PAD_HUGE
static const uint8_t reimu_rt_pad_flash[5800] __attribute__((aligned(4))) = { 0xA5U };
#elif defined(REIMU_RT_PAD_BIG)
static const uint8_t reimu_rt_pad_flash[3800] __attribute__((aligned(4))) = { 0xA5U };
#else
static const uint8_t reimu_rt_pad_flash[3600] __attribute__((aligned(4))) = { 0xA5U };
#endif
static const uint8_t *volatile reimu_rt_pad_flash_keep = reimu_rt_pad_flash;
#endif

#if defined(REIMU_RT_PAD_RAM)
/* Bisection debug-f: shift the RAM layout upward (endpoint buffers move)
 * while keeping flash usage close to debug-a. main.c links first, so this
 * precedes every endpoint buffer. */
static uint8_t volatile reimu_rt_pad_ram[512] __attribute__((aligned(4)));
#endif

#if defined(REIMU_RT_LINK_CORE)
/* File-scope volatile pointer: a function-local static was observed to be
 * dropped when the main loop below became infinite (debug-h). A global with
 * an initializer relocation keeps the whole DAP core reachable. */
static uint32_t (*volatile reimu_rt_keep_dap)(const uint8_t *,
                                              uint8_t *) = &DAP_ExecuteCommand;
#endif

/* Volatile busy-wait: observable reads/writes, cannot be optimized away. */
static volatile uint32_t reimu_rt_blink_ctr;
static void reimu_rt_blink_spin(uint32_t n)
{
    reimu_rt_blink_ctr = 0;
    while (reimu_rt_blink_ctr < n)
    {
        reimu_rt_blink_ctr++;
    }
}

/* Buffers required by the reused probe driver (usb_hid_probe_class.h). */
__attribute__ ((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

int main(void)
{
    uint8_t dap_started = 0;
#ifdef MOEPCB_BLE_RUNTIME
    uint8_t fault_report_mode;
#endif

    SystemCoreClockUpdate();
#ifdef MOEPCB_BLE_RUNTIME
    /* Crash forensics first: on the boot after the BLE bring-up killed the
     * board this returns non-zero and the bring-up is skipped entirely, so
     * the record stays readable over USB (vendor command 0x80/0x13). See
     * firmware/dap/moepcb_fault_report.h. */
    fault_report_mode = (uint8_t)MoEPCB_FaultReportInit();
#endif
    /* USB comes up before the BLE bring-up in BLE images. The bring-up is the
     * one step that has been observed to stop the board dead, and when it runs
     * first there is no way to tell "USB never enumerated" apart from
     * "enumeration was never serviced": both leave a device that pulls D+ up
     * and then ignores the host. Coming up first pins the failure to the BLE
     * side. Non-BLE images keep their original order unchanged (this block is
     * the only place the order differs, and they do not compile it). */
    USBFS_RCC_Init();
    MoEPCB_UsbSerialNumberInit();
#ifdef REIMU_MIDI_MODE
    /* Before the device is enabled: Init() only touches the interpretation
     * ring, and doing it first means the first note of the first session
     * cannot land in a ring that was never rewound. */
    USB_MIDI_Init();
    /* This image is MIDI for its whole lifetime, so its standby is the
     * reference's icy sub-mode C from boot: a still cool base, light only on a
     * Note On (KNMK-0002A_Cirduino_MIDI_Twinkle calls icy(LED, C) on all six).
     * The dual image reaches the same state through USB_Personality_Set(). */
    LED_Animation_SetQuiet(1U);
#endif
#ifdef REIMU_DUAL_TRANSPORT
    /* Before the device is enabled, for the same reason as the line above: the
     * personality is what the descriptor dispatcher and the EP3 dispatch read,
     * and both transports' rings have to be clean before the first packet can
     * arrive. Doing it after Init(ENABLE) would leave a window of a few SOFs
     * where EP0 could be asked for a configuration while the personality byte
     * was still whatever .bss happened to be -- zero, which means DAP v2, so the
     * window is harmless in practice and is removed anyway rather than argued
     * about. */
#ifdef MOEPCB_BLE_RUNTIME
    /* Power-off memory: a remembered MIDI personality has to be decided here,
     * before the bus is enabled, or the device would enumerate as DAP v2 and
     * then re-enumerate into MIDI a moment later -- two enumerations, and a host
     * that saw the first one may well have already opened a session on it.
     *
     * Panel_Key_Init() therefore runs here rather than with the other inputs
     * below: it is what loads the record. Everything else it applies (pattern,
     * brightness, radio, touch lock) waits for Panel_Key_ApplySettings() after
     * LED_Animation_Init() and Touch_Input_Init(), because none of those layers
     * exist yet. */
    Panel_Key_Init();
    USB_Personality_Init(Panel_Key_BootPersonality());
#else
    USB_Personality_Init(USB_PERSONALITY_DAP_V2);
#endif
#endif
    USBFS_Device_Init(ENABLE);
#ifdef MOEPCB_OTA_ENABLE
    MoEPCB_OtaGlobalInit(MOEPCB_OTA_MODE_APP);
#endif

#ifdef MOEPCB_BLE_RUNTIME
    if (!fault_report_mode)
    {
        /* Independent watchdog before the risky step: a hang in the bring-up
         * or in the main loop then reboots into the report path instead of
         * sitting there looking like a dead USB port. */
        MoEPCB_FaultReportArmWatchdog();

        /* WCH BLE bring-up uses Delay_Us during crystal/RTC initialization.
         * Keep the same precondition as the verified BLE-only entry point. */
        Delay_Init();
        /* BLE is a BLE-only build concern; ordinary runtime images do not see
         * it. The wireless link owns the single transport RX consumer, so the
         * Central RX callback stays detached in link builds (see
         * moepcb_wireless_link.h): CentralService's drain is then a no-op and
         * frames are never split between two consumers. */
        (void)MoEPCB_BleWchInit();
        (void)MoEPCB_WirelessLinkInit();
        /* Request timeouts are durations, not main-loop iterations: the loop
         * runs far faster than 1 kHz, which made the call-count timeout a few
         * milliseconds and timed out every BLE reply. */
        MoEPCB_WirelessLinkSetTimeSource(LED_Animation_Millis);
        /* Install the board-to-board conversation handlers on top of the
         * link's default PING responder. */
        MoEPCB_PeerLinkInit();
        MoEPCB_FaultReportFeedWatchdog();
    }
#endif

#if !defined(REIMU_RT_NO_DAP)
    /* The LED animation must not depend on USB enumeration: gating it behind
     * SET_CONFIGURATION left the strip frozen on its first frame whenever the
     * host reset the bus or never configured the device. DAP_Setup() also
     * calls WS2812_Init() later; doing it here is idempotent. */
    WS2812_Init();
    LED_Animation_Init();
    /* Touch is baselined here, after the animation and before the loop starts,
     * exactly as the reference records ADCTouch.read(pin, 500) in setup().
     * The baseline is a power-up measurement of untouched pads, so it has to
     * be taken once and never re-derived; nobody may be resting on a pad while
     * it runs. It costs about 5 ms of blocking conversions, which only ever
     * costs the first couple of animation frames. */
    Touch_Input_Init();
    Touch_Input_Calibrate();
    /* The physical key that mutes the pads (PB8). Image-wide, so it comes up
     * with the other two inputs and before the main loop, not behind
     * SET_CONFIGURATION: the panel has to answer a press on a board that is
     * only on a charger. */
    Key_Input_Init();
#ifndef REIMU_DUAL_TRANSPORT
    /* Dual images did this before USBFS_Device_Init() -- see there. Init is
     * idempotent and only loads the record, so the single-personality images
     * (which have no personality to choose) can do it here with everything
     * else. */
    Panel_Key_Init();
#endif
    /* Apply what the record asked for: pattern, brightness, radio advertising
     * and the touch lock. Must come after LED_Animation_Init() and
     * Touch_Input_Init(), which it needs, and before the main loop, so the
     * strip is already the remembered pattern on the first visible frame
     * rather than switching into it once the loop starts. The USB personality
     * is not part of this -- it was decided before enumeration. */
    Panel_Key_ApplySettings();
#ifdef MOEPCB_BLE_RUNTIME
    if (fault_report_mode)
    {
        /* Visible marker for "this board is serving a crash report, not
         * running BLE": one activity burst on the strip at boot. The record
         * itself is read over USB (vendor command 0x80/0x13). */
        LED_Activity_Event();
    }
#endif
#endif

#ifdef REIMU_CDC_VCP
    /* The serial bridge comes up here, not behind SET_CONFIGURATION: the point
     * of a bridge is that the target sees a live, correctly framed line as soon
     * as the probe is powered, whether or not a host has opened the port yet.
     * Nothing on EP5/EP6 can move before enumeration anyway. */
    UART_Bridge_Init();
#endif

    while (1)
    {
#ifdef MOEPCB_BLE_RUNTIME
        if (fault_report_mode)
        {
            /* Report mode: no BLE, no watchdog, just the DAP/USB side staying
             * alive so the record can be read. The record is only dropped by a
             * power cycle or by an explicit clear. */
            if (MoEPCB_FaultReportClearPending())
            {
                /* Let the response for the clear command leave USB first. */
                reimu_rt_blink_spin(4000000U);
                NVIC_SystemReset();
            }
        }
        else
        {
        /* Fixed event budget; callbacks run here, never from BLE IRQ context.
         * Role service first (Central scan-retry gate / Peripheral
         * re-advertise countdown), then the wireless link (transport RX
         * drain through the frame parser, bounded dispatch, TX streaming).
         * Touch/LED/DAP-fill/UART-bridge keep their existing non-BLE paths
         * below and are never called from any BLE callback. */
        MoEPCB_FaultReportHeartbeat();
        MoEPCB_BleWchService((uint16_t)MOEPCB_BLE_SERVICE_BUDGET);
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
        MoEPCB_BleCentralService((uint16_t)MOEPCB_BLE_SERVICE_BUDGET);
#else
        MoEPCB_BleProfileAdvRetryTick();
#endif
        MoEPCB_WirelessLinkService((uint16_t)MOEPCB_BLE_SERVICE_BUDGET);
        /* Retry a chunk the stack rejected as busy.  The link hands a whole
         * frame to the transport once; without this kick a rejected tail
         * chunk would never be retried. */
        MoEPCB_BleTransportService();
        /* Board-to-board conversation: open HELLO, heartbeat, head-touch WINK,
         * and the deferred LED feedback.  Runs after the link service so the
         * handler flags it consumes are already set for this pass. */
        MoEPCB_PeerLinkService();
        /* The loop completed a full pass: kick the watchdog, which is what
         * makes a stopped loop (not a fault) show up as a reset + report. */
        MoEPCB_FaultReportFeedWatchdog();
        }
#endif
#if !defined(REIMU_RT_NO_DAP)
        /* The panel: key first, then the pads it mutes. The gesture and the
         * lock flip it may cause both land before the poll they have to
         * affect, so a press that locks cannot also fire the pad under the same
         * hand. Panel_Key_Service() reads the key's edges itself and judges the
         * gesture on release (panel_key.h). Same level as the animation service
         * and never in an interrupt, for the same reason the touch poll is not:
         * an ADC conversion there would stall the USB endpoint. */
        Key_Input_Service();
        Panel_Key_Service();
#ifdef REIMU_DUAL_TRANSPORT
        /* Immediately behind the key, and before everything that could block:
         * a completed >= 3 s gesture has only RECORDED a personality switch so
         * far (panel_key_midi.c), and this is the pass that carries it out. It
         * cannot be folded into Panel_Key_Service() -- the destruction has to
         * happen somewhere that is not the gesture handler -- and putting it
         * after the pads or the animation would add their blocking ADCs and
         * WS2812 frames (up to ~1 ms) to the already-modest 15 ms the device is
         * off the bus. One pass, one call, nothing pending on almost every pass:
         * the flag is read and the function returns. */
        USB_Personality_Service();
#endif
        /* Same level as the animation service and never in an interrupt: an
         * ADC conversion is blocking, and a blocking conversion in an ISR
         * would stall the USB endpoint mid-packet. */
        Touch_Input_Service();
        LED_Animation_Service();

        /* 自持续 SWD 流量（厂商命令 0x0D/0x0E 开关）。
         *
         * 必须排在 USB 服务**之前**：开了之后这一项会一直发 SWD 传送直到
         * 主机来关它，中间几乎不让出 CPU。这样总线占用率从 2.7% 提到接近 100%，
         * 示波器的抓取窗口里必然有完整传送。
         *
         * 代价是开了之后 USB 会明显变慢（DAP 命令要排队），所以它只是个
         * 测量用的模式，正常调试不要开。
         */
        DAP_Vendor_Fill_Service();
#endif
#if defined(REIMU_RT_NO_DAP)
        /* Bisection debug-a: strong ISR hooks + runtime BSS stay linked, but
         * neither DAP_Setup() nor the runtime service ever runs. */
        (void)dap_started;
#if defined(REIMU_RT_PAD_FLASH) || defined(REIMU_RT_PAD_BIG) || defined(REIMU_RT_PAD_HUGE)
        (void)reimu_rt_pad_flash_keep;
#endif
#if defined(REIMU_RT_PAD_RAM)
        (void)reimu_rt_pad_ram[0];
#endif
#if defined(REIMU_RT_LINK_CORE)
        /* Bisection debug-d: keep the whole CMSIS-DAP core linked (same
         * retention as debug-c) without ever executing it. The file-scope
         * volatile pointer above holds the reference; this read keeps it.
         * NOTE: must precede the BLINK loop below, else it is unreachable. */
        (void)reimu_rt_keep_dap;
#endif
#if defined(REIMU_RT_BLINK)
        /* Bisection heartbeat: toggle the D+ pullup so the host must show
         * periodic connects. Proves the CPU reaches the main loop and can
         * drive the USB peripheral. NOTE: the counter must be volatile; a
         * plain empty for-loop is deleted as dead code by -Os (observed:
         * +32 B only, D+ flapped at kHz and the hub gave up the port). */
        for (;;)
        {
            USBFS_Device_Init(ENABLE);
            reimu_rt_blink_spin(2000000U);
            USBFS_Device_Init(DISABLE);
            reimu_rt_blink_spin(2000000U);
        }
#endif
#else
        if (!USBFS_DevEnumStatus)
        {
            /* A bus reset clears the USB configuration. The next
             * SET_CONFIGURATION must run DAP_Setup() again. */
            dap_started = 0;
            continue;
        }

        /* Configure the SWD pins only after the host has configured the device,
         * keeping the verified USB enumeration timing untouched. */
        if (!dap_started && USBFS_DevEnumStatus)
        {
#if !defined(REIMU_RT_SERVICE_ONLY)
#if !defined(REIMU_RT_SETUP_ONLY)
            DAP_Setup();
#else
            DAP_Setup();
#endif
#endif
            dap_started = 1;
            /* No activity burst here. Enumeration is not probe work: the host
             * configuring the device says nothing about a target being talked
             * to, and the burst is expensive to look at -- LED_Activity_Event()
             * pins the gauge at CIRNO_ACTIVITY_GAUGE_MAX, which plays the whole
             * masterspark release and then the warm-orange charge falloff, i.e.
             * roughly half a second of the entire strip breathing amber right
             * after the boot ramp hands the strip to the pattern.
             *
             * It used to fire twice per power-up in practice (bus reset, then
             * SET_CONFIGURATION) and a personality switch replays both, so the
             * panel-key tier that re-enumerates on purpose also ended on a
             * yellow breath nobody asked for. DAP traffic still lights it up --
             * DAP_Activity_Note() is the one place that knows a real probe
             * session is in progress. */
        }

        /* Keep the native USB state machine alone until SET_CONFIGURATION has
         * completed. Runtime endpoint traffic starts only after DAP setup. */
        if (dap_started)
        {
#if !defined(REIMU_RT_SETUP_ONLY)
            DAP_Native_Runtime_Service();
#if defined(REIMU_DAP_V2) && !defined(REIMU_MIDI_MODE)
            /* The v2 bulk interface shares the same DAP_ExecuteCommand()
             * core, so it gets its own service call right behind the HID one.
             * It gates itself on nothing: EP3/EP4 only carry traffic after
             * the host has configured the device, which is exactly the
             * dap_started condition this whole block is inside. */
            USB_DAP_V2_Service();
#endif
#if defined(REIMU_DUAL_TRANSPORT)
            /* The dual image's equivalent of the two blocks above: exactly one of
             * them runs, chosen by the personality the host was enumerated
             * against. Running both would be wrong in a way that is easy to miss
             * -- a transport whose ring is empty does nothing visible, but the
             * v2 service also re-arms EP4 from its own buffer, and doing that
             * while the MIDI personality owns EP4 would put a stale DAP reply
             * byte on a pipe the host has opened as MIDI IN. */
            if (USB_Personality_Get() == USB_PERSONALITY_MIDI)
            {
                USB_MIDI_Service();
            }
            else
            {
                USB_DAP_V2_Service();
            }
#endif
#if defined(REIMU_MIDI_MODE)
            /* EP3/EP4 carry USB-MIDI here instead of CMSIS-DAP v2, so this
             * takes the slot the call above would have had. Same gating
             * argument: EP3 only carries packets after SET_CONFIGURATION,
             * and the MIDI service only consumes a ring the interrupt fills.
             * Before LED_Animation_Service() on the next pass is early enough
             * -- a note is a one-shot flash, not something that has to land
             * inside the frame it arrived in. */
            USB_MIDI_Service();
#endif
#ifdef REIMU_CDC_VCP
            /* The virtual serial port is a third consumer of this loop. It
             * gates itself on nothing, for the same reason the v2 interface
             * does: EP5 and EP6 only carry traffic after the host has
             * configured the device, which is exactly the dap_started
             * condition this whole block is inside. Order matters in one
             * direction only -- the bridge pushes UART bytes into the CDC TX
             * ring, and USB_CDC_Service() is what actually puts them on EP6 --
             * so it runs first and the rings stay shallow. */
            UART_Bridge_Service();
            USB_CDC_Service();
#endif
#endif
        }
#endif
#ifdef MOEPCB_OTA_ENABLE
        {
            uint8_t ota_reboot = MoEPCB_OtaRebootPending(MoEPCB_OtaGlobal());
            if (ota_reboot != 0U)
            {
                static uint32_t ota_reboot_at = 0U;
                uint32_t now_ms = LED_Animation_Millis();
                if (ota_reboot_at == 0U)
                {
                    ota_reboot_at = (now_ms == 0U) ? 1U : now_ms;
                }
                else if ((uint32_t)(now_ms - ota_reboot_at) >= 150U)
                {
                    USBFS_Device_Init(DISABLE);
                    USBFSD->UDEV_CTRL = USBFS_UD_PORT_EN;
                    reimu_rt_blink_spin(300000U);
                    MoEPCB_BootExecuteReboot(ota_reboot == 2U);
                }
            }
        }
#endif
    }
}
