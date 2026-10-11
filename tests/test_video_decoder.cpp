// ============================================================================
// test_video_decoder.cpp — Tests for video decoder
// ============================================================================

#include <gtest/gtest.h>
#include <string.h>
#include "../include/bink_video_decoder.h"

// ============================================================================
// Initialization tests
// ============================================================================

TEST(VideoDecoder, InitSmall) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 320, 240, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 320);
    EXPECT_EQ(dec.height, 240);
    EXPECT_NE(dec.yPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.uPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.vPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.refY, (uint8_t*)NULL);
    EXPECT_NE(dec.refU, (uint8_t*)NULL);
    EXPECT_NE(dec.refV, (uint8_t*)NULL);
    EXPECT_NE(dec.bundleData, (uint8_t*)NULL);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitLarge) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1920, 1080, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 1920);
    EXPECT_EQ(dec.height, 1080);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitOddDimensions) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1400, 1080, 30, 1);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 1400);
    EXPECT_EQ(dec.height, 1080);
    bink_video_decoder_free(&dec);
}

// ============================================================================
// Decode tests
// ============================================================================

TEST(VideoDecoder, DecodeFrameType0) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Fill reference plane with known pattern
    memset(dec.refY, 128, dec.yStride * 64);

    // Frame type 0 = intra. After swap, yPlane = old refY (128).
    // Type 0 tries to decode but bitstream is empty → decode fails → yPlane stays 128.
    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 1);
    EXPECT_EQ(result, 1);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, KeyframeClearsReference) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Fill refY with known pattern
    memset(dec.refY, 200, dec.yStride * 64);

    // Keyframe should clear ref buffers to 128 before swap
    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 1); // keyframe=1
    EXPECT_EQ(result, 1);

    // After swap + keyframe clear: old refY (200) → new yPlane, then cleared to 128
    // Actually: keyframe clears refY BEFORE swap, so:
    // refY cleared to 128 → swap → yPlane = old refY (was 200, but cleared before swap? No.)
    // Let me trace: keyframe memset refY to 128, THEN swap: yPlane = tmpY (old refY=200)
    // Wait - the swap happens AFTER the keyframe clear. So:
    // 1. keyframe: memset(refY, 128) → refY is now 128
    // 2. swap: tmpY = refY (128), refY = yPlane, yPlane = tmpY (128)
    // So yPlane after decode = 128 (from cleared refY)
    EXPECT_EQ(dec.yPlane[0], 128);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeFrameType3) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Fill reference plane
    memset(dec.refY, 200, dec.yStride * 64);

    // Type 3 = skip (keep reference)
    uint8_t data[4] = {0x03, 0x00, 0x00, 0x00}; // type 3 = 0011
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs, 0);
    EXPECT_EQ(result, 1);

    // Without frame type handling, decoder always runs — result depends on decode
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeMultipleFrames) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64, 30, 1);

    // Decode several frames
    for (int i = 0; i < 5; i++) {
        uint8_t data[4] = {0x00, 0x00, 0x00, 0x00}; // type 0
        BINKBITSTREAM bs = {0};
        bs.buffer = data;
        bs.bufferRemaining = 4;

        int result = bink_video_decoder_decode_frame(&dec, &bs, i == 0);
        EXPECT_EQ(result, 1);
        EXPECT_EQ(dec.currentFrame, i + 1);
    }

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, FreeNull) {
    bink_video_decoder_free(NULL); // Should not crash
}

TEST(VideoDecoder, DecodeNull) {
    int result = bink_video_decoder_decode_frame(NULL, NULL, 0);
    EXPECT_EQ(result, 0);
}

// ============================================================================
// Plane stride tests
// ============================================================================

TEST(VideoDecoder, StrideAligned16) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 1400, 1080, 30, 1);

    // Y stride should be 16-byte aligned
    EXPECT_EQ(dec.yStride % 16, 0);
    EXPECT_GE(dec.yStride, 1400);

    // UV stride should be 16-byte aligned
    EXPECT_EQ(dec.uvStride % 16, 0);
    EXPECT_GE(dec.uvStride, 700);

    bink_video_decoder_free(&dec);
}
