/* usb_personality.c - switch EP3/EP4 between CMSIS-DAP v2 and USB-MIDI
 *
 * See usb_personality.h for what the switch costs the host and what survives it.
 * This file is the mechanics: which array the host is served, how the
 * endpoint dispatcher in usb_hid_probe_device.c knows, and -- the part that
 * decides whether any of it works -- how the board makes a host believe the
 * cable was pulled out and put back in.
 *
 * Why the re-enumeration is deferred to Service()
 * ----------------------------------------------
 * The switch tears the USB device down and brings it back up. USBFS_Device_Init(DISABLE)
 * is a full peripheral reset (RESET_SIE | CLR_ALL, NVIC off) plus a 10 us wait,
 * and ENABLE is another reset, the endpoint table, the interrupt mask and the D+
 * pull-up, plus another 10 us. Roughly 15 ms of the board looking like it is not
 * there. Running that from the panel-key handler would do it in the middle of a
 * main-loop pass with the key, the pads, the animation and the serial bridge
 * still to be serviced, and -- worse -- it is a call that a future refactor
 * could plausibly move into a BLE callback, where the stack is the one the USB
 * interrupt also pins its trap frame on. Deferring by one pass costs nothing a
 * finger can feel and keeps the destruction in one place with one caller.
 *
 * What the switch does NOT do
 * ---------------------------
 * It does not try to finish the transfer that is in flight. Once a switch has
 * been accepted, the USB interrupt acknowledges and drops transfers until the
 * device has re-enumerated (uUSB_Quiescing); the host sees its next request go
 * unanswered, retries against a device that has already gone, and re-enumerates.
 * The alternative would be to let the last OUT packet through and wait for the
 * class layer to answer it, which means waiting an unbounded time inside the
 * few milliseconds the port is off the bus -- for a session that is about to be
 * torn down anyway.
 *
 * D+ disconnect: why the sequence below really produces a detach edge
 * ------------------------------------------------------------------
 * This is the one step that cannot be checked off by reading names, because
 * "USBFS_Device_Init(ENABLE)" looks like it does the whole job and does not.
 *
 *   - R8_USB_CTRL bit bUC_DEV_PU_EN (0x20) gates the internal D+ pull-up. It is
 *     what a device uses to announce itself, and it lives in BASE_CTRL, i.e. it
 *     is cleared by USBFS_UC_RESET_SIE | USBFS_UC_CLR_ALL inside
 *     USBFS_Device_Init() itself (both on the disable path and at the start of
 *     the enable path).
 *   - R8_UDEV_CTRL bit bUD_PD_DIS (0x80) is the D+/D- pull-DOWN, and its
 *     polarity is inverted: 1 = disabled, 0 = enabled (ch32v20x_usb.h, and the
 *     SDK's own init writes PD_DIS | PORT_EN, which is "pull-downs off, port
 *     on"). There is no separate "drive D+ low" bit: a device in this silicon
 *     detaches by taking its pull-up away and letting the pull-downs, or the
 *     host's own 15k resistors, pull the line down.
 *
 *   So the sequence that matters is not ENABLE-on-ENABLE, it is:
 *     1. DISABLE  -> CLR_ALL clears bUC_DEV_PU_EN: pull-up gone.
 *     2. UDEV_CTRL = PORT_EN, i.e. PD_DIS cleared: pull-downs ON, port still on.
 *        (The SDK's init never writes this state; it is the "no pull-up, line
 *        held low" state, and it also parks the front end so a stray host packet
 *        cannot start a transaction against a peripheral that is about to be
 *        reset again.)
 *     3. wait. The numbers are from the specification, not measured here: a
 *        host applies a 2 us disconnect debounce before declaring the port gone
 *        (USB 2.0 section 7.1.7.3), and after a connect it wants 10 ms of quiet
 *        before the first reset (7.1.7.5). 5 ms of held-down D+ clears the first
 *        with a factor of 2500 and stays well inside the second, so the blackout
 *        a host notices does not grow.
 *     4. ENABLE   -> CLR_ALL again, endpoint table, then BASE_CTRL = PU_EN | ...:
 *        pull-up back on. That is a fresh connect edge on a line the host has
 *        already declared disconnected -- a real detach/attach, not a re-inited
 *        device the host still thinks it owns.
 *
 *   What that buys: a host that has declared the port disconnected must read
 *   the device and configuration descriptors again when it comes back, so the
 *   personality change is visible even though VID:PID and the device descriptor
 *   are identical in both personalities.
 *
 *   What it does NOT buy, stated so nobody reads more into it than is there: a
 *   speed check. The full-speed identification pull-up and the 1.5k/15k dividers
 *   are internal to this silicon, the line never leaves the 3.0-3.6 V idle range
 *   across the switch, and UDEV_CTRL's DP_PIN/DM_PIN bits report a raw line
 *   level that the pull-up itself sets. So a host sees a disconnect and a
 *   connect and nothing else; the detach is proven by the bus going idle for
 *   milliseconds, not by a level a scope could call out.
 *
 *   ⚠️ Not measured on hardware yet. Everything above follows from the
 *   register definitions and the specification; the actual "does the host drop
 *   the port" observation is in firmware/tools/MIDI_MODE.md section 6.2 and has
 *   not been run.
 *
 * What this file does NOT rely on
 * ------------------------------
 * The BUS_RST interrupt firing at all. A host is entitled to bring a freshly
 * connected device up without one -- and "the hook will clean the rings for us"
 * is exactly the kind of reasoning that leaves a stale EP3 packet in the other
 * transport's slot when it does not hold. Both transports are therefore told to
 * forget the old session by name, before the device is brought back up, through
 * the same entry points their own bus-reset hooks use. The real BUS_RST that
 * follows then clears them a second time, which is free.
 */
