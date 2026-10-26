/* usb_midi.h - USB-MIDI (class 1.0, MIDIStreaming) input for the native probe
 *
 * The board can present itself as a class-compliant MIDI device instead of a
 * CMSIS-DAP v2 probe. This file is the class layer for that personality: it
 * owns EP3 OUT, turns the 4-byte USB-MIDI event packets that arrive there into
 * Note On events, and hands them to the animation layer.
 *
 * Reference for the wire format: USB Device Class Definition for MIDI Devices
 * release 1.0, section 4 ("USB-MIDI Event Packets").
 * https://usb.org/sites/default/files/midi10.pdf
 * The Arduino sketch this board's effect comes from (Note On -> one random LED
 * lights up) is docs/ref/MoePCB/examples/KNMK-0002A_Cirduino_MIDI_Twinkle; it
 * uses the MIDIUSB library, which does the same unpacking this file does.
 *
 * Interface and endpoint budget. This pins exactly the same endpoint pair as
 * the v2 transport, so the two personalities are mutually exclusive by
 * construction -- there is no second bulk pair left on the block:
 *
 *   EP0        control                       the whole device
 *   EP1 OUT    interface 0  HID  v1          CMSIS-DAP command
 *   EP2 IN     interface 0  HID  v1          CMSIS-DAP reply
 *   EP3 OUT    interface 2  MIDIStreaming    host -> device MIDI (bulk 64)
 *   EP4 IN     interface 2  MIDIStreaming    device -> host (bulk 64, unused)
 *   EP5 OUT    interface 4  CDC  data        host -> bridge
 *   EP6 IN     interface 4  CDC  data        bridge -> host
 *   EP7 IN     interface 3  CDC  ctl         SERIAL_STATE notification
 *
 * Everything here is gated on (REIMU_MIDI_MODE or REIMU_DUAL_TRANSPORT) and on
 * REIMU_DAP_V2: the MIDI function itself is the gate, but the endpoint wiring
 * (buffers, UEPn_MOD, the EP3/EP4 interrupt cases) is shared with the v2
 * transport in the driver and lives under REIMU_DAP_V2 there. A MIDI image
 * therefore defines REIMU_DAP_V2 as well.
 *
 * The two personalities that carry this file differ in one respect only:
 * REIMU_MIDI_MODE additionally says "there is no v2 interface in this build"
 * (the descriptor, the DAP runtime adapter and the panel key read it that way),
 * while REIMU_DUAL_TRANSPORT keeps both interfaces compiled in and chooses at
 * run time (usb_personality.h). Everything below is identical for both: the
 * ring, the Note On decode and the service loop do not care which build they are
 * in, only whether packets are arriving.
 */
#if (defined(REIMU_MIDI_MODE) || defined(REIMU_DUAL_TRANSPORT)) && defined(REIMU_DAP_V2)

#ifndef REIMU_USB_MIDI_H
#define REIMU_USB_MIDI_H

#include <stdint.h>

/* ---- USB-MIDI event packet field values (MIDI 1.0 spec, table 4-1) -------- */

/* Code Index Number, the high nibble of byte 0. Only Note On is acted on; the
 * rest are listed so the skip in usb_midi.c can be read as a decision rather
 * than an omission. */
#define USB_MIDI_CIN_NOTE_OFF        0x08U /* 3-byte channel message            */
#define USB_MIDI_CIN_NOTE_ON         0x09U /* 3-byte channel message            */
#define USB_MIDI_CIN_CONTROL_CHANGE  0x0BU /* 3-byte channel message            */
#define USB_MIDI_CIN_PITCH_BEND      0x0EU /* 3-byte channel message            */
#define USB_MIDI_CIN_SYSEX_START     0x04U /* top level SysEx start/continue    */
#define USB_MIDI_CIN_SYSEX_END_2     0x06U /* SysEx ends with following 2 bytes */
#define USB_MIDI_CIN_SYSEX_END_3     0x07U /* SysEx ends with following 3 bytes */

/* No event packet exists for "USB-MIDI" -- that is the win32 waveOut device id
 * the low nibble of byte 0 carries, which is zero on every host that does not
 * route through a Windows kernel cable. Kept only as documentation of the
 * layout: byte 0 = cin | cable, bytes 1..3 = the MIDI message. */
#define USB_MIDI_PACKET_SIZE         4U

/* Status byte of the MIDI message carried by a CIN 0x09 packet. */
#define USB_MIDI_STATUS_NOTE_ON      0x90U
#define USB_MIDI_STATUS_TYPE_MASK    0xF0U

/* ---- ISR hooks, called by usb_hid_probe_device.c ------------------------- */

/* One bulk packet landed on EP3. Runs inside USBFS_IRQHandler: it may copy the
 * packet into the event ring and bump counters, and nothing else. In
 * particular it must never reach the animation layer -- WS2812_Show() is a
 * bare-metal bit-banged frame that runs for milliseconds with interrupts
 * effectively unserviced. The event ring is the whole reason this split
 * exists. */
extern void USB_MIDI_OnEp3Out(const uint8_t *buf, uint16_t len);

/* Bus reset. Same rule as the hook above: publish scalars only; the service
 * loop rewinds the ring. */
extern void USB_MIDI_OnBusReset(void);

/* ---- main-loop side ------------------------------------------------------ */

/* Arm the module: drop whatever the ring holds and forget the counters from a
 * previous session. Call once, after the USB device is initialised and before
 * the first USB_MIDI_Service(). Deliberately does not require the host to have
 * configured the device -- EP3 only carries traffic after SET_CONFIGURATION,
 * so gating it there would only delay a reset that can never have anything to
 * reset. */
extern void USB_MIDI_Init(void);

/* Hand at most one pending Note On to LED_Animation_NoteOn(). Never blocks and
 * never touches the endpoint: everything EP4-related is already done by the
 * time it is called, because this device does not transmit. Call from the main
 * loop, alongside the other services. */
extern void USB_MIDI_Service(void);

/* Packets dropped because the event ring was full. A host that streams a whole
 * chord (or a sequencer dumping a track) can outrun a 100 Hz animation loop;
 * losing notes is the correct outcome, blocking the ISR is not. Diagnostics
 * only. */
extern uint32_t USB_MIDI_GetDroppedEvents(void);

/* Note On events accepted and handed on, including ones dropped later by the
 * LED layer. Diagnostics only. */
extern uint32_t USB_MIDI_GetNoteOnCount(void);

#endif /* REIMU_USB_MIDI_H */
#endif /* (REIMU_MIDI_MODE || REIMU_DUAL_TRANSPORT) && REIMU_DAP_V2 */
