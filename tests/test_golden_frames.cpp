// ============================================================================
// test_golden_frames.cpp — Golden-frame hash regression tests.
//
// These tests decode a known fixture end-to-end (BinkOpen -> BinkDoFrame ->
// BinkCopyToBuffer) and compare a 64-bit FNV-1a hash of the produced pixel
// buffer against a value produced by the original Bink 1.0q DLL, so they pin
// compatibility with the reference decoder instead of merely snapshotting this
// build. They do NOT need the proprietary binkw32.dll, so they run in CI and
// on contributor machines and catch silent decode regressions anywhere.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../include/binkw32.h"
#include "../include/bink_config.h"

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR ""
#endif

static unsigned long long GoldenFnv1a(const void* data, size_t len, unsigned long long h) {
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

// Decodes the fixture into `surface`, hashes each resulting buffer (plus
// dimensions/hashed frame count) into one 64-bit value. `maxFrames` 0 means
// all frames. Returns 0 on success. On missing fixture returns -1.
// Fixture that saves and restores the global state RunGolden touches, so a
// test cannot leak a dummy sound system or config into later tests.
class GoldenFramesTest : public ::testing::Test {
protected:
    BinkConfig savedCfg_;

    void SetUp() override {
        savedCfg_ = g_binkConfig;
    }
    void TearDown() override {
        g_binkConfig = savedCfg_;
    }
};

static int RunGolden(const char* path, int surface, int bpp, int maxFrames,
                     unsigned long long* outHash) {
    FILE* probe = fopen(path, "rb");
    if (!probe) return -1;
    fclose(probe);

    BinkConfig savedCfg = g_binkConfig;
    strcpy_s(g_binkConfig.blit_mode, "10q");
    g_binkConfig.deblocking = 0;

    HBINK b = BinkOpen(path, 0);
    if (!b) { g_binkConfig = savedCfg; return -2; }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    BinkGetSummary(b, &summary);
    if (summary.Width <= 0 || summary.Height <= 0 || summary.TotalFrames < 1) {
        BinkClose(b);
        g_binkConfig = savedCfg;
        return -3;
    }

    const int w = summary.Width;
    const int h = summary.Height;
    u32 frames = (u32)summary.TotalFrames;
    if (maxFrames > 0 && (u32)maxFrames < frames) frames = (u32)maxFrames;
    const int pitch = (w * bpp + 15) & ~15;
    void* buffer = calloc(1, (size_t)pitch * h);
    if (!buffer) { BinkClose(b); g_binkConfig = savedCfg; return -4; }

    unsigned long long hash = 0xcbf29ce484222325ULL;
    u32 dims[3] = { (u32)w, (u32)h, frames };
    hash = GoldenFnv1a(dims, sizeof(dims), hash);

    for (u32 i = 0; i < frames; i++) {
        if (BinkDoFrame(b) != 0) { free(buffer); BinkClose(b); g_binkConfig = savedCfg; return -5; }
        memset(buffer, 0, (size_t)pitch * h);
        BinkCopyToBuffer(b, buffer, pitch, h, 0, 0, surface);
        hash = GoldenFnv1a(buffer, (size_t)pitch * h, hash);
        hash = GoldenFnv1a(&i, sizeof(i), hash);
        BinkNextFrame(b);
    }

    free(buffer);
    BinkClose(b);
    g_binkConfig = savedCfg;
    *outHash = hash;
    return 0;
}

// ---------------------------------------------------------------------------
// Golden values come from the original binkw32 1.0q DLL (the same reference
// tools/compare/cmp8.c compares against). Each fixture was hashed with the
// loop below: buffer zeroed per frame, pitch = (width*bpp + 15) & ~15, the
// whole pitch*height region folded in, then the frame index. Re-check with
// tools/compare/golden_hash.c, one surface per process (the orig DLL carries
// state between decodes inside a process):
//   golden_hash <dll> tests/fixtures/bik_gray_flag.bik 10|3
//   golden_hash <dll> tests/fixtures/ra2.bik 10|3 60   (first 60 frames)
// Update ONLY together with a deliberate, reviewed change in decode/blit
// behaviour; a mismatch here is a regression signal, not a number to be
// "fixed" to make the test green.
// ---------------------------------------------------------------------------

static void ExpectGolden(const char* fixture, int surface, int bpp, int maxFrames,
                         unsigned long long expected) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", BINK_TEST_FIXTURE_DIR, fixture);
    unsigned long long hash = 0;
    int rc = RunGolden(path, surface, bpp, maxFrames, &hash);
    if (rc == -1) GTEST_SKIP() << "fixture missing at " << path;
    ASSERT_EQ(rc, 0) << "golden run failed rc=" << rc;
    EXPECT_EQ(hash, expected);
}

TEST_F(GoldenFramesTest, GrayFixtureAllFrames565) {
    ExpectGolden("bik_gray_flag.bik", BINKSURFACE565, 2, 0, 0x44F2572DCBE4C3F4ULL);
}

TEST_F(GoldenFramesTest, GrayFixtureAllFrames32) {
    ExpectGolden("bik_gray_flag.bik", BINKSURFACE32, 4, 0, 0x16C0B547D9436389ULL);
}

TEST_F(GoldenFramesTest, ColorFixtureFirst60Frames565) {
    ExpectGolden("ra2.bik", BINKSURFACE565, 2, 60, 0xDEEAA4E0B786AC54ULL);
}

TEST_F(GoldenFramesTest, ColorFixtureFirst60Frames32) {
    ExpectGolden("ra2.bik", BINKSURFACE32, 4, 60, 0x374E829E3C7CE845ULL);
}

// Determinism: decoding the same fixture twice must yield the identical hash.
// These fixtures (gray flag, DCT/RDFT dc) are the ones where the original DLL
// reads uninitialized memory; our output must stay deterministic across runs.
TEST_F(GoldenFramesTest, DeterministicDecodeUninitializedMemoryFixtures) {
    const char* fixtures[] = { "bik_gray_flag.bik", "bik_dct_dc.bik", "bik_rdft_dc.bik" };
    for (const char* name : fixtures) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", BINK_TEST_FIXTURE_DIR, name);
        unsigned long long h1 = 0, h2 = 0;
        int rc1 = RunGolden(path, BINKSURFACE565, 2, 10, &h1);
        if (rc1 == -1) { GTEST_SKIP() << "fixture missing: " << path; }
        ASSERT_EQ(rc1, 0) << name;
        int rc2 = RunGolden(path, BINKSURFACE565, 2, 10, &h2);
        ASSERT_EQ(rc2, 0) << name;
        EXPECT_EQ(h1, h2) << name;
    }
}
