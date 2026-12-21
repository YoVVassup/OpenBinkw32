// ============================================================================
// test_audio.cpp — Tests for Bink audio decoder (bink_audio.c)
//
// Covers:
//   bink_audio_init / bink_audio_decode / bink_audio_free
//   bink_audio_get_block_size / bink_audio_get_output
//   bink_audio_init_legacy / bink_audio_decode_legacy / bink_audio_close_legacy
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <cstring>
#include <vector>
#include "../include/bink_audio.h"
#include "../include/bink_audio_pending.h"
#include "../include/bink_bitstream.h"

// Declared in src/binkw32.c (not in any public header).
extern "C" void __stdcall RADSetMemory(void* mallocFunc, void* freeFunc);

// Declared in src/bink_audio.c (not in any public header).
extern "C" {
int  bink_audio_init_legacy(void* bink);
void bink_audio_decode_legacy(void* bink);
void bink_audio_close_legacy(void* bink);
}

// ============================================================================
// Init tests
// ============================================================================

static void* fail_every_alloc(unsigned int size) { (void)size; return NULL; }
static void plain_free_fn(void* p) { free(p); }

static int g_audio_alloc_count = 0;
static void* counting_alloc_fn(unsigned int size) {
    g_audio_alloc_count++;
    return malloc(size);
}

// QDBG debug dump (bink_audio.c:512-516): the env latch happens on the FIRST
// bink_audio_init of the process, so this test must stay at the top of the
// Audio suite. g_binkLog stays off — only the qdbg branch is needed here; the
// BINK_LOG line inside it is covered by the BINK_QDBG+BINK_LOG coverage runs.
TEST(Audio, QdbgEnvLatchRunsTheFloatBitDump) {
    SetEnvironmentVariableA("BINK_QDBG", "1");
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    srand(7);
    std::vector<uint8_t> data(256);
    for (auto& byte : data) byte = (uint8_t)(rand() & 0xFF);
    EXPECT_GE(bink_audio_decode(&a, data.data(), (int)data.size()), 0);
    bink_audio_free(&a);
    SetEnvironmentVariableA("BINK_QDBG", NULL);
}

// The first heap buffers are checked (bink_audio.c:301-313): when the
// allocator refuses, init must free whatever partial state exists and bail.
TEST(Audio, InitAllocationFailureFreesPartialStateAndReturnsZero) {
    BINKAUDIO a;
    RADSetMemory((void*)fail_every_alloc, (void*)plain_free_fn);
    int r = bink_audio_init(&a, 44100, 2, 1);
    RADSetMemory(NULL, NULL);
    EXPECT_EQ(r, 0);
}

TEST(Audio, InitNullReturnsZero) {
    EXPECT_EQ(bink_audio_init(NULL, 44100, 2, 1), 0);
}

TEST(Audio, InitDctStereo44100) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    EXPECT_EQ(a.channels, 2);
    EXPECT_EQ(a.useDct, 1);
    EXPECT_EQ(a.frameLen, 2048);        // 44100 >= 44100 -> bits 11
    EXPECT_EQ(a.overlapLen, 2048 / 16); // 128
    EXPECT_EQ(a.blockSize, 2048 - 128); // 1920
    EXPECT_NEAR(a.root, 2.0f / sqrtf(2048.0f), 1e-6f);
    EXPECT_EQ(a.first, 1);
    EXPECT_NE(a.prevS16, (int16_t*)NULL);
    EXPECT_NE(a.coeffs, (float*)NULL);
    EXPECT_NE(a.output, (float*)NULL);
    EXPECT_NE(a.dctTwiddle, (float*)NULL);
    EXPECT_NE(a.dctScratch, (float*)NULL);
    bink_audio_free(&a);
}

TEST(Audio, InitDctMono22050) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 22050, 1, 1), 1);
    EXPECT_EQ(a.frameLen, 1024);  // 22050 < 44100 -> bits 10
    EXPECT_EQ(a.overlapLen, 64);
    EXPECT_EQ(a.blockSize, 960);
    bink_audio_free(&a);
}

TEST(Audio, InitDctLowRate) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 11025, 1, 1), 1);
    EXPECT_EQ(a.frameLen, 512);  // < 22050 -> bits 9
    bink_audio_free(&a);
}

