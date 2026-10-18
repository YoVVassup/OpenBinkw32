// ============================================================================
// test_vlc.cpp — Tests for Bink video VLC tables (bink_vlc.c)
//
// bink_vlc_init builds 16 flat 128-entry lookup tables.
// bink_vlc_decode peeks maxbits, looks up symbol+bits, skips bits.
// ============================================================================

#include <gtest/gtest.h>
#include <cstring>
#include <vector>
#include "../include/bink_vlc.h"
#include "../include/bink_bitstream.h"

namespace {

// Encode a symbol under a tree using the static tables. Since the tables
// are private, we re-derive the expected code from the spec data that the
// implementation uses (documented in bink_vlc.c).
static const uint8_t kTreeBits[16][16] = {
    {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F},
    {0x00,0x01,0x03,0x05,0x07,0x09,0x0B,0x0D,0x0F,0x13,0x15,0x17,0x19,0x1B,0x1D,0x1F},
    {0x00,0x02,0x01,0x09,0x05,0x15,0x0D,0x1D,0x03,0x13,0x0B,0x1B,0x07,0x17,0x0F,0x1F},
    {0x00,0x02,0x06,0x01,0x09,0x05,0x0D,0x1D,0x03,0x13,0x0B,0x1B,0x07,0x17,0x0F,0x1F},
    {0x00,0x04,0x02,0x06,0x01,0x09,0x05,0x0D,0x03,0x13,0x0B,0x1B,0x07,0x17,0x0F,0x1F},
    {0x00,0x04,0x02,0x0A,0x06,0x0E,0x01,0x09,0x05,0x0D,0x03,0x0B,0x07,0x17,0x0F,0x1F},
    {0x00,0x02,0x0A,0x06,0x0E,0x01,0x09,0x05,0x0D,0x03,0x0B,0x1B,0x07,0x17,0x0F,0x1F},
    {0x00,0x01,0x05,0x03,0x13,0x0B,0x1B,0x3B,0x07,0x27,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x01,0x03,0x13,0x0B,0x2B,0x1B,0x3B,0x07,0x27,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x01,0x05,0x0D,0x03,0x13,0x0B,0x1B,0x07,0x27,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x02,0x01,0x05,0x0D,0x03,0x13,0x0B,0x1B,0x07,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x01,0x09,0x05,0x0D,0x03,0x13,0x0B,0x1B,0x07,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x02,0x01,0x03,0x13,0x0B,0x1B,0x3B,0x07,0x27,0x17,0x37,0x0F,0x2F,0x1F,0x3F},
    {0x00,0x01,0x05,0x03,0x07,0x27,0x17,0x37,0x0F,0x4F,0x2F,0x6F,0x1F,0x5F,0x3F,0x7F},
    {0x00,0x01,0x05,0x03,0x07,0x17,0x37,0x77,0x0F,0x4F,0x2F,0x6F,0x1F,0x5F,0x3F,0x7F},
    {0x00,0x02,0x01,0x05,0x03,0x07,0x27,0x17,0x37,0x0F,0x2F,0x6F,0x1F,0x5F,0x3F,0x7F},
};
static const uint8_t kTreeLens[16][16] = {
    {4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4},
    {1,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5},
    {2,2,4,4,5,5,5,5,5,5,5,5,5,5,5,5},
    {2,3,3,4,4,4,5,5,5,5,5,5,5,5,5,5},
    {3,3,3,3,4,4,4,4,5,5,5,5,5,5,5,5},
    {3,3,4,4,4,4,4,4,4,4,4,4,5,5,5,5},
    {2,4,4,4,4,4,4,4,4,4,5,5,5,5,5,5},
    {1,3,3,5,5,5,6,6,6,6,6,6,6,6,6,6},
    {1,2,5,5,6,6,6,6,6,6,6,6,6,6,6,6},
    {1,3,4,4,5,5,5,5,6,6,6,6,6,6,6,6},
    {2,2,3,4,4,5,5,5,5,5,6,6,6,6,6,6},
    {1,4,4,4,4,5,5,5,5,5,6,6,6,6,6,6},
    {2,2,2,5,5,5,6,6,6,6,6,6,6,6,6,6},
    {1,3,3,3,6,6,6,6,7,7,7,7,7,7,7,7},
    {1,3,3,3,5,6,7,7,7,7,7,7,7,7,7,7},
    {2,2,3,3,3,6,6,6,6,6,7,7,7,7,7,7},
};

// Build a bitstream that encodes symbol `sym` in tree `tree` (LSB-first
// within the code field). The bitstream reads LSB-first.
void makeBsForSymbol(BINKBITSTREAM* bs, std::vector<uint8_t>& storage,
                     int tree, int sym) {
    int len = kTreeLens[tree][sym];
    int code = kTreeBits[tree][sym] & ((1 << len) - 1);
    // Pack bits LSB-first into a byte stream
    storage.assign(8, 0);
    for (int i = 0; i < len; i++) {
        int bit = (code >> i) & 1;
        storage[i / 8] |= (uint8_t)(bit << (i % 8));
    }
    memset(bs, 0, sizeof(*bs));
    bs->buffer = storage.data();
    bs->bufferRemaining = (int)storage.size();
    bs->totalBits = (int)storage.size() * 8;
}

}  // namespace

