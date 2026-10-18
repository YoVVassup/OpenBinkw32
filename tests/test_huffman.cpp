// ============================================================================
// test_huffman.cpp — Tests for Huffman decoder
// ============================================================================

#include <gtest/gtest.h>
#include <string.h>
#include "../include/bink_huffman.h"

// ============================================================================
// Initialization tests
// ============================================================================

TEST(Huffman, InitContext) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    EXPECT_EQ(ctx.initialized, 1);
}

// ============================================================================
// Table building tests
// ============================================================================

TEST(Huffman, BuildTable4Bits) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 0, &bs, 16, 4, 0);
    EXPECT_EQ(ctx.tables[0].codeBits, 4);
    EXPECT_EQ(ctx.tables[0].codeMask, 0xFu);
    EXPECT_EQ(ctx.tables[0].maxSymbol, 16);
    EXPECT_EQ(ctx.tables[0].sign, 0u);
}

TEST(Huffman, BuildTable8Bits) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 2, &bs, 64, 8, 0);
    EXPECT_EQ(ctx.tables[2].codeBits, 8);
    EXPECT_EQ(ctx.tables[2].codeMask, 0xFFu);
    EXPECT_EQ(ctx.tables[2].maxSymbol, 64);
    EXPECT_EQ(ctx.tables[2].sign, 0u);
}

TEST(Huffman, BuildTableSigned) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 4, &bs, 32, 5, 1);
    EXPECT_EQ(ctx.tables[4].codeBits, 5);
    EXPECT_EQ(ctx.tables[4].sign, 16u); // 1 << (5-1) = 16
}

// ============================================================================
// Decode tests
// ============================================================================

TEST(Huffman, Decode4BitTable) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[4] = {0x0A, 0x00, 0x00, 0x00}; // 1010 in first 4 bits
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 0, &bs, 16, 4, 0);

    uint32_t symbol = bink_huff_decode(&bs, &ctx.tables[0]);
    EXPECT_EQ(symbol, 0x0Au); // 1010 = 10
}

TEST(Huffman, Decode8BitTable) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[4] = {0xAB, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 2, &bs, 64, 8, 0);

    uint32_t symbol = bink_huff_decode(&bs, &ctx.tables[2]);
    EXPECT_EQ(symbol, 0xABu);
}

TEST(Huffman, DecodeMultipleSymbols) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    // 0x12 = 0001 0010 → first 4 bits = 0010 = 2, next 4 bits = 0001 = 1
    uint8_t data[4] = {0x12, 0x34, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    bink_huff_build_table(&ctx, 0, &bs, 16, 4, 0);

    uint32_t s1 = bink_huff_decode(&bs, &ctx.tables[0]);
    uint32_t s2 = bink_huff_decode(&bs, &ctx.tables[0]);
    EXPECT_EQ(s1, 0x2u);  // 0010 = 2
    EXPECT_EQ(s2, 0x1u);  // 0001 = 1
}

TEST(Huffman, ReadClass) {
    uint8_t data[4] = {0x05, 0x00, 0x00, 0x00}; // 0101 in first 4 bits
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int classIdx = bink_huff_read_class(&bs);
    EXPECT_EQ(classIdx, 5);
}

TEST(Huffman, ReadClass0) {
    uint8_t data[4] = {0x00, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int classIdx = bink_huff_read_class(&bs);
    EXPECT_EQ(classIdx, 0);
}

TEST(Huffman, ReadClass15) {
    uint8_t data[4] = {0x0F, 0x00, 0x00, 0x00}; // 1111 in first 4 bits
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    int classIdx = bink_huff_read_class(&bs);
    EXPECT_EQ(classIdx, 15);
}

TEST(Huffman, NullTable) {
    uint8_t data[4] = {0xFF, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;

    // Decode with NULL table should return 0
    uint32_t symbol = bink_huff_decode(&bs, NULL);
    EXPECT_EQ(symbol, 0u);
}

TEST(Huffman, MultipleTables) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);

    uint8_t data[8] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 8;

    // Build two different tables
    bink_huff_build_table(&ctx, 0, &bs, 16, 4, 0);
    bink_huff_build_table(&ctx, 1, &bs, 16, 4, 0);

    // Decode from table 0
    uint32_t s0 = bink_huff_decode(&bs, &ctx.tables[0]);
    EXPECT_EQ(s0, 0x2u); // 0010 from 0x12

    // Decode from table 1
    uint32_t s1 = bink_huff_decode(&bs, &ctx.tables[1]);
    EXPECT_EQ(s1, 0x1u); // 0001 from 0x12
}

