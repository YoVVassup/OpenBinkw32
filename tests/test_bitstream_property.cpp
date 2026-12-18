// ============================================================================
// test_bitstream_property.cpp — Property-based tests for the bitstream reader
//
// Randomized checks of invariants in bink_bitstream.c. Each test is seeded so
// failures are reproducible; rerun with the printed seed if needed.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <cstring>
#include <random>
#include <vector>
#include "../include/bink_bitstream.h"

namespace {
constexpr uint32_t kSeed = 0xC0FFEEu;
}

// Helper: build a fresh bitstream over a random buffer.
static void MakeBs(BINKBITSTREAM& bs, std::vector<uint8_t>& data, std::mt19937& rng, size_t n) {
    data.resize(n);
    for (auto& b : data) b = (uint8_t)(rng() & 0xFF);
    memset(&bs, 0, sizeof(bs));
    bs.buffer = data.data();
    bs.bufferRemaining = (int)data.size();
}

// ----------------------------------------------------------------------------
// Property: reading 8 bits at a time reproduces the source bytes (little-endian
// bit order within each byte, matching read_byte's implementation).
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, ReadByteReproducesBuffer) {
    std::mt19937 rng(kSeed);
    for (int t = 0; t < 200; t++) {
        size_t n = 1 + (rng() % 64);
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);
        for (size_t i = 0; i < n; i++) {
            EXPECT_EQ(bink_bs_read_byte(&bs), data[i]) << "iter=" << t << " i=" << i;
        }
        EXPECT_EQ(bs.error, 0);
        EXPECT_EQ(bink_bs_bits_read(&bs), (int)(n * 8));
    }
}

// ----------------------------------------------------------------------------
// Property: read_bits(a) then read_bits(b) equals read_bits(a+b) on the same
// starting state, because bits are packed LSB-first.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, SplitReadEqualsCombinedRead) {
    std::mt19937 rng(kSeed ^ 1);
    for (int t = 0; t < 300; t++) {
        size_t n = 4 + (rng() % 16);
        std::vector<uint8_t> data;
        BINKBITSTREAM bs1, bs2;
        MakeBs(bs1, data, rng, n);
        // clone starting state
        bs2 = bs1;

        int a = 1 + (int)(rng() % 24);
        int b = 1 + (int)(rng() % 24);
        if (a + b > 32 || a + b > (int)(n * 8)) continue;

        uint32_t x = bink_bs_read_bits(&bs1, a);
        uint32_t y = bink_bs_read_bits(&bs1, b);

        uint32_t z = bink_bs_read_bits(&bs2, a + b);

        uint64_t combined = (uint64_t)x | ((uint64_t)y << a);
        uint64_t mask = (a + b >= 32) ? 0xFFFFFFFFull : ((1ull << (a + b)) - 1);
        EXPECT_EQ(combined & mask, (uint64_t)z & mask) << "iter=" << t << " a=" << a << " b=" << b;
    }
}

// ----------------------------------------------------------------------------
// Property: peek_bits does not change any observable state.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, PeekDoesNotMutateState) {
    std::mt19937 rng(kSeed ^ 2);
    for (int t = 0; t < 200; t++) {
        size_t n = 2 + (rng() % 8);
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);

        // consume a random prefix
        int prefix = (int)(rng() % (n * 8));
        bink_bs_read_bits(&bs, prefix);

        // snapshot
        uint32_t sbits = bs.bits;
        int scount = bs.bitCount;
        uint8_t* sbuf = bs.buffer;
        int srem = bs.bufferRemaining;
        int stotal = bs.totalBitsRead;
        int serr = bs.error;

        int k = 1 + (int)(rng() % 16);
        uint32_t p = bink_bs_peek_bits(&bs, k);

        EXPECT_EQ(bs.bits, sbits);
        EXPECT_EQ(bs.bitCount, scount);
        EXPECT_EQ(bs.buffer, sbuf);
        EXPECT_EQ(bs.bufferRemaining, srem);
        EXPECT_EQ(bs.totalBitsRead, stotal);
        EXPECT_EQ(bs.error, serr);

        // and peek value matches an actual read then restore
        // (already guaranteed by snapshot; re-read to be sure)
        uint32_t r = bink_bs_read_bits(&bs, k);
        EXPECT_EQ(p, r) << "iter=" << t;
    }
}

// ----------------------------------------------------------------------------
// Property: bits_left decreases by exactly the number of bits consumed (until 0).
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, BitsLeftDecreasesByConsumed) {
    std::mt19937 rng(kSeed ^ 3);
    for (int t = 0; t < 200; t++) {
        size_t n = 4;
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);

        int total = (int)(n * 8);
        int consumed = 0;
        while (consumed < total) {
            int remaining = total - consumed;
            int k = (int)(rng() % remaining) + 1;
            int before = bink_bs_bits_left(&bs);
            bink_bs_read_bits(&bs, k);
            consumed += k;
            int after = bink_bs_bits_left(&bs);
            EXPECT_EQ(before - after, k) << "iter=" << t << " k=" << k;
        }
        EXPECT_EQ(bink_bs_bits_left(&bs), 0);
    }
}

