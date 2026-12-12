#ifndef MOEPCB_WIRELESS_LINK_H
#define MOEPCB_WIRELESS_LINK_H

/*
 * Project-owned MoEPCB wireless link: frame queues, consumed-count parser
 * integration, and stop-and-wait request/response over the BLE UART
 * transport (Tasks 2/4/5 boundaries).  No WCH symbols are referenced;
 * host-compilable (stdint only).
 *
 * Role model: the single RX consumer of the shared transport is this
 * module's fragment entry (drained by WirelessLinkService).  The Central
 * RX callback (MoEPCB_BleCentralSetRxCallback) must stay detached in link
 * builds so CentralService's budgeted drain stays a no-op and frames are
 * never split between two consumers.  In CENTRAL builds a frame is sent
 * only after MoEPCB_BleCentralConnected() (READY: discovery complete),
 * not merely on transport link-up.
 *
 * BLE-context discipline (brief Step 5): the fragment entry and the
 * command/response handlers below run in the cooperative main loop
 * (inside WirelessLinkService via the transport DrainRx walk), never in
 * IRQ or WCH stack-callback context.  Even so they must stay
 * non-blocking and must never invoke the existing service paths:
 * blocking delays, the WS2812 strip sender, USB endpoint uploads, the
 * DAP core, or ADC conversions.  The Makefile `check-ble-link` target
 * greps these sources for those call sites.  The future WCH ISR/GATT
 * binding must only enqueue transport bytes, never call into this
 * module directly.
 *
 * Link TX streaming: one encoded frame may need more ATT chunks than the
 * transport queue holds (202-byte frame at the default 20-byte limit is
 * 11 chunks against a depth-4 queue), so the head frame streams across
 * Service passes using the free-slot allowance.  Only bytes that fit are
 * handed to the transport, so a frame is never truncated on the air.
 *
 * Sequence model: outgoing frames take g_next_seq++ (first frame of a
 * new generation carries the 0x80 connection-reset flag); retransmission
 * of a pending request requeues the identical bytes, keeping the
 * original sequence.  Incoming request/event types pass through the
 * Task 2 sequence window; response types match the pending request by
 * sequence without touching that window.
 */

#include <stdint.h>

#include "moepcb_ble_config.h"
#include "moepcb_link_protocol.h"

/* Project-owned frame types (design section 4 TYPE field). */
#define MOEPCB_LINK_TYPE_PING             0x01U /* idempotent request */
#define MOEPCB_LINK_TYPE_PONG             0x02U /* response to PING */
#define MOEPCB_LINK_TYPE_COMMAND          0x10U /* non-idempotent request */
#define MOEPCB_LINK_TYPE_COMMAND_RESPONSE 0x11U /* response to COMMAND */
#define MOEPCB_LINK_TYPE_EVENT            0x20U /* one-way, no response */
#define MOEPCB_LINK_TYPE_ERROR            0x7FU /* error/duplicate status */

/* Project-owned flag bits (0x80 is the Task 2 connection-reset flag). */
#define MOEPCB_LINK_FLAG_RESPONSE_REQUESTED 0x01U /* request expects a reply */
#define MOEPCB_LINK_FLAG_ERROR              0x02U /* frame is an error reply */
#define MOEPCB_LINK_FLAG_DUPLICATE          0x04U /* duplicate-status reply */

/* Payload of an ERROR frame: status byte, offending type, offending seq. */
#define MOEPCB_LINK_ERROR_UNKNOWN_TYPE 0x01U
#define MOEPCB_LINK_ERROR_DUPLICATE    0x02U

/* Send result codes (mirror the transport contract). */
#define MOEPCB_WIRELESS_LINK_OK      0
#define MOEPCB_WIRELESS_LINK_BUSY    1
#define MOEPCB_WIRELESS_LINK_ERR_ARG (-1)
#define MOEPCB_WIRELESS_LINK_BLOCKED (-2)

