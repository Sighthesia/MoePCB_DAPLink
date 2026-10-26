/* usb_midi.c - USB-MIDI (class 1.0) input: Note On drives one LED
 *
 * See usb_midi.h for the endpoint budget and for why this file and
 * usb_dap_v2.c can never be in the same image. This one is deliberately much
 * smaller than a full MIDI host: it listens, it looks at one message type, and
 * everything else is skipped in place.
 *
 * Why there is no running-status state machine
 * --------------------------------------------
 * The reference arduino sketch (docs/ref/MoePCB/examples/KNMK-0002A_Cirduino_
 * MIDI_Twinkle) receives through the MIDIUSB library, which has to unpick
 * serial MIDI: status bytes latch, data bytes stream, and a Note On can be
 * split across reads. None of that exists on the USB transport. MIDI 1.0
 * (section 4) defines a fixed 4-byte event packet -- byte 0 is
 * CodeIndexNumber | CableNumber, bytes 1..3 are the MIDI message padded with
 * zeroes -- so every packet is self-describing and self-aligned. One packet,
 * decode, done. The only thing the size matters for is that a single 64-byte
 * bulk transfer carries up to 16 packets and the driver hands us the whole
 * transfer at once, so the loop below walks it in steps of four and a partial
 * tail is refused rather than guessed at.
 *
 * Why the ISR only queues
 * -----------------------
 * LED_Animation_NoteOn() eventually reaches WS2812_Show(), which is a
 * bit-banged frame: ~30 us per LED with interrupts effectively unserviced.
 * Running that inside USBFS_IRQHandler would stall the endpoint mid-packet and
 * lose the transfer that carried the note. So the interrupt copies compact
 * events into a ring and the main loop does the rest -- the same split
 * usb_cdc_acm.c and usb_dap_v2.c use.
 *
 * What is dropped, on purpose
 * ---------------------------
 * Note Off (CIN 0x08) and Note On with velocity 0 both mean "the note stopped",
 * and this device has no note lifetime to end: the flash is a one-shot that
 * decays on its own. Control Change, Program Change, Pitch Bend, Channel
 * Pressure and all four SysEx CINs are skipped without being parsed. In
 * particular a 3-byte SysEx continuation (CIN 0x04) is *not* a message boundary
 * problem here -- each packet already knows its own length, which is exactly
 * the case serial MIDI gets wrong.
 */
/* Two builds carry this file: the single-personality MIDI image
 * (REIMU_MIDI_MODE) and the dual image (REIMU_DUAL_TRANSPORT), where MIDI is one
 * of two personalities the run time can present. Both need REIMU_DAP_V2 as well,
 * because that macro is what wires EP3/EP4 in the driver -- it is not a statement
 * about which interface exists, despite the name. Any other image that linked
 * this file would have no endpoint to receive on, so they compile to nothing. */
#if (defined(REIMU_MIDI_MODE) || defined(REIMU_DUAL_TRANSPORT)) && defined(REIMU_DAP_V2)

#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_midi.h"
#include "led_animation.h"
#include <string.h>

/* Ring depth in events. A chord spread over a few packets plus a sequencer's
 * burst has to survive one 10 ms animation frame; 32 events is two full-speed
 * bulk transfers' worth (16 packets each), which is the most the endpoint can
 * present between two service calls anyway. Costs 128 bytes of RAM and nothing
 * per event but a copy. */
#define USB_MIDI_RING_SIZE  32U
#define USB_MIDI_RING_MASK  (USB_MIDI_RING_SIZE - 1U)

#define MIDI_BARRIER()  __asm volatile ("" ::: "memory")

/* Compacted event, one per accepted Note On. The channel and velocity are kept
 * because they cost nothing and make the ring readable in a debugger; only the
 * note is used today (the reference lights the same kind of flash for every
 * note). */
typedef struct
{
    uint8_t note;
    uint8_t velocity;
    uint8_t channel;
    uint8_t pad;      /* keeps the slot 4 bytes, so head/tail indexing stays cheap */
} usb_midi_event_t;

/* Written only by USB_MIDI_OnEp3Out (USB interrupt), read only by
 * USB_MIDI_Service (main loop). Single producer / single consumer, so the head
 * and tail indices alone are the arbitration. */
static usb_midi_event_t  midi_ring[USB_MIDI_RING_SIZE];
static volatile uint8_t  midi_head;
static volatile uint8_t  midi_tail;

static volatile uint32_t midi_dropped;
static volatile uint32_t midi_note_on;

/* Same generation/reset split as the other transports in this driver: the
 * interrupt is not allowed to move the tail, and the main loop has to be able
 * to notice a bus reset without racing the producer. */
static volatile uint32_t midi_generation;
static volatile uint8_t  midi_reset_pending;

/* ---- event packet decoding ---------------------------------------------- */

/* Returns 1 and fills *event when this 4-byte packet is a Note On with a
 * non-zero velocity, 0 for anything else. Kept as a pure function of the four
 * bytes so the decision is one place and can be read without following the
 * ring. */