#ifdef REIMU_DUAL_TRANSPORT

#include "ch32v20x.h"
#include "led_animation.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_desc.h"
#include "usb_dap_v2.h"
#include "usb_midi.h"
#include "usb_personality.h"

/* The active personality.
 *
 * volatile because it is read from USBFS_IRQHandler (the EP3 dispatch) while the
 * main loop is what writes it. It is only WRITTEN while the USB device is off
 * and its interrupt disabled, so the interrupt can only ever observe a complete
 * value: there is no torn read to defend against, and no lock is needed. */
static volatile uint8_t uPersonality = USB_PERSONALITY_DAP_V2;

/* A switch was requested and its re-enumeration has not run yet. */
static uint8_t uSwitchPending;

/* The personality to present when the switch runs. */
static uint8_t uSwitchTarget = USB_PERSONALITY_DAP_V2;

/* True from the moment a switch is accepted until the device is back up in the
 * new personality. Read by the transfer dispatch in USBFS_IRQHandler_C(). */
volatile uint8_t uUSB_Quiescing;

/* How long the port is held with the pull-up off and the pull-downs on. See the
 * file header: the host's disconnect debounce is 2 us, its connect debounce is
 * 10 ms after SE0, and the SDK's own reset waits 10 us in each direction. 5 ms
 * is far past the first and keeps the total blackout at the same order the
 * device already takes to reset itself. */
#define USB_PERSONALITY_DETACH_MS  5U

/* ---- the dispatcher's view ------------------------------------------------- */

uint8_t USB_Personality_Get(void)
{
    return uPersonality;
}

const uint8_t *USB_Personality_InterfaceName(void)
{
    /* String index 4 changes meaning with the personality: the v2 interface is
     * called "CMSIS-DAP v2", the MIDIStreaming interface "Cirno MIDI". Serving
     * the wrong one is not fatal -- a host would label a port incorrectly -- so
     * it is the kind of thing that would never be noticed without this comment
     * and this branch. */
    return (uPersonality == USB_PERSONALITY_MIDI) ? MyMidiInfo : MyDapV2Info;
}

uint16_t USB_Personality_InterfaceNameLen(void)
{
    return (uint16_t)USB_Personality_InterfaceName()[0];
}

/* ---- request --------------------------------------------------------------- */

