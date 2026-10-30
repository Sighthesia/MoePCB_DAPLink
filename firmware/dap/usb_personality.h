/* usb_personality.h - which transport owns EP3/EP4: CMSIS-DAP v2 or USB-MIDI
 *
 * The board has one pair of bulk endpoints left over after HID (EP1/EP2) and the
 * serial port (EP5/EP6/EP7) have taken theirs, and two functions that want it:
 * the CMSIS-DAP v2 vendor interface a debugger speaks, and a USB-MIDI function a
 * sequencer speaks. There is no third pair -- DEF_UEP_NUM is 8 and EP0..EP7 are
 * all spoken for -- so the two are mutually exclusive and the only way to have
 * both on one board is to present one at a time.
 *
 * The user's decision (docs/superpowers/plans/2026-10-26-panel-key-actions.md,
 * section 1) is that this is a mode switch, not a coexistence: using MIDI means
 * not needing a probe. Hence one panel-key tier moves the device between them,
 * and "between them" means the device re-enumerates -- a USB device cannot
 * change its configuration set without the host letting go of it first.
 *
 * What a switch COSTS, and why the doc has to say it
 * -------------------------------------------------
 * The host sees the device disconnect and a new device appear at the same
 * VID:PID. Every open handle dies with it: a pyOCD/OpenOCD session, an open
 * /dev/ttyACM*, an open MIDI port. On Windows the interface set changes shape
 * (v2 vendor interface <-> Audio/MIDIStreaming), so a binding made for one
 * personality may have to be redone by hand for the other. None of that is a
 * bug and none of it can be papered over from this side.
 *
 * What does NOT change, in either personality
 * -------------------------------------------
 *   - CMSIS-DAP v1 over HID (EP1 OUT / EP2 IN) stays, so pyOCD keeps working in
 *     MIDI mode by falling back to the HID transport. OpenOCD does not: its
 *     cmsis-dap driver needs the vendor bulk interface, so it can only debug
 *     the board while the DAP v2 personality is active.
 *   - the serial bridge (CDC on EP5/6/7) stays. It is re-enumerated like
 *     everything else, but it comes back.
 *   - the radio. BLE is a separate stack on separate hardware and is not part of
 *     the USB device at all, so the panel key's advertising tier means the same
 *     thing in both personalities.
 *
 * Scope: only the dual image (REIMU_DUAL_TRANSPORT, `usb-dap-native-runtime-dual`)
 * compiles a real implementation. Every other image has exactly one
 * personality, chosen at build time, and gets the inline stubs below: they
 * answer "DAP v2" and refuse to switch, which is the truth for those images and
 * costs them no code. That is also why cirno_lights_touch never links this file.
 */
#ifndef CIRNO_USB_PERSONALITY_H
#define CIRNO_USB_PERSONALITY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The two personalities. DAP_V2 is 0 because it is the boot personality and
 * the sign of a zeroed .bss: a board that never runs USB_Personality_Init()
 * (the single-personality images) therefore presents the probe, never MIDI. */
#define USB_PERSONALITY_DAP_V2 0U
#define USB_PERSONALITY_MIDI   1U

#ifdef REIMU_DUAL_TRANSPORT

/* Record the boot personality (DAP v2) and drop anything the transport layer
 * queued before the USB device was up. Call before the first USBFS_Device_Init()
 * and before USB_DAP_V2_Init()/USB_MIDI_Init(), which it calls. Main loop,
 * once, before the loop starts. */
/* `boot_personality` is the personality the board should ENUMERATE as. Pass
 * USB_PERSONALITY_DAP_V2 unless power-off memory says MIDI
 * (Panel_Key_BootPersonality()). It is installed as the current personality, not
 * scheduled as a switch, so the device enumerates exactly once. */
void USB_Personality_Init(uint8_t boot_personality);

/* The personality the device is presenting. Safe from anywhere, including the
 * USB interrupt: it is one byte read, and it only changes while the USB device
 * is switched off (see USB_Personality_Set). */
uint8_t USB_Personality_Get(void);

/* Ask for a personality. Returns 0 when the request was accepted or the device
 * is already presenting it, non-zero when it cannot be done.
 *
 * This only records the request. The re-enumeration itself happens in
 * USB_Personality_Service(), for a reason that is worth stating: the switch
 * pulls the USB device down and back up, and doing that inside the panel-key
 * handler would run it in the middle of a main-loop pass that still has the
 * key, the pads, the animation and the serial bridge to service -- and, if the
 * call ever moved into a callback, inside a stack the USB interrupt also uses.
 * Deferring costs one main-loop pass and makes the ordering explicit. */
int USB_Personality_Set(uint8_t which);

/* Advance a pending switch. Call once per main-loop pass; it returns
 * immediately when nothing is pending. Blocks for ~15 ms only on the pass that
 * performs the switch (the device really is off the bus for that time). */
void USB_Personality_Service(void);

/* The interface name at string index 4, and its length. Index 4 means "CMSIS-DAP
 * v2" in the probe personality and "Cirno MIDI" in the MIDI one; the two
 * interfaces can never be present together, so one index still has one meaning
 * -- but which meaning is a run-time fact here, and EP0 has to answer with the
 * one that matches the configuration it is currently serving. */
extern const uint8_t *USB_Personality_InterfaceName(void);
uint16_t USB_Personality_InterfaceNameLen(void);

#else /* !REIMU_DUAL_TRANSPORT */

/* Single-personality images: the answers are constants. static inline so they
 * disappear entirely and the images keep the exact bytes they had before the
 * dual target existed. */
#if defined(REIMU_MIDI_MODE)
/* The one image whose single personality is MIDI. */
static inline uint8_t USB_Personality_Get(void)       { return USB_PERSONALITY_MIDI; }
#else
static inline uint8_t USB_Personality_Get(void)       { return USB_PERSONALITY_DAP_V2; }
#endif

/* Nothing to switch to: -1 rather than 0, so a caller cannot mistake "this
 * image has one personality" for "switched successfully". */
static inline int USB_Personality_Set(uint8_t which)
{
    (void)which;
    return -1;
}

static inline void USB_Personality_Init(uint8_t boot_personality)
{
    (void)boot_personality;
}
static inline void USB_Personality_Service(void) { }

#endif /* REIMU_DUAL_TRANSPORT */

#ifdef __cplusplus
}
#endif

#endif /* CIRNO_USB_PERSONALITY_H */