TEST(Audio, InitRdftMono44100) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 1, 0), 1);
    EXPECT_EQ(a.useDct, 0);
    EXPECT_EQ(a.frameLen, 2048);  // no channel bump for mono
    EXPECT_EQ(a.channels, 1);
    EXPECT_EQ(a.dctTwiddle, (float*)NULL);  // DCT buffers not allocated
    EXPECT_EQ(a.dctScratch, (float*)NULL);
    bink_audio_free(&a);
}

TEST(Audio, InitRdftStereo44100) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 0), 1);
    EXPECT_EQ(a.useDct, 0);
    // RDFT stereo: frameLenBits += 1 -> 12 -> 4096; sampleRate *= 2 -> 88200
    EXPECT_EQ(a.frameLen, 4096);
    EXPECT_EQ(a.sampleRate, 88200);
    // blockSize = (4096 - 256) / 2 = 1920
    EXPECT_EQ(a.overlapLen, 256);
    EXPECT_EQ(a.blockSize, (4096 - 256) / 2);
    bink_audio_free(&a);
}

TEST(Audio, InitFillsBands) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    EXPECT_GT(a.numBands, 1);
    EXPECT_LE(a.numBands, 25);
    EXPECT_EQ(a.bands[0], 2u);
    EXPECT_EQ(a.bands[a.numBands], (unsigned)a.frameLen);
    // Bands strictly non-decreasing
    for (int i = 1; i <= a.numBands; i++)
        EXPECT_GE(a.bands[i], a.bands[i - 1]) << "i=" << i;
    bink_audio_free(&a);
}

TEST(Audio, InitQuantTableDct) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    // DCT fills 96 entries: pow(10, i*0.0664)
    EXPECT_NEAR(a.quantTable[0], 1.0f, 1e-5f);          // pow(10,0)=1
    EXPECT_GT(a.quantTable[10], a.quantTable[0]);
    bink_audio_free(&a);
}

TEST(Audio, InitQuantTableRdft) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 0), 1);
    // RDFT fills 256 entries
    EXPECT_NEAR(a.quantTable[0], 1.0f, 1e-5f);
    EXPECT_GT(a.quantTable[50], 1.0f);
    bink_audio_free(&a);
}

// ============================================================================
// get_block_size / get_output
// ============================================================================

TEST(Audio, GetBlockSizeNull) {
    EXPECT_EQ(bink_audio_get_block_size(NULL), 0);
}

TEST(Audio, GetBlockSizeMatchesInit) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    EXPECT_EQ(bink_audio_get_block_size(&a), a.blockSize);
    bink_audio_free(&a);
}

TEST(Audio, GetOutputNull) {
    EXPECT_EQ(bink_audio_get_output(NULL, 0), (float*)NULL);
}

TEST(Audio, GetOutputChannelBounds) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    EXPECT_EQ(bink_audio_get_output(&a, -1), (float*)NULL);
    EXPECT_EQ(bink_audio_get_output(&a, BINK_AUDIO_MAX_CHANNELS), (float*)NULL);
    EXPECT_NE(bink_audio_get_output(&a, 0), (float*)NULL);
    EXPECT_NE(bink_audio_get_output(&a, 1), (float*)NULL);
    bink_audio_free(&a);
}

TEST(Audio, GetOutputDistinctChannels) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    float* ch0 = bink_audio_get_output(&a, 0);
    float* ch1 = bink_audio_get_output(&a, 1);
    EXPECT_NE(ch0, ch1);
    bink_audio_free(&a);
}

// ============================================================================
// Decode tests
// ============================================================================

TEST(Audio, DecodeNullData) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    EXPECT_EQ(bink_audio_decode(&a, NULL, 100), 0);
    bink_audio_free(&a);
}

TEST(Audio, DecodeNullAudio) {
    uint8_t data[16] = {0};
    EXPECT_EQ(bink_audio_decode(NULL, data, 16), 0);
}

TEST(Audio, DecodeTooSmall) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    uint8_t data[3] = {0};
    EXPECT_EQ(bink_audio_decode(&a, data, 3), 0);  // dataSize < 4
    bink_audio_free(&a);
}

TEST(Audio, DecodeExactlyFourBytes) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    // Exactly 4 bytes: passes the size check, but decode should bail
    // (not enough bits for a real block).
    uint8_t data[4] = {0};
    bink_audio_decode(&a, data, 4);
    // Just assert no crash; return value is 0 or positive.
    bink_audio_free(&a);
}