int USB_Personality_Set(uint8_t which)
{
    if ((which != USB_PERSONALITY_DAP_V2) && (which != USB_PERSONALITY_MIDI))
    {
        return -2; /* not a personality; refuse rather than pick one */
    }
    if (which == (uSwitchPending ? uSwitchTarget : uPersonality))
    {
        /* Already there, or already on the way there. Both are success: the
         * caller asked for a state the board will be in, and a double tap must
         * not produce two re-enumerations. */
        return 0;
    }

    uSwitchTarget  = which;
    uSwitchPending = 1U;
    /* Stop accepting new traffic at the next transfer interrupt. Nothing above
     * this line touched the USB device, so a caller that is in the USB
     * interrupt itself (it is not, today) would still be safe. */
    uUSB_Quiescing = 1U;
    return 0;
}

/* ---- the switch itself ----------------------------------------------------- */

/* How the switching window is kept quiet, and why not by NAKing endpoints
 * --------------------------------------------------------------------
 * There is no per-endpoint handshake to set up here. Once this window starts,
 * USBFS_IRQHandler_C() acknowledges the pending interrupt and returns without
 * touching any endpoint (the uUSB_Quiescing test at the top of that function),
 * so a packet that arrives after the switch was requested is never handed to a
 * class layer, and the endpoint state cannot be changed from under the switch.
 * The alternative -- walk UEP1/3/5_RX_CTRL and set R_RES_NAK -- needs a write to
 * a peripheral that the next function call resets, and it would run from the
 * main loop while the USB interrupt could still be editing the same registers.
 * A NAK the host never gets to see is not worth that.
 *
 * The interrupt itself stays disabled only for the few milliseconds below; the
 * frames in between are dropped, and the host's retry lands after the
 * re-enumeration, on the new device.
 */

/* Hold D+ low with the peripheral out of the way, then let it come back.
 *
 * The state written here is the one USBFS_Device_Init() cannot express: the
 * port is enabled with the pull-DOWN on and the pull-up off (PD_DIS cleared,
 * DEV_PU_EN cleared by the CLR_ALL the DISABLE path just did). See the file
 * header for why that is the detach on this silicon.
 *
 * Delay_Ms() is the SDK's SysTick-based busy wait, and it does not restore what
 * it borrows: it writes SysTick->CMP = n * p_ms, sets STK_CTLR bit 4 (STCLK,
 * which switches the timebase from HCLK/8 to HCLK) and leaves bit 0 (STE)
 * cleared. That is the frame clock led_animation.c runs on. It survives because
 * LED_Millis() re-arms whenever it finds STE cleared, so nothing hangs -- but the
 * 5 ms spent here is 5 ms in which no frame is produced, and the re-arm that
 * follows shifts the phase. Accepted deliberately: the strip is mid-boot-flash
 * during a personality switch anyway, and a fixed frame table would be a worse
 * trade than a stutter nobody is looking at. It is written down so that nobody
 * later reads the missing frames as an animation bug. */
static void DetachForReenumeration(void)
{
    USBFS_Device_Init(DISABLE);
    USBFSD->UDEV_CTRL = USBFS_UD_PORT_EN;
    Delay_Ms(USB_PERSONALITY_DETACH_MS);
}