static uint8_t midi_decode(const uint8_t *packet, usb_midi_event_t *event)
{
    /* The reference checks the header byte for 0x09 exactly, which is what a
     * host sends for cable 0. Comparing the whole byte rather than masking the
     * cable number is deliberate: a packet on cable 1..15 would be a second
     * MIDI port, and this device declares exactly one embedded jack. Decoding
     * it as if it were cable 0 would be inventing a port the descriptor never
     * described. */
    if (packet[0] != USB_MIDI_CIN_NOTE_ON)
    {
        return 0U;
    }
    /* The CIN says "3-byte channel message"; a status byte of 0x90 in the data
     * is what makes it a Note On specifically. Both are checked because a host
     * that packs a Note Off into a CIN 0x09 packet (some do, during a note-off
     * race) must not light anything. */
    if ((packet[1] & USB_MIDI_STATUS_TYPE_MASK) != USB_MIDI_STATUS_NOTE_ON)
    {
        return 0U;
    }
    /* Velocity 0 is the other spelling of Note Off (MIDI 1.0, and the
     * reference's own "rx.byte3 != 0" guard). */
    if (packet[3] == 0U)
    {
        return 0U;
    }

    event->note     = (uint8_t)(packet[2] & 0x7FU);
    event->velocity = (uint8_t)(packet[3] & 0x7FU);
    event->channel  = (uint8_t)(packet[1] & 0x0FU);
    event->pad      = 0U;
    return 1U;
}

/* ---- EP3 OUT: queue one transfer, called from the USB ISR ---------------- */

void USB_MIDI_OnEp3Out(const uint8_t *buf, uint16_t len)
{
    uint16_t offset;

    if (midi_reset_pending)
    {
        /* A bus reset is being handled by the main loop. Packets from the old
         * session must not be replayed into the new one -- a note that arrived
         * before the reset would flash the strip for no visible reason. */
        return;
    }

    /* A bulk transfer on this interface is a whole number of 4-byte packets
     * (the endpoint's own max packet size is 64, which is 16 of them), so a
     * length that is not a multiple of four means the host or the driver
     * disagreed about the framing. Refuse the tail instead of shifting the
     * packet boundaries: guessing there would turn every later packet in the
     * session into garbage. */
    for (offset = 0U; (uint16_t)(offset + USB_MIDI_PACKET_SIZE) <= len;
         offset = (uint16_t)(offset + USB_MIDI_PACKET_SIZE))
    {
        usb_midi_event_t event;
        uint8_t          head;
        uint8_t          next;

        if (midi_decode(&buf[offset], &event) == 0U)
        {
            continue;
        }

        head = midi_head;
        next = (uint8_t)((head + 1U) & USB_MIDI_RING_MASK);
        if (next == midi_tail)
        {
            /* Full. Keep the oldest notes -- they are the ones the user has
             * already heard the start of -- and count the rest. Dropping beats
             * blocking: this runs in the interrupt that also serves DAP and the
             * serial port. */
            midi_dropped++;
            continue;
        }
        midi_ring[head] = event;
        MIDI_BARRIER();
        midi_head = next;
    }
}

void USB_MIDI_OnBusReset(void)
{
    /* Scalars only, like every other hook in this driver. */
    midi_generation++;
    midi_reset_pending = 1U;
}

/* ---- main-loop side ----------------------------------------------------- */

void USB_MIDI_Init(void)
{
    uint32_t reset_generation = midi_generation;

    midi_head = 0U;
    midi_tail = 0U;
    midi_dropped = 0U;
    midi_note_on = 0U;

    if (reset_generation == midi_generation)
    {
        midi_reset_pending = 0U;
    }
}

/* One note per main-loop pass. A 100 Hz frame burns its budget in
 * LED_Animation_Service(), so draining the whole ring in one pass would only
 * let the first note of a chord reach the strip before the next frame -- the
 * rest would arrive either way. One per pass spreads them over consecutive
 * passes instead, which is what makes a chord read as six LEDs lighting in
 * turn rather than one LED flickering between six colours in a single frame. */
void USB_MIDI_Service(void)
{
    usb_midi_event_t event;
    uint8_t          tail;
    uint32_t         reset_generation;

    if (midi_reset_pending)
    {
        reset_generation = midi_generation;

        /* OnEp3Out refuses new packets while this flag is set, so moving the
         * tail onto the head cannot race the producer. The slots themselves do
         * not need wiping: head == tail is what makes them unreachable. */
        midi_tail = midi_head;

        if (reset_generation == midi_generation)
        {
            midi_reset_pending = 0U;
        }
        return;
    }

    tail = midi_tail;
    if (tail == midi_head)
    {
        return; /* idle: the common case, and it costs two loads */
    }
    MIDI_BARRIER();
    event = midi_ring[tail];
    MIDI_BARRIER();
    midi_tail = (uint8_t)((tail + 1U) & USB_MIDI_RING_MASK);

    midi_note_on++;
    LED_Animation_NoteOn(event.note);
}

uint32_t USB_MIDI_GetDroppedEvents(void)
{
    return midi_dropped;
}

uint32_t USB_MIDI_GetNoteOnCount(void)
{
    return midi_note_on;
}

#endif /* (REIMU_MIDI_MODE || REIMU_DUAL_TRANSPORT) && REIMU_DAP_V2 */