TEST(Audio, DecodeAllZerosNoCrash) {
    for (int useDct = 0; useDct <= 1; useDct++) {
        BINKAUDIO a;
        ASSERT_EQ(bink_audio_init(&a, 44100, 2, useDct), 1);
        std::vector<uint8_t> data(64, 0);
        bink_audio_decode(&a, data.data(), (int)data.size());
        bink_audio_free(&a);
    }
}

TEST(Audio, DecodeRandomNoCrash) {
    srand(123);
    for (int useDct = 0; useDct <= 1; useDct++) {
        BINKAUDIO a;
        ASSERT_EQ(bink_audio_init(&a, 44100, 2, useDct), 1);
        std::vector<uint8_t> data(256);
        for (auto& b : data) b = (uint8_t)(rand() & 0xFF);
        bink_audio_decode(&a, data.data(), (int)data.size());
        bink_audio_free(&a);
    }
}

TEST(Audio, DecodeResetsAccLen) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    std::vector<uint8_t> data(64, 0);
    bink_audio_decode(&a, data.data(), 64);
    // After decode, accLen reflects accumulated output (may be 0 if decode
    // failed early, but must not be negative).
    EXPECT_GE(a.accLen, 0);
    bink_audio_free(&a);
}

TEST(Audio, DecodeVersionB) {
    // version 'b' reads raw u32 floats instead of get_float
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    a.version = 'b';
    std::vector<uint8_t> data(128, 0);
    bink_audio_decode(&a, data.data(), 128);  // should not crash
    bink_audio_free(&a);
}

TEST(Audio, DecodeLargePacketNoCrash) {
    for (int useDct = 0; useDct <= 1; useDct++) {
        BINKAUDIO a;
        ASSERT_EQ(bink_audio_init(&a, 22050, 1, useDct), 1);
        std::vector<uint8_t> data(4096);
        srand(99);
        for (auto& b : data) b = (uint8_t)(rand() & 0xFF);
        bink_audio_decode(&a, data.data(), (int)data.size());
        bink_audio_free(&a);
    }
}

// ============================================================================
// Accumulator pre-sizing tests
// ============================================================================

TEST(Audio, ReserveAllocatesAccumulatorOncePerUsedChannel) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    g_audio_alloc_count = 0;
    RADSetMemory((void*)counting_alloc_fn, (void*)plain_free_fn);
    bink_audio_reserve(&a, BINK_AUDIO_MAX_BLOCKS * a.blockSize);
    EXPECT_EQ(g_audio_alloc_count, a.channels);
    for (int ch = 0; ch < a.channels; ch++)
        EXPECT_NE(a.acc[ch], (float*)NULL);
    EXPECT_GE(a.accCap, BINK_AUDIO_MAX_BLOCKS * a.blockSize);
    std::vector<uint8_t> data(4096, 0);
    g_audio_alloc_count = 0;
    int decoded = bink_audio_decode(&a, data.data(), (int)data.size());
    EXPECT_EQ(g_audio_alloc_count, 0);
    EXPECT_GT(decoded, 0);
    bink_audio_free(&a);
    RADSetMemory(NULL, NULL);
}

TEST(Audio, ReserveFailureFallsBackToLazyGrowth) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    RADSetMemory((void*)fail_every_alloc, (void*)plain_free_fn);
    bink_audio_reserve(&a, BINK_AUDIO_MAX_BLOCKS * a.blockSize);
    RADSetMemory(NULL, NULL);
    EXPECT_EQ(a.accCap, 0);
    for (int ch = 0; ch < a.channels; ch++)
        EXPECT_EQ(a.acc[ch], (float*)NULL);
    std::vector<uint8_t> data(4096, 0);
    int decoded = bink_audio_decode(&a, data.data(), (int)data.size());
    EXPECT_GT(decoded, 0);
    EXPECT_GT(a.accCap, 0);
    for (int ch = 0; ch < a.channels; ch++)
        EXPECT_NE(a.acc[ch], (float*)NULL);
    bink_audio_free(&a);
}

// ============================================================================
// Accumulator pre-sizing and fallback tests
// ============================================================================