/*
 * Command handler: invoked in Service context for each NEW request/event
 * frame with a known type.  Unknown types never reach it (they get an
 * error response).  Return 0 and fill *resp_type_out + resp_payload /
 * *resp_len (in: capacity, out: length) to send a response reusing the
 * request sequence; return 1 when handled with no response (EVENT);
 * return <0 to decline, which sends an unknown-type error.  Must be
 * non-blocking: no delays, strip/USB/DAP/ADC calls (see note above).
 */
/*
 * Optional wall-clock source for the request timeout.  Without it the link
 * counts Service passes (the host-test fallback); the runtime installs
 * LED_Animation_Millis so a timeout is a duration, not a loop rate.
 */
typedef uint32_t (*moepcb_link_time_ms_t)(void);

void MoEPCB_WirelessLinkSetTimeSource(moepcb_link_time_ms_t source);

typedef int (*moepcb_link_command_handler_t)(uint8_t type,
                                             const uint8_t *req_payload,
                                             uint16_t req_len,
                                             uint8_t *resp_type_out,
                                             uint8_t *resp_payload,
                                             uint16_t *resp_len);

/*
 * Response handler: invoked in Service context when a response frame
 * matches the outstanding request sequence.  Must be non-blocking
 * (same constraints as the command handler).
 */
typedef void (*moepcb_link_response_handler_t)(uint8_t type, uint8_t seq,
                                               const uint8_t *payload,
                                               uint16_t len);

typedef struct {
    uint32_t rx_frames;
    uint32_t rx_dropped;      /* newest-frame drops on link RX overflow */
    uint32_t tx_frames;       /* frames fully handed to the transport */
    uint32_t tx_dropped;      /* newest-frame drops on link TX overflow */
    uint32_t tx_retries;      /* pending-request retransmissions */
    uint32_t tx_timeouts;     /* pending requests exhausted, no reply */
    uint32_t responses;       /* replies matched to the pending request */
    uint32_t duplicates;      /* duplicate/stale arrivals dropped or nacked */
    uint32_t unknown_types;   /* error replies sent for unknown types */
    uint32_t parser_length_errors;
    uint32_t parser_version_errors;
    uint32_t parser_crc_errors;
} moepcb_link_stats_t;

/* Reset all link state (queues, parser, sequence window, pending). */
int MoEPCB_WirelessLinkInit(void);

/*
 * Cooperative service: connection-edge handling, at most budget
 * transport RX chunks drained through the parser, at most budget queued
 * frames dispatched, bounded head-frame TX streaming, and one
 * pending-request timeout tick.  Never blocks.
 */
void MoEPCB_WirelessLinkService(uint16_t budget);

/*
 * Queue one frame with a fresh sequence (first frame of a new
 * generation carries the connection-reset flag).  Flags may carry
 * RESPONSE_REQUESTED for PING/COMMAND; at most one such request may be
 * outstanding (further ones return BUSY until the reply arrives or the
 * pending request times out).  Returns OK when queued, BUSY when the
 * link TX queue is full (newest dropped, counted), ERR_ARG on bad
 * arguments, BLOCKED when no usable link is up (nothing queued).
 * seq_out (optional) receives the assigned sequence.
 */
int MoEPCB_WirelessLinkSend(uint8_t type, uint8_t flags,
                            const uint8_t *payload, uint16_t len,
                            uint8_t *seq_out);

/* Fill *out with a snapshot of the counters.  Returns 0, or 1 on NULL. */
uint32_t MoEPCB_WirelessLinkStats(moepcb_link_stats_t *out);

/* Diagnostic readout for the USB vendor command; see the implementation for
 * the index map.  Returns 0 for unknown indexes. */
uint32_t MoEPCB_WirelessLinkDiag(uint8_t index);

/* Handler registration (NULL detaches).  Default command handler answers
 * PING with a PONG echo and declines everything else. */
void MoEPCB_WirelessLinkSetCommandHandler(moepcb_link_command_handler_t h);
void MoEPCB_WirelessLinkSetResponseHandler(moepcb_link_response_handler_t h);

/* Test seam: force the connection-edge reset path on the next Service. */
void MoEPCB_WirelessLinkTestSimulateReconnect(void);

#endif /* MOEPCB_WIRELESS_LINK_H */
