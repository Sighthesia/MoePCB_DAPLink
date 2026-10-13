#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_link_protocol.h"

static void expect_frame(const moepcb_link_frame_t *actual,
                         const moepcb_link_frame_t *expected)
{
    assert(actual->version == expected->version);
    assert(actual->type == expected->type);
    assert(actual->flags == expected->flags);
    assert(actual->seq == expected->seq);
    assert(actual->payload_len == expected->payload_len);
    assert(memcmp(actual->payload,
                  expected->payload,
                  expected->payload_len) == 0);
}

static uint16_t encode(const moepcb_link_frame_t *frame, uint8_t *buffer)
{
    uint16_t length = 0U;

    assert(MoEPCB_LinkEncode(frame,
                             buffer,
                             MOEPCB_LINK_MAX_FRAME,
                             &length) == 0);
    return length;
}

static void drain_stream(moepcb_link_parser_t *parser,
                         const uint8_t *data,
                         uint16_t len,
                         const moepcb_link_frame_t *expected,
                         uint16_t expected_count)
{
    moepcb_link_frame_t actual;
    uint16_t position = 0U;
    uint16_t count = 0U;
    uint16_t guard = 0U;

    while (position < len || parser->replay_pos < parser->replay_len)
    {
        uint16_t available = (uint16_t)(len - position);
        uint16_t consumed = 0U;
        int result = MoEPCB_LinkParserFeedConsumed(parser,
                                                   data + position,
                                                   available,
                                                   &actual,
                                                   &consumed);

        position = (uint16_t)(position + consumed);
        if (result == 1)
        {
            assert(count < expected_count);
            expect_frame(&actual, &expected[count]);
            ++count;
        }
        else
        {
            assert(result == 0);
            assert(position == len);
        }
        ++guard;
        assert(guard < 64U);
    }
    assert(count == expected_count);
}

static void test_crc_and_max_frame(void)
{
    static const uint8_t known[] = "123456789";
    moepcb_link_frame_t frame;
    uint8_t encoded[MOEPCB_LINK_MAX_FRAME];
    uint16_t length;
    uint16_t index;

    assert(MoEPCB_LinkCrc16(known, 9U) == 0x29B1U);

    frame.version = MOEPCB_LINK_VERSION;
    frame.type = 0x33U;
    frame.flags = 0x04U;
    frame.seq = 0xFEU;
    frame.payload_len = MOEPCB_LINK_MAX_PAYLOAD;
    for (index = 0U; index < frame.payload_len; ++index)
    {
        frame.payload[index] = (uint8_t)index;
    }

    length = encode(&frame, encoded);
    assert(length == MOEPCB_LINK_MAX_FRAME);
    assert(encoded[0] == MOEPCB_LINK_SOF_0);
    assert(encoded[1] == MOEPCB_LINK_SOF_1);
    assert(encoded[6] == 0xC0U);
    assert(encoded[7] == 0x00U);
}

static void test_public_consumed_api_multi_frame(void)
{
    moepcb_link_frame_t frames[2];
    moepcb_link_frame_t actual;
    moepcb_link_parser_t parser;
    uint8_t encoded[MOEPCB_LINK_MAX_FRAME * 2U];
    uint16_t lengths[2];
    uint16_t total;
    uint16_t index;
    uint16_t emitted = 0U;

    frames[0].version = MOEPCB_LINK_VERSION;
    frames[0].type = 0x41U;
    frames[0].flags = 0U;
    frames[0].seq = 1U;
    frames[0].payload_len = 3U;
    memcpy(frames[0].payload, "one", 3U);
    frames[1].version = MOEPCB_LINK_VERSION;
    frames[1].type = 0x42U;
    frames[1].flags = 1U;
    frames[1].seq = 2U;
    frames[1].payload_len = 3U;
    memcpy(frames[1].payload, "two", 3U);

    lengths[0] = encode(&frames[0], encoded);
    lengths[1] = encode(&frames[1], encoded + lengths[0]);
    total = (uint16_t)(lengths[0] + lengths[1]);

    MoEPCB_LinkParserInit(&parser);
    {
        uint16_t consumed = 0U;
        int result = MoEPCB_LinkParserFeedConsumed(&parser,
                                                   encoded,
                                                   total,
                                                   &actual,
                                                   &consumed);

        assert(result == 1);
        assert(consumed == lengths[0]);
        expect_frame(&actual, &frames[0]);

        result = MoEPCB_LinkParserFeedConsumed(&parser,
                                               encoded + consumed,
                                               (uint16_t)(total - consumed),
                                               &actual,
                                               &consumed);
        assert(result == 1);
        assert(consumed == lengths[1]);
        expect_frame(&actual, &frames[1]);
    }

    MoEPCB_LinkParserInit(&parser);
    for (index = 0U; index < total; ++index)
    {
        uint16_t consumed = 0U;
        int result = MoEPCB_LinkParserFeedConsumed(&parser,
                                                   &encoded[index],
                                                   1U,
                                                   &actual,
                                                   &consumed);

        assert(consumed == 1U);
        if (result == 1)
        {
            expect_frame(&actual, &frames[emitted]);
            ++emitted;
        }
    }
    assert(emitted == 2U);

    MoEPCB_LinkParserInit(&parser);
    drain_stream(&parser, encoded, total, frames, 2U);
}