TEST(Audio, AccumulatorPreSizedOnceAndFallback) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);

    // Pre-sized once: the first reserve allocates one plane per used channel;
    // a repeat with the same size does not allocate again.
    g_audio_alloc_count = 0;
    RADSetMemory((void*)counting_alloc_fn, (void*)plain_free_fn);
    bink_audio_reserve(&a, a.blockSize);
    EXPECT_EQ(g_audio_alloc_count, a.channels);
    int firstCap = a.accCap;
    g_audio_alloc_count = 0;
    bink_audio_reserve(&a, a.blockSize);
    EXPECT_EQ(g_audio_alloc_count, 0);
    EXPECT_EQ(a.accCap, firstCap);

    // A packet that needs more space than was reserved grows the accumulator
    // through acc_ensure.
    std::vector<uint8_t> data(4096, 0);
    g_audio_alloc_count = 0;
    int decoded = bink_audio_decode(&a, data.data(), (int)data.size());
    EXPECT_GT(decoded, 0);
    EXPECT_GT(a.accCap, firstCap);
    EXPECT_GT(g_audio_alloc_count, 0);
    bink_audio_free(&a);
    RADSetMemory(NULL, NULL);

    // Reserve failure is non-fatal: decode falls back to lazy growth.
    BINKAUDIO b;
    ASSERT_EQ(bink_audio_init(&b, 44100, 2, 1), 1);
    RADSetMemory((void*)fail_every_alloc, (void*)plain_free_fn);
    bink_audio_reserve(&b, BINK_AUDIO_MAX_BLOCKS * b.blockSize);
    RADSetMemory(NULL, NULL);
    EXPECT_EQ(b.accCap, 0);
    for (int ch = 0; ch < b.channels; ch++)
        EXPECT_EQ(b.acc[ch], (float*)NULL);
    decoded = bink_audio_decode(&b, data.data(), (int)data.size());
    EXPECT_GT(decoded, 0);
    EXPECT_GT(b.accCap, 0);
    for (int ch = 0; ch < b.channels; ch++)
        EXPECT_NE(b.acc[ch], (float*)NULL);
    bink_audio_free(&b);
}

// ============================================================================
// free tests
// ============================================================================

TEST(Audio, FreeNull) {
    bink_audio_free(NULL);  // should not crash
}

TEST(Audio, FreeAfterInit) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    bink_audio_free(&a);
    EXPECT_EQ(a.coeffs, (float*)NULL);
    EXPECT_EQ(a.output, (float*)NULL);
    EXPECT_EQ(a.dctTwiddle, (float*)NULL);
    EXPECT_EQ(a.accCap, 0);
    EXPECT_EQ(a.accLen, 0);
    for (int i = 0; i < BINK_AUDIO_MAX_CHANNELS; i++)
        EXPECT_EQ(a.acc[i], (float*)NULL);
}

TEST(Audio, DoubleFreeSafe) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, 2, 1), 1);
    bink_audio_free(&a);
    bink_audio_free(&a);  // second free is a no-op
}

// ============================================================================
// Legacy stubs
// ============================================================================

TEST(Audio, LegacyInitReturnsOne) {
    EXPECT_EQ(bink_audio_init_legacy(NULL), 1);
    int dummy = 0;
    EXPECT_EQ(bink_audio_init_legacy(&dummy), 1);
}

TEST(Audio, LegacyDecodeNoCrash) {
    bink_audio_decode_legacy(NULL);
    int dummy = 0;
    bink_audio_decode_legacy(&dummy);
}

TEST(Audio, LegacyCloseNoCrash) {
    bink_audio_close_legacy(NULL);
    int dummy = 0;
    bink_audio_close_legacy(&dummy);
}


// ============================================================================
// Hardening: out-of-range inputs
// ============================================================================

TEST(Audio, InitRejectsOutOfRangeSampleRate) {
    BINKAUDIO a;
    EXPECT_EQ(bink_audio_init(&a, 0, 2, 1), 0);
    EXPECT_EQ(bink_audio_init(&a, -1, 2, 1), 0);
    EXPECT_EQ(bink_audio_init(&a, 192001, 2, 1), 0);
}

TEST(Audio, InitRejectsOutOfRangeChannels) {
    BINKAUDIO a;
    EXPECT_EQ(bink_audio_init(&a, 44100, 0, 1), 0);
    EXPECT_EQ(bink_audio_init(&a, 44100, -1, 1), 0);
    EXPECT_EQ(bink_audio_init(&a, 44100, BINK_AUDIO_MAX_CHANNELS + 1, 1), 0);
}

TEST(Audio, InitAcceptsBoundaryChannels) {
    BINKAUDIO a;
    ASSERT_EQ(bink_audio_init(&a, 44100, BINK_AUDIO_MAX_CHANNELS, 1), 1);
    bink_audio_free(&a);
}
