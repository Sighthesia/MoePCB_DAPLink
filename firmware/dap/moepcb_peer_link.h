#ifndef MOEPCB_PEER_LINK_H
#define MOEPCB_PEER_LINK_H

#include <stdint.h>

/*
 * Board-to-board interaction built on top of the project-owned wireless link
 * (moepcb_wireless_link.c).  This is the application half: it registers the
 * frame handler, opens the conversation when a usable NUS link exists, keeps
 * it alive with heartbeats, and turns the peer's WINK command into a visible
 * strip event.
 *
 * Conversation:
 *   link ready  -> COMMAND HELLO (with response)
 *   HELLO reply -> ACTIVE; both sides now know a real peer answered
 *   every 2 s   -> EVENT HEARTBEAT (one-way, no response slot used)
 *   head touch  -> COMMAND WINK (with response); the peer pulses its strip
 *
 * A phone or any other NUS client answers neither HELLO nor HEARTBEAT, so the
 * board counts three unanswered HELLO attempts and then stays quiet on that
 * link instead of streaming frames at a host that never asked for them.
 *
 * The command/response handlers only set flags and counters: they run inside
 * WirelessLinkService, in the cooperative main loop, and must stay
 * non-blocking.  The LED calls happen in MoEPCB_PeerLinkService, one function
 * below the link service, which is the same context but outside the transport
 * drain/callback path.
 */

#define MOEPCB_PEER_LINK_DIAG_COUNT 19U

#define MOEPCB_PEER_SYNC_OFF       0U
#define MOEPCB_PEER_SYNC_PROBING   1U
#define MOEPCB_PEER_SYNC_SETTING   2U
#define MOEPCB_PEER_SYNC_ACTIVE    3U
#define MOEPCB_PEER_SYNC_ERROR     4U

/*
 * Register the frame handlers and clear the conversation state.  Call after
 * MoEPCB_WirelessLinkInit(), which installs the default PING handler; this
 * replaces it with one that also answers PING.
 */
void MoEPCB_PeerLinkInit(void);

/* Cooperative main loop: link-ready edge, HELLO/heartbeat pacing, head-touch
 * WINK, and the deferred LED feedback.  Never blocks. */
void MoEPCB_PeerLinkService(void);

/* Ask the service to send one WINK on the next pass.  Used by the DAP vendor
 * command 0x1F so the interaction can be exercised without touching a pad. */
void MoEPCB_PeerLinkRequestWink(void);

/* One word of the readout; out-of-range indexes return 0. */
uint32_t MoEPCB_PeerLinkDiag(uint8_t index);

#endif /* MOEPCB_PEER_LINK_H */