void USB_Personality_Service(void)
{
    uint8_t target;

    if (!uSwitchPending)
    {
        return;
    }
    uSwitchPending = 0U;
    target = uSwitchTarget;

    /* From here to the ENABLE nothing may touch the USB registers: the
     * peripheral is being reset from underneath, and the interrupt that could
     * is held off by uUSB_Quiescing. */
    DetachForReenumeration();

    /* Both transports forget everything from the session that just ended. The
     * hooks only publish a "reset pending" scalar; the arrays themselves are
     * rewound by USB_DAP_V2_Service()/USB_MIDI_Service() on the main loop, which
     * cannot run until this function returns. So a packet belonging to the old
     * host cannot be answered by the new one, exactly as after a bus reset. */
    USB_DAP_V2_OnBusReset();
    USB_MIDI_OnBusReset();

    /* Then the personality, while the interrupt is still masked. The EP3
     * dispatch reads this byte, and it must never see the new value while the
     * old configuration is still the one on the bus. */
    uPersonality = target;

    USBFS_Device_Init(ENABLE);

    /* The pull-up has been back for a few microseconds at this point; the host
     * needs 10 ms before it will talk, so re-opening the endpoints here simply
     * means the device is already listening when the first SETUP arrives. */
    uUSB_Quiescing = 0U;

    /* The reference's MIDI sketch runs icy sub-mode C on every LED: a still cool
     * base with no random flare, and light only when a Note On arrives. This
     * board keeps one pattern selector shared by both personalities, so the
     * personality asks for that stillness by name rather than switching the
     * pattern -- the user's chosen pattern survives a DAP round trip, and only
     * the sparkle rate changes. Set after uPersonality so the strip never shows
     * one personality's lighting under the other's descriptors. */
    LED_Animation_SetQuiet((target == USB_PERSONALITY_MIDI) ? 1U : 0U);

    /* Re-arm the frame clock explicitly rather than leaning on LED_Millis()'s
     * own repair. DetachForReenumeration() let Delay_Ms() take SysTick apart
     * (see there); doing it here means the very next LED_Animation_Service()
     * sees a sane timebase instead of the first one to notice paying for it.
     * This only touches STK_CTLR/CNT/CMP, all of which led_animation.c owns too,
     * and it is the same state LED_TickStart() leaves behind. */
    LED_Animation_ResyncTimebase();

    /* Replay the power-up walk. The switch really is a detach and re-attach --
     * the host sees the device disappear and come back as a different one -- so
     * showing the same "waking up" cue the board gives at power-up is what
     * makes the change visible on the panel. Without it the strip keeps drawing
     * the dim resting frame straight through, and the only evidence of a switch
     * is on the host. */
    LED_Animation_ReplayBootRamp();
}

/* ---- boot ------------------------------------------------------------------ */

void USB_Personality_Init(uint8_t boot_personality)
{
    /* The board boots as the probe unless power-off memory says otherwise: a
     * board that comes up as MIDI cannot be debugged with OpenOCD, so DAP v2 is
     * the safe answer for a blank chip, a torn record, or any value this build
     * does not recognise. panel_key.c decides that question
     * (Panel_Key_BootPersonality()) and passes the answer in here, which is why
     * this takes a parameter instead of hard-coding the probe.
     *
     * It is set as the CURRENT personality rather than scheduled through
     * USB_Personality_Set(): a switch would arm uSwitchPending, and the service
     * loop would then tear the device down and back up on the very first pass
     * after enumeration -- which is the double enumeration this whole ordering
     * exists to avoid. Setting all three state words here makes the board
     * enumerate once, as the remembered device. */
    uPersonality   = (boot_personality == USB_PERSONALITY_MIDI)
                         ? (uint8_t)USB_PERSONALITY_MIDI
                         : (uint8_t)USB_PERSONALITY_DAP_V2;
    uSwitchTarget  = uPersonality;
    uSwitchPending = 0U;
    uUSB_Quiescing = 0U;

    /* Standby lighting has to match the personality from the first frame: icy
     * sub-mode C is the reference's MIDI standby (a still cool base, light only
     * on a Note On), while the probe keeps the sparkle it has always had.
     * LED_Animation_Init() also clears this, but the two entry points are not
     * ordered by contract, so state it here as well. */
    LED_Animation_SetQuiet((uPersonality == USB_PERSONALITY_MIDI) ? 1U : 0U);

    /* Both rings start empty, FROM HERE -- the clear is spelled out instead of
     * being left to the two Init() calls. Neither Init() states in its contract
     * that it may run before USBFS_Device_Init(); the bus-reset hooks do, and
     * they are the same code (publish "reset pending", and the service loop
     * rewinds). So the boot path uses the one entry point whose contract this
     * file can actually honour. */
    USB_DAP_V2_OnBusReset();
    USB_MIDI_OnBusReset();
}

#endif /* REIMU_DUAL_TRANSPORT */
