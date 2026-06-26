// ============================================================================
// test_bitstream.cpp — Tests for bitstream reader
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include "../include/bink_bitstream.h"

// ============================================================================
// Bit-level reading tests
// ============================================================================

TEST(Bitstream, ReadSingleBit) {
    // Create a memory buffer with known bits
    uint8_t data[4] = {0xA5, 0x00, 0x00, 0x00}; // 10100101 00000000 ...
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.bitCount = 0;

    // Read bits one at a time: 10100101
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 0
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 1
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 2
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 3
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 4
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 5
    EXPECT_EQ(bink_bs_read_bit(&bs), 0); // bit 6
    EXPECT_EQ(bink_bs_read_bit(&bs), 1); // bit 7
}

TEST(Bitstream, ReadMultipleBits) {
    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    // Read 8 bits = 0xFF
    uint32_t val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0xFFu);

    // Read next 8 bits = 0x00
    val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0x00u);
}

TEST(Bitstream, Read16Bits) {
    uint8_t data[4] = {0x34, 0x12, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_bits(&bs, 16);
    EXPECT_EQ(val, 0x1234u);
}

TEST(Bitstream, Read32Bits) {
    uint8_t data[4] = {0x78, 0x56, 0x34, 0x12};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_bits(&bs, 32);
    EXPECT_EQ(val, 0x12345678u);
}

TEST(Bitstream, PeekBits) {
    uint8_t data[4] = {0xAA, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    // Peek at 4 bits
    uint32_t peeked = bink_bs_peek_bits(&bs, 4);
    EXPECT_EQ(peeked, 0x0Au); // 1010 = 0xA

    // State should not change
    EXPECT_EQ(bs.bitCount, 0);

    // Now actually read
    uint32_t read = bink_bs_read_bits(&bs, 4);
    EXPECT_EQ(read, 0x0Au);

    // Now peek again should get next 4 bits
    peeked = bink_bs_peek_bits(&bs, 4);
    EXPECT_EQ(peeked, 0x0Au); // 1010 = 0xA
}

TEST(Bitstream, ReadSigned) {
    uint8_t data[4] = {0x07, 0x00, 0x00, 0x00}; // 0111 = +7
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int32_t val = bink_bs_read_signed(&bs, 4);
    EXPECT_EQ(val, 7);

    // Read next 4 bits: 0000
    val = bink_bs_read_signed(&bs, 4);
    EXPECT_EQ(val, 0);
}

TEST(Bitstream, ReadU16) {
    uint8_t data[4] = {0x34, 0x12, 0xCD, 0xAB};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint16_t val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0x1234u);

    val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0xABCDu);
}

TEST(Bitstream, ReadU32) {
    uint8_t data[4] = {0x78, 0x56, 0x34, 0x12};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    uint32_t val = bink_bs_read_u32(&bs);
    EXPECT_EQ(val, 0x12345678u);
}

TEST(Bitstream, BufferRefill) {
    // 8 bytes: first 4 bytes = 0x00000001, second 4 bytes = 0x000000FF
    uint8_t data[8] = {0x01, 0x00, 0x00, 0x00,
                        0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 8;

    // Read all 32 bits from first block (forces refill)
    uint32_t val = bink_bs_read_bits(&bs, 32);
    EXPECT_EQ(val, 0x01u);

    // Read 8 bits from second block
    val = bink_bs_read_bits(&bs, 8);
    EXPECT_EQ(val, 0xFFu);
}

TEST(Bitstream, Skip) {
    uint8_t data[4] = {0xAA, 0xBB, 0xCC, 0xDD};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_bs_skip(&bs, 16);

    uint16_t val = bink_bs_read_u16(&bs);
    EXPECT_EQ(val, 0xDDCCu);
}

TEST(Bitstream, Align) {
    uint8_t data[4] = {0x00, 0x00, 0x00, 0xFF};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_bs_read_bits(&bs, 3);
    printf("After 3 bits: bitCount=%d\n", bs.bitCount);

    bink_bs_align(&bs);
    printf("After align: bitCount=%d, %%8=%d\n", bs.bitCount, bs.bitCount % 8);
    EXPECT_EQ(bs.bitCount % 8, 0);
}
