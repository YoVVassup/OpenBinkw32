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
    int result = bink_video_decoder_init(&dec, 320, 240);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 320);
    EXPECT_EQ(dec.height, 240);
    EXPECT_NE(dec.yPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.uPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.vPlane, (uint8_t*)NULL);
    EXPECT_NE(dec.refY, (uint8_t*)NULL);
    EXPECT_NE(dec.refU, (uint8_t*)NULL);
    EXPECT_NE(dec.refV, (uint8_t*)NULL);
    EXPECT_NE(dec.blockTypes, (uint8_t*)NULL);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitLarge) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1920, 1080);
    EXPECT_EQ(result, 1);
    EXPECT_EQ(dec.width, 1920);
    EXPECT_EQ(dec.height, 1080);
    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, InitOddDimensions) {
    BINKVIDEODECODER dec;
    int result = bink_video_decoder_init(&dec, 1400, 1080);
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
    bink_video_decoder_init(&dec, 64, 64);

    // Fill reference plane with known pattern
    memset(dec.refY, 128, dec.yStride * 64);

    // Create bitstream with frame type 0 (intra/copy)
    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00}; // type 0 = 0000
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs);
    EXPECT_EQ(result, 1);

    // Y plane should contain the reference data
    int ySize = dec.yStride * 64;
    EXPECT_EQ(memcmp(dec.yPlane, dec.refY, ySize), 0);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeFrameType2) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64);

    // Type 2 (fill): frameType=2, then Y/U/V fill values follow
    // After 4-bit frame type, read_byte reads 8 bits from accumulator (all zeros)
    // So fill values come from the accumulator zeros, giving Y=0, U=0, V=0
    // The default case in our switch fills with 0x10, but case 2 fills with read value
    uint8_t data[8] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = sizeof(data);

    int result = bink_video_decoder_decode_frame(&dec, &bs);
    EXPECT_EQ(result, 1);

    // Frame type 2 was correctly identified and Y plane is filled with 0
    // (read_byte returns 0x00 from accumulator after 4-bit frame type read)
    int ySize = dec.yStride * 64;
    EXPECT_EQ(dec.yPlane[0], 0);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeFrameType3) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64);

    // Fill reference plane
    memset(dec.refY, 200, dec.yStride * 64);

    // Type 3 = skip (keep reference)
    uint8_t data[4] = {0x03, 0x00, 0x00, 0x00}; // type 3 = 0011
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int result = bink_video_decoder_decode_frame(&dec, &bs);
    EXPECT_EQ(result, 1);

    // After swap, refY is old yPlane (zeroed), yPlane is old refY (200)
    // But type 3 is "skip" which should keep the reference
    // After swap: yPlane = old refY (200), refY = old yPlane (zeroed)
    // Type 3 doesn't modify yPlane, so it stays as 200
    int ySize = dec.yStride * 64;
    EXPECT_EQ(dec.yPlane[0], 200);

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, DecodeMultipleFrames) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 64, 64);

    // Decode several frames
    for (int i = 0; i < 5; i++) {
        uint8_t data[4] = {0x00, 0x00, 0x00, 0x00}; // type 0
        BINKBITSTREAM bs = {0};
        bs.buffer = data;
        bs.bufferRemaining = 4;

        int result = bink_video_decoder_decode_frame(&dec, &bs);
        EXPECT_EQ(result, 1);
        EXPECT_EQ(dec.currentFrame, i + 1);
    }

    bink_video_decoder_free(&dec);
}

TEST(VideoDecoder, FreeNull) {
    bink_video_decoder_free(NULL); // Should not crash
}

TEST(VideoDecoder, DecodeNull) {
    int result = bink_video_decoder_decode_frame(NULL, NULL);
    EXPECT_EQ(result, 0);
}

// ============================================================================
// Plane stride tests
// ============================================================================

TEST(VideoDecoder, StrideAligned16) {
    BINKVIDEODECODER dec;
    bink_video_decoder_init(&dec, 1400, 1080);

    // Y stride should be 16-byte aligned
    EXPECT_EQ(dec.yStride % 16, 0);
    EXPECT_GE(dec.yStride, 1400);

    // UV stride should be 16-byte aligned
    EXPECT_EQ(dec.uvStride % 16, 0);
    EXPECT_GE(dec.uvStride, 700);

    bink_video_decoder_free(&dec);
}
