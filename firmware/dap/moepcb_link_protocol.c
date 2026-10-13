#include "moepcb_link_protocol.h"

#define LINK_STATE_SEARCH_SOF 0U
#define LINK_STATE_HAVE_SOF   1U
#define LINK_STATE_BODY       2U
#define LINK_NO_INDEX         0xFFFFU

static uint16_t crc16_update(uint16_t crc, uint8_t byte)
{
    uint8_t bit;

    crc ^= (uint16_t)byte << 8;
    for (bit = 0U; bit < 8U; ++bit)
    {
        if ((crc & 0x8000U) != 0U)
        {
            crc = (uint16_t)((crc << 1) ^ 0x1021U);
        }
        else
        {
            crc = (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void move_bytes(uint8_t *dst,
                       uint16_t dst_offset,
                       const uint8_t *src,
                       uint16_t src_offset,
                       uint16_t len)
{
    uint16_t index;

    if (len == 0U || (dst == src && dst_offset == src_offset))
    {
        return;
    }
    if (dst == src && dst_offset > src_offset)
    {
        index = len;
        while (index != 0U)
        {
            --index;
            dst[dst_offset + index] = src[src_offset + index];
        }
        return;
    }
    for (index = 0U; index < len; ++index)
    {
        dst[dst_offset + index] = src[src_offset + index];
    }
}

static uint16_t find_sof(const uint8_t *data,
                         uint16_t len,
                         uint16_t start)
{
    uint16_t index;

    if (data == 0 || len < 2U || start >= (uint16_t)(len - 1U))
    {
        return LINK_NO_INDEX;
    }
    for (index = start; index < (uint16_t)(len - 1U); ++index)
    {
        if (data[index] == MOEPCB_LINK_SOF_0 &&
            data[index + 1U] == MOEPCB_LINK_SOF_1)
        {
            return index;
        }
    }
    return LINK_NO_INDEX;
}

static void parser_clear_candidate(moepcb_link_parser_t *parser)
{
    parser->state = LINK_STATE_SEARCH_SOF;
    parser->raw_len = 0U;
    parser->expected_len = 0U;
    parser->payload_len = 0U;
    parser->payload_pos = 0U;
    parser->crc = 0xFFFFU;
    parser->received_crc = 0U;
}

static void parser_start_sof(moepcb_link_parser_t *parser)
{
    parser->raw[0] = MOEPCB_LINK_SOF_0;
    parser->raw_len = 1U;
    parser->expected_len = 0U;
    parser->state = LINK_STATE_HAVE_SOF;
}

static void parser_compact_replay(moepcb_link_parser_t *parser)
{
    uint16_t remaining;

    if (parser->replay_pos >= parser->replay_len)
    {
        parser->replay_pos = 0U;
        parser->replay_len = 0U;
        return;
    }
    remaining = (uint16_t)(parser->replay_len - parser->replay_pos);
    move_bytes(parser->replay, 0U, parser->replay,
               parser->replay_pos, remaining);
    parser->replay_pos = 0U;
    parser->replay_len = remaining;
}

static void parser_schedule_resync(moepcb_link_parser_t *parser)
{
    uint16_t start = find_sof(parser->raw, parser->raw_len, 1U);
    uint16_t suffix_len = 0U;
    uint16_t tail_len = 0U;

    if (parser->replay_pos < parser->replay_len)
    {
        tail_len = (uint16_t)(parser->replay_len - parser->replay_pos);
    }

    if (start != LINK_NO_INDEX)
    {
        suffix_len = (uint16_t)(parser->raw_len - start);
        /* Replay is bounded to one maximum frame. A candidate started before
         * any replay tail, so suffix_len + tail_len remains bounded. */
        if ((uint32_t)suffix_len + (uint32_t)tail_len <=
            (uint32_t)MOEPCB_LINK_MAX_FRAME)
        {
            move_bytes(parser->replay,
                       suffix_len,
                       parser->replay,
                       parser->replay_pos,
                       tail_len);
            move_bytes(parser->replay, 0U,
                       parser->raw, start, suffix_len);
            parser->replay_len = (uint16_t)(suffix_len + tail_len);
            parser->replay_pos = 0U;
        }
        else
        {
            parser->replay_pos = 0U;
            parser->replay_len = 0U;
        }
        parser_clear_candidate(parser);
        return;
    }

    if (parser->raw_len != 0U &&
        parser->raw[parser->raw_len - 1U] == MOEPCB_LINK_SOF_0)
    {
        /* Put the trailing prefix before any unconsumed replay tail. */
        if ((uint32_t)1U + (uint32_t)tail_len >
            (uint32_t)MOEPCB_LINK_MAX_FRAME)
        {
            parser->replay_pos = 0U;
            parser->replay_len = 0U;
            parser_clear_candidate(parser);
            return;
        }
        move_bytes(parser->replay, 1U,
                   parser->replay, parser->replay_pos, tail_len);
        parser->replay[0] = MOEPCB_LINK_SOF_0;
        parser->replay_pos = 0U;
        parser->replay_len = (uint16_t)(1U + tail_len);
    }
    else
    {
        parser_compact_replay(parser);
    }
    parser_clear_candidate(parser);
}

static int parser_emit(moepcb_link_parser_t *parser,
                       moepcb_link_frame_t *out)
{
    uint16_t body_len = (uint16_t)(6U + parser->payload_len);
    uint16_t payload_index;

    parser->received_crc = (uint16_t)parser->raw[parser->expected_len - 2U];
    parser->received_crc |=
        (uint16_t)parser->raw[parser->expected_len - 1U] << 8;
    parser->crc = MoEPCB_LinkCrc16(&parser->raw[2], body_len);
    if (parser->crc != parser->received_crc)
    {
        parser->crc_error_count++;
        return -1;
    }

    out->version = parser->raw[2];
    out->type = parser->raw[3];
    out->flags = parser->raw[4];
    out->seq = parser->raw[5];
    out->payload_len = parser->payload_len;
    for (payload_index = 0U; payload_index < parser->payload_len;
         ++payload_index)
    {
        out->payload[payload_index] = parser->raw[8U + payload_index];
    }
    return 1;
}

static int parser_process_byte(moepcb_link_parser_t *parser,
                               uint8_t byte,
                               moepcb_link_frame_t *out)
{
    int result;

    if (parser->state == LINK_STATE_SEARCH_SOF)
    {
        if (byte == MOEPCB_LINK_SOF_0)
        {
            parser_start_sof(parser);
        }
        return 0;
    }

    if (parser->state == LINK_STATE_HAVE_SOF)
    {
        if (byte == MOEPCB_LINK_SOF_1)
        {
            parser->raw[parser->raw_len++] = byte;
            parser->state = LINK_STATE_BODY;
        }
        else if (byte == MOEPCB_LINK_SOF_0)
        {
            parser_start_sof(parser);
        }
        else
        {
            parser_clear_candidate(parser);
        }
        return 0;
    }

    if (parser->raw_len >= MOEPCB_LINK_MAX_FRAME)
    {
        parser_clear_candidate(parser);
        return 0;
    }
    parser->raw[parser->raw_len++] = byte;

    if (parser->raw_len == 3U && byte != MOEPCB_LINK_VERSION)
    {
        parser->invalid_version_count++;
        parser_schedule_resync(parser);
        return 0;
    }

    if (parser->raw_len == 8U)
    {
        parser->payload_len = (uint16_t)parser->raw[6];
        parser->payload_len |= (uint16_t)parser->raw[7] << 8;
        if (parser->payload_len > MOEPCB_LINK_MAX_PAYLOAD)
        {
            parser->invalid_length_count++;
            parser_schedule_resync(parser);
        }
        else
        {
            parser->expected_len =
                (uint16_t)(10U + parser->payload_len);
        }
        return 0;
    }

    if (parser->expected_len != 0U &&
        parser->raw_len == parser->expected_len)
    {
        result = parser_emit(parser, out);
        if (result > 0)
        {
            parser_clear_candidate(parser);
            return 1;
        }
        parser_schedule_resync(parser);
    }
    return 0;
}

uint16_t MoEPCB_LinkCrc16(const uint8_t *data, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint16_t index;

    if (data == 0 && len != 0U)
    {
        return 0U;
    }
    for (index = 0U; index < len; ++index)
    {
        crc = crc16_update(crc, data[index]);
    }
    return crc;
}

int MoEPCB_LinkEncode(const moepcb_link_frame_t *frame,
                      uint8_t *out,
                      uint16_t out_cap,
                      uint16_t *out_len)
{
    uint16_t body_len;
    uint16_t frame_len;
    uint16_t crc;
    uint16_t index;

    if (frame == 0 || out == 0 || out_len == 0)
    {
        return -1;
    }
    if (frame->version != MOEPCB_LINK_VERSION)
    {
        return -2;
    }
    if (frame->payload_len > MOEPCB_LINK_MAX_PAYLOAD)
    {
        return -3;
    }
    body_len = (uint16_t)(6U + frame->payload_len);
    frame_len = (uint16_t)(body_len + 4U);
    if (out_cap < frame_len)
    {
        return -4;
    }

    out[0] = MOEPCB_LINK_SOF_0;
    out[1] = MOEPCB_LINK_SOF_1;
    out[2] = frame->version;
    out[3] = frame->type;
    out[4] = frame->flags;
    out[5] = frame->seq;
    out[6] = (uint8_t)(frame->payload_len & 0xFFU);
    out[7] = (uint8_t)(frame->payload_len >> 8);
    for (index = 0U; index < frame->payload_len; ++index)
    {
        out[8U + index] = frame->payload[index];
    }
    crc = MoEPCB_LinkCrc16(&out[2], body_len);
    out[8U + frame->payload_len] = (uint8_t)(crc & 0xFFU);
    out[9U + frame->payload_len] = (uint8_t)(crc >> 8);
    *out_len = frame_len;
    return 0;
}

void MoEPCB_LinkParserInit(moepcb_link_parser_t *parser)
{
    if (parser == 0)
    {
        return;
    }
    parser->invalid_length_count = 0U;
    parser->invalid_version_count = 0U;
    parser->crc_error_count = 0U;
    parser->replay_len = 0U;
    parser->replay_pos = 0U;
    parser_clear_candidate(parser);
}

int MoEPCB_LinkParserFeedConsumed(moepcb_link_parser_t *parser,
                                  const uint8_t *data,
                                  uint16_t len,
                                  moepcb_link_frame_t *out,
                                  uint16_t *consumed)
{
    uint16_t input_pos = 0U;

    if (parser == 0 || out == 0 || consumed == 0 ||
        (data == 0 && len != 0U))
    {
        return -1;
    }

    while (parser->replay_pos < parser->replay_len || input_pos < len)
    {
        uint8_t byte;

        if (parser->replay_pos < parser->replay_len)
        {
            byte = parser->replay[parser->replay_pos++];
        }
        else
        {
            byte = data[input_pos++];
        }
        if (parser_process_byte(parser, byte, out) != 0)
        {
            *consumed = input_pos;
            return 1;
        }
    }

    parser_compact_replay(parser);
    *consumed = input_pos;
    return 0;
}

int MoEPCB_LinkParserFeed(moepcb_link_parser_t *parser,
                          const uint8_t *data,
                          uint16_t len,
                          moepcb_link_frame_t *out)
{
    uint16_t consumed;

    return MoEPCB_LinkParserFeedConsumed(parser, data, len, out, &consumed);
}

void MoEPCB_LinkSequenceInit(moepcb_link_seq_state_t *state)
{
    if (state == 0)
    {
        return;
    }
    state->initialized = 0U;
    state->last_seq = 0U;
    state->connection_generation = 0U;
}

void MoEPCB_LinkSequenceReset(moepcb_link_seq_state_t *state)
{
    if (state == 0)
    {
        return;
    }
    state->initialized = 0U;
    state->last_seq = 0U;
    state->connection_generation++;
}

int MoEPCB_LinkAcceptSequence(moepcb_link_seq_state_t *state,
                              uint8_t seq,
                              uint8_t flags)
{
    uint8_t delta;

    if (state == 0)
    {
        return MOEPCB_LINK_SEQUENCE_STALE;
    }
    /* A new flagged sequence starts the generation. A retransmitted flagged
     * first frame keeps the same sequence and remains a duplicate. */
    if ((flags & MOEPCB_LINK_FLAG_CONNECTION_RESET) != 0U &&
        (state->initialized == 0U || seq != state->last_seq))
    {
        MoEPCB_LinkSequenceReset(state);
    }
    if (state->initialized == 0U)
    {
        state->last_seq = seq;
        state->initialized = 1U;
        return MOEPCB_LINK_SEQUENCE_NEW;
    }
    delta = (uint8_t)(seq - state->last_seq);
    if (delta == 0U)
    {
        return MOEPCB_LINK_SEQUENCE_DUPLICATE;
    }
    /* Exact half-range (0x80) is stale; 1..0x7F are forward. */
    if (delta < 0x80U)
    {
        state->last_seq = seq;
        return MOEPCB_LINK_SEQUENCE_NEW;
    }
    return MOEPCB_LINK_SEQUENCE_STALE;
}