static void test_crc_and_resync(void)
{
    moepcb_link_frame_t embedded[2];
    moepcb_link_frame_t outer;
    moepcb_link_parser_t parser;
    uint8_t embedded_bytes[MOEPCB_LINK_MAX_FRAME * 2U];
    uint8_t bad[MOEPCB_LINK_MAX_FRAME];
    uint16_t first_len;
    uint16_t second_len;
    uint16_t index;

    embedded[0].version = MOEPCB_LINK_VERSION;
    embedded[0].type = 0x91U;
    embedded[0].flags = 0U;
    embedded[0].seq = 1U;
    embedded[0].payload_len = 5U;
    memcpy(embedded[0].payload, "first", 5U);
    embedded[1].version = MOEPCB_LINK_VERSION;
    embedded[1].type = 0x92U;
    embedded[1].flags = 0U;
    embedded[1].seq = 2U;
    embedded[1].payload_len = 6U;
    memcpy(embedded[1].payload, "second", 6U);

    first_len = encode(&embedded[0], embedded_bytes);
    second_len = encode(&embedded[1], embedded_bytes + first_len);

    outer.version = MOEPCB_LINK_VERSION;
    outer.type = 0x90U;
    outer.flags = 0U;
    outer.seq = 0U;
    outer.payload_len = MOEPCB_LINK_MAX_PAYLOAD;
    for (index = 0U; index < outer.payload_len; ++index)
    {
        outer.payload[index] = 0xAAU;
    }
    memcpy(outer.payload, embedded_bytes, (size_t)(first_len + second_len));
    (void)encode(&outer, bad);
    bad[MOEPCB_LINK_MAX_FRAME - 1U] ^= 0x01U;

    MoEPCB_LinkParserInit(&parser);
    drain_stream(&parser, bad, MOEPCB_LINK_MAX_FRAME, embedded, 2U);
    assert(parser.crc_error_count == 1U);
}

static void test_trailing_sof_across_fragments(void)
{
    moepcb_link_frame_t frame;
    moepcb_link_parser_t parser;
    uint8_t encoded[MOEPCB_LINK_MAX_FRAME];
    uint16_t length;
    uint16_t consumed;
    int result;

    frame.version = MOEPCB_LINK_VERSION;
    frame.type = 0x56U;
    frame.flags = 0U;
    frame.seq = 8U;
    frame.payload_len = 4U;
    memcpy(frame.payload, "sync", 4U);
    length = encode(&frame, encoded);

    MoEPCB_LinkParserInit(&parser);
    result = MoEPCB_LinkParserFeedConsumed(&parser,
                                           (const uint8_t *)"MP\x4D",
                                           3U,
                                           &frame,
                                           &consumed);
    assert(result == 0);
    assert(consumed == 3U);

    result = MoEPCB_LinkParserFeedConsumed(&parser,
                                           encoded + 1U,
                                           (uint16_t)(length - 1U),
                                           &frame,
                                           &consumed);
    assert(result == 1);
    assert(consumed == length - 1U);
    assert(frame.type == 0x56U);
    assert(parser.invalid_version_count == 1U);
}

