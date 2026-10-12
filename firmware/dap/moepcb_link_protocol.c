#include "moepcb_link_protocol.h"

#define LINK_STATE_SEARCH_SOF    0U
#define LINK_STATE_HAVE_SOF       1U
#define LINK_STATE_VERSION        2U
#define LINK_STATE_TYPE           3U
#define LINK_STATE_FLAGS          4U
#define LINK_STATE_SEQ            5U
#define LINK_STATE_LEN_LO         6U
#define LINK_STATE_LEN_HI         7U
#define LINK_STATE_PAYLOAD        8U
#define LINK_STATE_CRC_LO         9U
#define LINK_STATE_CRC_HI         10U

static void parser_reset(moepcb_link_parser_t *parser)
{
    parser->state = LINK_STATE_SEARCH_SOF;
    parser->payload_len = 0U;
    parser->payload_pos = 0U;
    parser->crc = 0xFFFFU;
    parser->received_crc = 0U;
}

static void parser_restart_for_byte(moepcb_link_parser_t *parser,
                                    uint8_t byte)
{
    parser_reset(parser);
    if (byte == MOEPCB_LINK_SOF_0)
    {
        parser->state = LINK_STATE_HAVE_SOF;
    }
}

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

static void parser_crc_byte(moepcb_link_parser_t *parser, uint8_t byte)
{
    parser->crc = crc16_update(parser->crc, byte);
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
    {
        uint16_t index;
        for (index = 0U; index < frame->payload_len; ++index)
        {
            out[8U + index] = frame->payload[index];
        }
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
    parser_reset(parser);
}

int MoEPCB_LinkParserFeed(moepcb_link_parser_t *parser,
                          const uint8_t *data,
                          uint16_t len,
                          moepcb_link_frame_t *out)
{
    uint16_t index;

    if (parser == 0 || data == 0 || out == 0)
    {
        return -1;
    }

    for (index = 0U; index < len; ++index)
    {
        uint8_t byte = data[index];
        switch (parser->state)
        {
            case LINK_STATE_SEARCH_SOF:
                if (byte == MOEPCB_LINK_SOF_0)
                {
                    parser->state = LINK_STATE_HAVE_SOF;
                }
                break;
            case LINK_STATE_HAVE_SOF:
                if (byte == MOEPCB_LINK_SOF_1)
                {
                    parser->state = LINK_STATE_VERSION;
                    parser->crc = 0xFFFFU;
                }
                else if (byte != MOEPCB_LINK_SOF_0)
                {
                    parser->state = LINK_STATE_SEARCH_SOF;
                }
                break;
            case LINK_STATE_VERSION:
                if (byte != MOEPCB_LINK_VERSION)
                {
                    parser->invalid_version_count++;
                    parser_restart_for_byte(parser, byte);
                }
                else
                {
                    parser->version = byte;
                    parser_crc_byte(parser, byte);
                    parser->state = LINK_STATE_TYPE;
                }
                break;
            case LINK_STATE_TYPE:
                parser->type = byte;
                parser_crc_byte(parser, byte);
                parser->state = LINK_STATE_FLAGS;
                break;
            case LINK_STATE_FLAGS:
                parser->flags = byte;
                parser_crc_byte(parser, byte);
                parser->state = LINK_STATE_SEQ;
                break;
            case LINK_STATE_SEQ:
                parser->seq = byte;
                parser_crc_byte(parser, byte);
                parser->state = LINK_STATE_LEN_LO;
                break;
            case LINK_STATE_LEN_LO:
                parser->payload_len = byte;
                parser_crc_byte(parser, byte);
                parser->state = LINK_STATE_LEN_HI;
                break;
            case LINK_STATE_LEN_HI:
                parser->payload_len |= (uint16_t)byte << 8;
                parser_crc_byte(parser, byte);
                if (parser->payload_len > MOEPCB_LINK_MAX_PAYLOAD)
                {
                    parser->invalid_length_count++;
                    parser_restart_for_byte(parser, byte);
                }
                else if (parser->payload_len == 0U)
                {
                    parser->state = LINK_STATE_CRC_LO;
                }
                else
                {
                    parser->payload_pos = 0U;
                    parser->state = LINK_STATE_PAYLOAD;
                }
                break;
            case LINK_STATE_PAYLOAD:
                parser->payload[parser->payload_pos++] = byte;
                parser_crc_byte(parser, byte);
                if (parser->payload_pos == parser->payload_len)
                {
                    parser->state = LINK_STATE_CRC_LO;
                }
                break;
            case LINK_STATE_CRC_LO:
                parser->received_crc = byte;
                parser->state = LINK_STATE_CRC_HI;
                break;
            case LINK_STATE_CRC_HI:
                parser->received_crc |= (uint16_t)byte << 8;
                if (parser->received_crc == parser->crc)
                {
                    out->version = parser->version;
                    out->type = parser->type;
                    out->flags = parser->flags;
                    out->seq = parser->seq;
                    out->payload_len = parser->payload_len;
                    {
                        uint16_t payload_index;
                        for (payload_index = 0U;
                             payload_index < parser->payload_len;
                             ++payload_index)
                        {
                            out->payload[payload_index] =
                                parser->payload[payload_index];
                        }
                    }
                    parser_reset(parser);
                    return 1;
                }
                parser->crc_error_count++;
                parser_restart_for_byte(parser, byte);
                break;
            default:
                parser_reset(parser);
                break;
        }
    }
    return 0;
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
    if ((flags & MOEPCB_LINK_SEQ_RESET) != 0U)
    {
        state->initialized = 0U;
        state->connection_generation++;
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
    if (delta < 0x80U)
    {
        state->last_seq = seq;
        return MOEPCB_LINK_SEQUENCE_NEW;
    }
    return MOEPCB_LINK_SEQUENCE_STALE;
}
