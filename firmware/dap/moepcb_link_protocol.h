#ifndef MOEPCB_LINK_PROTOCOL_H
#define MOEPCB_LINK_PROTOCOL_H

#include <stdint.h>

#define MOEPCB_LINK_VERSION       0x01U
#define MOEPCB_LINK_MAX_PAYLOAD   192U
#define MOEPCB_LINK_MAX_FRAME     202U
#define MOEPCB_LINK_SOF_0         0x4DU
#define MOEPCB_LINK_SOF_1         0x50U

/* Set on the first frame after a new BLE connection. */
#define MOEPCB_LINK_FLAG_CONNECTION_RESET 0x80U
#define MOEPCB_LINK_SEQ_RESET             MOEPCB_LINK_FLAG_CONNECTION_RESET

typedef struct {
    uint8_t version;
    uint8_t type;
    uint8_t flags;
    uint8_t seq;
    uint16_t payload_len;
    uint8_t payload[MOEPCB_LINK_MAX_PAYLOAD];
} moepcb_link_frame_t;

typedef struct {
    uint8_t state;
    uint8_t version;
    uint8_t type;
    uint8_t flags;
    uint8_t seq;
    uint16_t payload_len;
    uint16_t payload_pos;
    uint16_t crc;
    uint16_t received_crc;
    uint16_t raw_len;
    uint16_t expected_len;
    uint16_t replay_len;
    uint16_t replay_pos;
    uint8_t payload[MOEPCB_LINK_MAX_PAYLOAD];
    uint8_t raw[MOEPCB_LINK_MAX_FRAME];
    uint8_t replay[MOEPCB_LINK_MAX_FRAME];
    uint32_t invalid_length_count;
    uint32_t invalid_version_count;
    uint32_t crc_error_count;
} moepcb_link_parser_t;

typedef struct {
    uint8_t initialized;
    uint8_t last_seq;
    uint32_t connection_generation;
} moepcb_link_seq_state_t;

enum {
    MOEPCB_LINK_SEQUENCE_STALE = -1,
    MOEPCB_LINK_SEQUENCE_DUPLICATE = 0,
    MOEPCB_LINK_SEQUENCE_NEW = 1,
};

#define MOEPCB_LINK_SEQ_STALE       MOEPCB_LINK_SEQUENCE_STALE
#define MOEPCB_LINK_SEQ_DUPLICATE   MOEPCB_LINK_SEQUENCE_DUPLICATE
#define MOEPCB_LINK_SEQ_NEW         MOEPCB_LINK_SEQUENCE_NEW

uint16_t MoEPCB_LinkCrc16(const uint8_t *data, uint16_t len);
int MoEPCB_LinkEncode(const moepcb_link_frame_t *frame,
                      uint8_t *out,
                      uint16_t out_cap,
                      uint16_t *out_len);
void MoEPCB_LinkParserInit(moepcb_link_parser_t *parser);

/* Legacy single-frame feed. */
int MoEPCB_LinkParserFeed(moepcb_link_parser_t *parser,
                          const uint8_t *data,
                          uint16_t len,
                          moepcb_link_frame_t *out);

/*
 * Feed a byte stream and report caller-owned bytes consumed. A return value
 * of 1 produces exactly one frame; callers repeat with data + consumed to
 * drain additional frames from one input buffer. Bytes replayed internally
 * after resynchronization do not count toward consumed.
 */
int MoEPCB_LinkParserFeedConsumed(moepcb_link_parser_t *parser,
                                  const uint8_t *data,
                                  uint16_t len,
                                  moepcb_link_frame_t *out,
                                  uint16_t *consumed);

void MoEPCB_LinkSequenceInit(moepcb_link_seq_state_t *state);
void MoEPCB_LinkSequenceReset(moepcb_link_seq_state_t *state);
int MoEPCB_LinkAcceptSequence(moepcb_link_seq_state_t *state,
                              uint8_t seq,
                              uint8_t flags);

#endif