static void test_crc_trailing_sof_across_fragments(void)
{
    moepcb_link_frame_t first;
    moepcb_link_frame_t second;
    moepcb_link_parser_t parser;
    uint8_t first_bytes[MOEPCB_LINK_MAX_FRAME];
    uint8_t second_bytes[MOEPCB_LINK_MAX_FRAME];
    uint16_t first_len;
    uint16_t second_len;
    uint16_t consumed;
    int result;

    first.version = MOEPCB_LINK_VERSION;
    first.type = 0x93U;
    first.flags = 0U;
    first.seq = 3U;
    first.payload_len = 3U;
    memcpy(first.payload, "bad", 3U);
    second.version = MOEPCB_LINK_VERSION;
    second.type = 0x94U;
    second.flags = 0U;
    second.seq = 4U;
    second.payload_len = 4U;
    memcpy(second.payload, "good", 4U);
    first_len = encode(&first, first_bytes);
    second_len = encode(&second, second_bytes);
    first_bytes[first_len - 1U] = MOEPCB_LINK_SOF_0;

    MoEPCB_LinkParserInit(&parser);
    result = MoEPCB_LinkParserFeedConsumed(&parser,
                                           first_bytes,
                                           first_len,
                                           &first,
                                           &consumed);
    assert(result == 0);
    assert(consumed == first_len);
    result = MoEPCB_LinkParserFeedConsumed(&parser,
                                           second_bytes + 1U,
                                           (uint16_t)(second_len - 1U),
                                           &first,
                                           &consumed);
    assert(result == 1);
    assert(consumed == second_len - 1U);
    expect_frame(&first, &second);
    assert(parser.crc_error_count == 1U);
}

static void test_sequence_rules(void)
{
    moepcb_link_seq_state_t state;

    MoEPCB_LinkSequenceInit(&state);
    assert(state.connection_generation == 0U);
    assert(MoEPCB_LinkAcceptSequence(&state, 0xFEU, 0U) ==
           MOEPCB_LINK_SEQUENCE_NEW);
    assert(MoEPCB_LinkAcceptSequence(&state, 0xFEU, 0U) ==
           MOEPCB_LINK_SEQUENCE_DUPLICATE);
    assert(MoEPCB_LinkAcceptSequence(&state, 0xFDU, 0U) ==
           MOEPCB_LINK_SEQUENCE_STALE);
    assert(MoEPCB_LinkAcceptSequence(&state, 0xFFU, 0U) ==
           MOEPCB_LINK_SEQUENCE_NEW);
    assert(MoEPCB_LinkAcceptSequence(&state, 0x00U, 0U) ==
           MOEPCB_LINK_SEQUENCE_NEW);

    MoEPCB_LinkSequenceInit(&state);
    assert(MoEPCB_LinkAcceptSequence(&state, 0x00U, 0U) ==
           MOEPCB_LINK_SEQUENCE_NEW);
    assert(MoEPCB_LinkAcceptSequence(&state, 0x80U, 0U) ==
           MOEPCB_LINK_SEQUENCE_STALE);

    assert(MoEPCB_LinkAcceptSequence(&state,
                                     7U,
                                     MOEPCB_LINK_FLAG_CONNECTION_RESET) ==
           MOEPCB_LINK_SEQUENCE_NEW);
    assert(state.connection_generation == 1U);
    assert(MoEPCB_LinkAcceptSequence(&state,
                                     7U,
                                     MOEPCB_LINK_FLAG_CONNECTION_RESET) ==
           MOEPCB_LINK_SEQUENCE_DUPLICATE);
    assert(state.connection_generation == 1U);
    assert(MoEPCB_LinkAcceptSequence(&state, 7U, 0U) ==
           MOEPCB_LINK_SEQUENCE_DUPLICATE);
    MoEPCB_LinkSequenceReset(&state);
    assert(state.connection_generation == 2U);
    assert(MoEPCB_LinkAcceptSequence(&state, 3U, 0U) ==
           MOEPCB_LINK_SEQUENCE_NEW);
}

int main(void)
{
    test_crc_and_max_frame();
    test_public_consumed_api_multi_frame();
    test_crc_and_resync();
    test_trailing_sof_across_fragments();
    test_crc_trailing_sof_across_fragments();
    test_sequence_rules();
    puts("moepcb_link_protocol C host tests: PASS");
    return 0;
}