// ============================================================================
// Init
// ============================================================================

TEST(Vlc, InitIsIdempotent) {
    bink_vlc_init();
    bink_vlc_init();  // second call is a no-op (vlc_initialized guard)
    SUCCEED();
}

TEST(Vlc, DecodeWithoutInitStillWorks) {
    // Static tables are zero-initialized; decode without init returns
    // symbol 0 with 0 bits skipped. Must not crash.
    // (Note: other tests call init first, so state may already be built.)
    BINKBITSTREAM bs = {0};
    uint8_t data[4] = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    int sym = bink_vlc_decode(&bs, 0);
    EXPECT_GE(sym, 0);
    EXPECT_LE(sym, 15);
}

// ============================================================================
// Decode: round-trip every symbol in every tree
// ============================================================================

TEST(Vlc, RoundTripTree0AllSymbols) {
    bink_vlc_init();
    for (int sym = 0; sym < 16; sym++) {
        BINKBITSTREAM bs;
        std::vector<uint8_t> storage;
        makeBsForSymbol(&bs, storage, 0, sym);
        int got = bink_vlc_decode(&bs, 0);
        EXPECT_EQ(got, sym) << "tree=0 sym=" << sym;
    }
}

TEST(Vlc, RoundTripAllTreesAllSymbols) {
    bink_vlc_init();
    for (int tree = 0; tree < 16; tree++) {
        for (int sym = 0; sym < 16; sym++) {
            BINKBITSTREAM bs;
            std::vector<uint8_t> storage;
            makeBsForSymbol(&bs, storage, tree, sym);
            int got = bink_vlc_decode(&bs, tree);
            EXPECT_EQ(got, sym) << "tree=" << tree << " sym=" << sym;
        }
    }
}

TEST(Vlc, DecodeConsumesCorrectBits) {
    bink_vlc_init();
    // Tree 0: all codes are 4 bits (identity nibble)
    BINKBITSTREAM bs;
    std::vector<uint8_t> storage;
    makeBsForSymbol(&bs, storage, 0, 0x5);
    int before = bs.totalBitsRead;
    int got = bink_vlc_decode(&bs, 0);
    EXPECT_EQ(got, 5);
    EXPECT_EQ(bs.totalBitsRead - before, 4);  // tree 0 code length = 4
}

TEST(Vlc, DecodeSymbol0InTree1IsOneBit) {
    bink_vlc_init();
    // Tree 1: symbol 0 has len 1, code 0
    BINKBITSTREAM bs;
    std::vector<uint8_t> storage;
    makeBsForSymbol(&bs, storage, 1, 0);
    int before = bs.totalBitsRead;
    int got = bink_vlc_decode(&bs, 1);
    EXPECT_EQ(got, 0);
    EXPECT_EQ(bs.totalBitsRead - before, 1);
}

TEST(Vlc, DecodeSequentialSymbols) {
    bink_vlc_init();
    // Encode 5 symbols in a row (all tree 0, 4 bits each = 20 bits)
    std::vector<uint8_t> storage(8, 0);
    int expected[] = {0, 5, 10, 15, 3};
    int bitpos = 0;
    for (int k = 0; k < 5; k++) {
        int sym = expected[k];
        int len = kTreeLens[0][sym];
        int code = kTreeBits[0][sym] & ((1 << len) - 1);
        for (int i = 0; i < len; i++) {
            int bit = (code >> i) & 1;
            storage[(bitpos + i) / 8] |= (uint8_t)(bit << ((bitpos + i) % 8));
        }
        bitpos += len;
    }
    BINKBITSTREAM bs = {0};
    bs.buffer = storage.data();
    bs.bufferRemaining = (int)storage.size();
    bs.totalBits = (int)storage.size() * 8;

    for (int k = 0; k < 5; k++) {
        int got = bink_vlc_decode(&bs, 0);
        EXPECT_EQ(got, expected[k]) << "k=" << k;
    }
}

TEST(Vlc, DecodeOutOfRangeTreeNoCrash) {
    bink_vlc_init();
    BINKBITSTREAM bs = {0};
    uint8_t data[4] = {0};
    bs.buffer = data;
    bs.bufferRemaining = 4;
    bs.totalBits = 32;
    // tree 16 would be out of bounds — the API contract says 0-15.
    // We only test valid trees; negative/overflow is UB per contract.
    // Just decode tree 15 to make sure the highest valid works.
    int sym = bink_vlc_decode(&bs, 15);
    EXPECT_GE(sym, 0);
    EXPECT_LE(sym, 15);
}

// ============================================================================
// Dump (smoke test — just exercises the code path)
// ============================================================================

TEST(Vlc, DumpTableNoCrash) {
    bink_vlc_init();
    for (int t = 0; t < 16; t++)
        bink_vlc_dump_table(t);  // writes to stderr, should not crash
    SUCCEED();
}