// ----------------------------------------------------------------------------
// Property: after exhausting the buffer, read_bit sets error and returns 0,
// and bits_left is 0.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, ExhaustionSetsError) {
    std::mt19937 rng(kSeed ^ 4);
    for (int t = 0; t < 100; t++) {
        size_t n = 1 + (rng() % 8);
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);

        bink_bs_read_bits(&bs, (int)(n * 8));
        EXPECT_EQ(bs.error, 0);
        EXPECT_EQ(bink_bs_bits_left(&bs), 0);

        EXPECT_EQ(bink_bs_read_bit(&bs), 0);
        EXPECT_EQ(bs.error, 1);
        EXPECT_EQ(bink_bs_bits_left(&bs), 0);
    }
}

// ----------------------------------------------------------------------------
// Property: read_signed sign-extends a count-bit value, matching read_bits
// followed by manual sign extension.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, ReadSignedSignExtends) {
    std::mt19937 rng(kSeed ^ 5);
    for (int t = 0; t < 200; t++) {
        size_t n = 4;
        std::vector<uint8_t> data;
        BINKBITSTREAM bs1, bs2;
        MakeBs(bs1, data, rng, n);
        bs2 = bs1;

        int count = 1 + (int)(rng() % 16);
        int32_t s = bink_bs_read_signed(&bs1, count);
        uint32_t u = bink_bs_read_bits(&bs2, count);
        uint32_t mask = (1u << count) - 1;
        if (u & (1u << (count - 1))) u |= ~mask;
        EXPECT_EQ(s, (int32_t)u) << "iter=" << t << " count=" << count;
    }
}

// ----------------------------------------------------------------------------
// Property: align makes bitCount a multiple of 8 (or 0) without crashing.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, AlignMakesByteAligned) {
    std::mt19937 rng(kSeed ^ 6);
    for (int t = 0; t < 200; t++) {
        size_t n = 4;
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);

        int k = (int)(rng() % (n * 8));
        bink_bs_read_bits(&bs, k);
        bink_bs_align(&bs);
        EXPECT_EQ(bs.bitCount % 8, 0) << "iter=" << t;
    }
}

// ----------------------------------------------------------------------------
// Property: read_u16 / read_u32 are little-endian over consecutive bytes.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, ByteOrderLittleEndian) {
    std::mt19937 rng(kSeed ^ 7);
    for (int t = 0; t < 100; t++) {
        uint8_t data[8];
        for (auto& b : data) b = (uint8_t)(rng() & 0xFF);
        BINKBITSTREAM bs = {0};
        bs.buffer = data;
        bs.bufferRemaining = 8;

        uint16_t u16 = bink_bs_read_u16(&bs);
        EXPECT_EQ(u16, (uint16_t)(data[0] | (data[1] << 8)));

        // reset
        bs.buffer = data + 2;
        bs.bufferRemaining = 6;
        bs.bits = 0;
        bs.bitCount = 0;
        uint32_t u32 = bink_bs_read_u32(&bs);
        uint32_t expected = data[2] | (data[3] << 8) | (data[4] << 16) | (data[5] << 24);
        EXPECT_EQ(u32, expected);
    }
}

// ----------------------------------------------------------------------------
// Property: bits_read counts every consumed bit, including via skip.
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, BitsReadCountsSkip) {
    std::mt19937 rng(kSeed ^ 8);
    for (int t = 0; t < 100; t++) {
        size_t n = 4;
        std::vector<uint8_t> data;
        BINKBITSTREAM bs;
        MakeBs(bs, data, rng, n);

        int a = (int)(rng() % 10);
        int b = (int)(rng() % 10);
        if (a + b > (int)(n * 8)) continue;
        bink_bs_read_bits(&bs, a);
        bink_bs_skip(&bs, b);
        EXPECT_EQ(bink_bs_bits_read(&bs), a + b) << "iter=" << t;
    }
}

// ----------------------------------------------------------------------------
// Property: for a staged file, read_block at arbitrary offsets inside the staged
// window returns the correct bytes (exercises ring sliding and wrap).
// ----------------------------------------------------------------------------
TEST(BitstreamProperty, IoReadBlockRandomOffsets) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, MAX_PATH, "bink_io_prop.bik");

    const int N = 8192;
    std::vector<uint8_t> src(N);
    std::mt19937 rng(kSeed ^ 9);
    for (auto& b : src) b = (uint8_t)(rng() & 0xFF);
    {
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        ASSERT_NE(h, INVALID_HANDLE_VALUE);
        DWORD w = 0;
        ASSERT_TRUE(WriteFile(h, src.data(), N, &w, NULL) && w == N);
        CloseHandle(h);
    }

    uint8_t ring[8192];
    BINKIO_STATE io;
    ASSERT_EQ(bink_io_init(&io, path, 0), 1);
    ASSERT_EQ(io.setup(&io, ring, 8192, 0x10000, 0), (int)(intptr_t)((char*)&io + 96));
    ASSERT_EQ(io.prefetch(&io), 4096u);
    ASSERT_EQ(io.prefetch(&io), 4096u);

    uint8_t want[128];
    for (int t = 0; t < 50; t++) {
        int off = (int)(rng() % (N - 128));
        int len = (int)(rng() % 128) + 1;
        DWORD got = io.read_block(&io, 0, (int8_t*)off, want, (DWORD)len);
        EXPECT_EQ(got, (DWORD)len) << "t=" << t;
        EXPECT_EQ(memcmp(want, src.data() + off, len), 0) << "t=" << t << " off=" << off;
    }

    io.close(&io);
    DeleteFileA(path);
}