// ============================================================================
// Extended-code path (codeBits > 8) and edge cases
// ============================================================================

TEST(Huffman, DecodeZeroCodeBitsReturnsZero) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);   // tables zeroed -> codeBits == 0
    uint8_t data[4] = {0xFF, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    // codeBits == 0 trips the `!table->codeBits` guard
    EXPECT_EQ(bink_huff_decode(&bs, &ctx.tables[0]), 0u);
}

TEST(Huffman, Decode11BitShortCode) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    // First 11 bits = 85 (0x55) < 1<<7 (128) => no extension, result=85.
    uint8_t data[4] = {0x55, 0x00, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bink_huff_build_table(&ctx, 6, &bs, 1, 11, 0);
    EXPECT_EQ(ctx.tables[6].codeBits, 11u);
    EXPECT_EQ(ctx.tables[6].codeMask, 0x7FFu);
    EXPECT_EQ(bink_huff_decode(&bs, &ctx.tables[6]), 85u);
}

TEST(Huffman, Decode11BitExtendedCode) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    // First 11 bits = 341 (>=128) triggers 4-bit extension.
    //   data[0]=0x55 -> value bits 0..7 = 0x55
    //   data[1]=0x59 -> value bits 8..10 = 1 (so 0x55|0x100 = 341)
    //                   extension bits 11..14 = 0b1011 = 11
    //   result = (341 << 4) | 11 = 5467
    uint8_t data[4] = {0x55, 0x59, 0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bink_huff_build_table(&ctx, 6, &bs, 1, 11, 0);
    EXPECT_EQ(bink_huff_decode(&bs, &ctx.tables[6]), 5467u);
}

TEST(Huffman, BuildTable11BitsSigned) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    uint8_t data[4] = {0xFF, 0, 0, 0};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bink_huff_build_table(&ctx, 7, &bs, 1, 11, 1);
    EXPECT_EQ(ctx.tables[7].codeBits, 11u);
    EXPECT_EQ(ctx.tables[7].sign, 1u << 10);  // 1024
}

TEST(Huffman, DecodeExhaustedBufferNoCrash) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    uint8_t data[1] = {0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 1;
    bink_huff_build_table(&ctx, 2, &bs, 64, 8, 0);
    // Reading past the end must not crash; value is whatever the reader yields.
    uint32_t sym = bink_huff_decode(&bs, &ctx.tables[2]);
    (void)sym;  // no assertion on value, only no-crash
    SUCCEED();
}

TEST(Huffman, ReadClassExhaustedNoCrash) {
    BINKBITSTREAM bs = {0};
    uint8_t data[1] = {0x00};
    bs.buffer = data;
    bs.bufferRemaining = 0;  // already exhausted
    int cls = bink_huff_read_class(&bs);
    (void)cls;
    SUCCEED();
}

TEST(Huffman, Decode8BitAllValuesInRange) {
    BINKHUFFCONTEXT ctx;
    bink_huff_init(&ctx);
    uint8_t data[2] = {0x00, 0x00};
    BINKBITSTREAM bs = {0};
    bs.buffer = data;
    bs.bufferRemaining = 2;
    bink_huff_build_table(&ctx, 2, &bs, 64, 8, 0);
    // 8-bit path: result == code & 0xFF, always < codeMask+1
    uint32_t sym = bink_huff_decode(&bs, &ctx.tables[2]);
    EXPECT_LE(sym, 0xFFu);
}
