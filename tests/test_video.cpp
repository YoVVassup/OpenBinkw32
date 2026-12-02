// ============================================================================
// test_video.cpp — Tests for bink_video.c (frame decode stub + goto/skip)
//
// bink_video_decode_frame — allocates YUV planes, fills gray
// bink_video_decode_plane  — delegates to decode_frame
// bink_video_goto          — clamps frame number
// bink_video_should_skip   — timing-based skip
// ============================================================================

#include <gtest/gtest.h>
#include <cstring>
#include <cstdlib>
#include "../include/binkw32.h"
#include "../include/bink_memory.h"

// Declared in src/bink_video.c (not in any public header).
extern "C" {
int  bink_video_decode_frame(BINKSTRUCT* bink);
int  bink_video_decode_plane(BINKSTRUCT* bink, int plane);
void bink_video_goto(BINKSTRUCT* bink, int frame);
int  bink_video_should_skip(BINKSTRUCT* bink);
}

// Planes allocated by bink_video_decode_frame belong to the library allocator
// (BinkClose releases them through bink_free), never to the CRT free().
static void FreeDecodedPlanes(BINKSTRUCT& b) {
    if (b.YPlane) bink_free(b.YPlane);
    if (b.UPlane) bink_free(b.UPlane);
    if (b.VPlane) bink_free(b.VPlane);
}

// ============================================================================
// bink_video_decode_frame
// ============================================================================

TEST(Video, DecodeFrameNullReturnsZero) {
    EXPECT_EQ(bink_video_decode_frame(NULL), 0);
}

TEST(Video, DecodeFrameAllocatesPlanes) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 64;
    b.Height = 64;
    b.YPlane = NULL;
    b.UPlane = NULL;
    b.VPlane = NULL;

    int r = bink_video_decode_frame(&b);
    EXPECT_EQ(r, 1);
    EXPECT_NE(b.YPlane, (u8*)NULL);
    EXPECT_NE(b.UPlane, (u8*)NULL);
    EXPECT_NE(b.VPlane, (u8*)NULL);

    // Should be filled with gray (128)
    EXPECT_EQ(b.YPlane[0], 128);
    EXPECT_EQ(b.YPlane[64 * 64 - 1], 128);
    EXPECT_EQ(b.UPlane[0], 128);
    EXPECT_EQ(b.VPlane[0], 128);

    FreeDecodedPlanes(b);
}

TEST(Video, DecodeFrameReusesExistingPlanes) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 32;
    b.Height = 32;

    // Pre-allocate planes with sentinel values
    b.YPlane = (u8*)malloc(32 * 32);
    b.UPlane = (u8*)malloc(16 * 16);
    b.VPlane = (u8*)malloc(16 * 16);
    memset(b.YPlane, 200, 32 * 32);
    memset(b.UPlane, 200, 16 * 16);
    memset(b.VPlane, 200, 16 * 16);
    u8* savedY = b.YPlane;

    int r = bink_video_decode_frame(&b);
    EXPECT_EQ(r, 1);
    // Same pointers (not reallocated)
    EXPECT_EQ(b.YPlane, savedY);
    // Refilled with gray
    EXPECT_EQ(b.YPlane[0], 128);

    free(b.YPlane);
    free(b.UPlane);
    free(b.VPlane);
}

TEST(Video, DecodeFrameNoFileStillFillsGray) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 16;
    b.Height = 16;
    b.FileHandle = NULL;
    b.FrameOffsets = NULL;

    int r = bink_video_decode_frame(&b);
    EXPECT_EQ(r, 1);
    EXPECT_EQ(b.YPlane[0], 128);

    FreeDecodedPlanes(b);
}

TEST(Video, DecodeFrameOddDimensions) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 15;
    b.Height = 15;

    int r = bink_video_decode_frame(&b);
    EXPECT_EQ(r, 1);
    // uvSize = (15/2) * (15/2) = 7 * 7 = 49
    EXPECT_NE(b.UPlane, (u8*)NULL);
    EXPECT_EQ(b.UPlane[0], 128);

    FreeDecodedPlanes(b);
}

TEST(Video, DecodeFrameZeroDimensions) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 0;
    b.Height = 0;
    int r = bink_video_decode_frame(&b);
    EXPECT_EQ(r, 1);
    // bink_malloc(0) may return NULL or non-NULL; either way must not crash.
    FreeDecodedPlanes(b);
}

// ============================================================================
// bink_video_decode_plane
// ============================================================================

TEST(Video, DecodePlaneNullReturnsZero) {
    EXPECT_EQ(bink_video_decode_plane(NULL, 0), 0);
}

TEST(Video, DecodePlaneDelegatesToFrame) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 16;
    b.Height = 16;
    int r = bink_video_decode_plane(&b, 0);
    EXPECT_EQ(r, 1);
    EXPECT_NE(b.YPlane, (u8*)NULL);
    FreeDecodedPlanes(b);
}

TEST(Video, DecodePlaneAllPlanes) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.Width = 8;
    b.Height = 8;
    for (int plane = 0; plane < 4; plane++) {
        int r = bink_video_decode_plane(&b, plane);
        EXPECT_EQ(r, 1) << "plane=" << plane;
    }
    FreeDecodedPlanes(b);
}

// ============================================================================
// bink_video_goto
// ============================================================================

TEST(Video, GotoNullNoCrash) {
    bink_video_goto(NULL, 5);
    SUCCEED();
}

TEST(Video, GotoClampsNegative) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.NumFrames = 100;
    b.FrameNum = 50;
    bink_video_goto(&b, -1);
    EXPECT_EQ(b.FrameNum, 0);
    bink_video_goto(&b, -9999);
    EXPECT_EQ(b.FrameNum, 0);
}

TEST(Video, GotoClampsOverflow) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.NumFrames = 100;
    bink_video_goto(&b, 1000);
    EXPECT_EQ(b.FrameNum, 99);
    bink_video_goto(&b, 100);
    EXPECT_EQ(b.FrameNum, 99);
}

TEST(Video, GotoWithinRange) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.NumFrames = 100;
    bink_video_goto(&b, 42);
    EXPECT_EQ(b.FrameNum, 42);
    bink_video_goto(&b, 0);
    EXPECT_EQ(b.FrameNum, 0);
    bink_video_goto(&b, 99);
    EXPECT_EQ(b.FrameNum, 99);
}

TEST(Video, GotoZeroFrames) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.NumFrames = 0;
    bink_video_goto(&b, 5);
    // frame=5 >= 0 => frame = 0-1 = -1, stored into u32 FrameNum.
    // Documents current (quirky) behaviour: underflow wraps.
    EXPECT_EQ(b.FrameNum, (u32)-1);
}

// ============================================================================
// bink_video_should_skip
// ============================================================================

TEST(Video, ShouldSkipNullReturnsZero) {
    EXPECT_EQ(bink_video_should_skip(NULL), 0);
}

TEST(Video, ShouldSkipNoCrash) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.FrameRate = 30;
    b.FrameRateDiv = 1;
    // First call may return 0 or 1 depending on static lastTime
    int r = bink_video_should_skip(&b);
    EXPECT_TRUE(r == 0 || r == 1);
}

TEST(Video, ShouldSkipHighFrameRate) {
    // frameTime = 1000 * div / rate = 1000 * 1 / 1000 = 0 -> forced to 33
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.FrameRate = 1000;
    b.FrameRateDiv = 1;
    int r = bink_video_should_skip(&b);
    EXPECT_TRUE(r == 0 || r == 1);
}

// ============================================================================
// Real-file pipeline: decode every frame of the gray colorspace fixture.
//
// The crafted per-frame buffers above never reach the read_residue internals
// exercised by real inter-coded streams.
// ============================================================================

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR ""
#endif

TEST(Video, DecodeAllFramesOfGrayFixture) {
    char path[512];
    snprintf(path, sizeof(path), "%s/bik_gray_flag.bik", BINK_TEST_FIXTURE_DIR);
    FILE* probe = fopen(path, "rb");
    if (!probe)
        GTEST_SKIP() << "bik_gray_flag.bik not present at " << path;
    fclose(probe);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    BinkGetSummary(b, &summary);
    ASSERT_GT(summary.Width, 0);
    ASSERT_GT(summary.Height, 0);
    ASSERT_GE(summary.TotalFrames, 11)
        << "frame-10 diagnostic paths need at least 11 frames";

    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;      // 16-byte aligned, 16bpp
    void* buffer = malloc((size_t)pitch * h);
    ASSERT_NE(buffer, (void*)NULL);

    for (int i = 0; i < summary.TotalFrames; i++) {
        ASSERT_EQ(BinkDoFrame(b), 0) << "frame " << i << " DoFrame failed";
        ASSERT_EQ(b->LastDecoded, i)
            << "frame " << i << " not decoded (FrameNum=" << b->FrameNum << ")";
        // Real dirty-rect count (orig parity): 0..8 — keyframes report 1,
        // inter frames report however many splits the changed blocks need.
        s32 nr = BinkGetRects(b, 0);
        ASSERT_GE(nr, 0) << "frame " << i;
        ASSERT_LE(nr, 8) << "frame " << i;
        s32 r = BinkCopyToBuffer(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        ASSERT_TRUE(r == 0 || r == 1) << "frame " << i << " copy=" << r;
        BinkNextFrame(b);
    }

    free(buffer);
    BinkClose(b);
}

#include <windows.h>
#include "../include/bink_log.h"

TEST(Video, LogEnabledDecodeRunsEveryLogSite) {
    char path[512];
    snprintf(path, sizeof(path), "%s/bik_gray_flag.bik", BINK_TEST_FIXTURE_DIR);
    FILE* probe = fopen(path, "rb");
    if (!probe)
        GTEST_SKIP() << "bik_gray_flag.bik not present at " << path;
    fclose(probe);

    SetEnvironmentVariableA("BINK_LOG", "1");
    BinkFreeGlobals();
    bink_log_init();
    SetEnvironmentVariableA("BINK_LOG", NULL);
    EXPECT_NE(g_binkLog, (FILE*)NULL) << "BINK_LOG=1 must open bink.log";

    HBINK b = BinkOpen(path, 0);
    EXPECT_NE(b, (HBINK)NULL);

    if (b) {
        BINKSUMMARY summary;
        memset(&summary, 0, sizeof(summary));
        BinkGetSummary(b, &summary);
        const int w = summary.Width, h = summary.Height;
        const int pitch = (w * 2 + 15) & ~15;
        void* buffer = malloc((size_t)pitch * h);
        if (buffer) {
            for (int i = 0; i < summary.TotalFrames; i++) {
                EXPECT_EQ(BinkDoFrame(b), 0) << "frame " << i;
                BinkGetRects(b, 0);
                BinkCopyToBuffer(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
                BinkNextFrame(b);
            }
            free(buffer);
        }
        BinkClose(b);
    }

    BinkFreeGlobals();
    EXPECT_EQ(g_binkLog, (FILE*)NULL) << "BinkFreeGlobals must close the log";
}

// ============================================================================
// BinkGetRects flag gates (binkw32.c:3546-3549): BINKFROMMEMORY bails before
// anything else, the skipped-status gate (u[217]) returns 0 ahead of the
// count cache, and flag 0x80000 lifts that gate so the cache answers.
// ============================================================================

TEST(Video, GetRectsSkipStatusGateReturnsZeroUnlessFlagged) {
    char path[512];
    snprintf(path, sizeof(path), "%s/bik_gray_flag.bik", BINK_TEST_FIXTURE_DIR);
    FILE* probe = fopen(path, "rb");
    if (!probe)
        GTEST_SKIP() << "bik_gray_flag.bik not present at " << path;
    fclose(probe);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    u32* u = (u32*)b;
    u[45] = 7;                       // count cache primed
    u[217] = 1;                      // skipped status set

    EXPECT_EQ(BinkGetRects(b, 0x4000000), 0) << "BINKFROMMEMORY gate first";
    EXPECT_EQ(BinkGetRects(b, 0), 0) << "u[217] gate fires before the cache";
    EXPECT_EQ(BinkGetRects(b, 0x80000), 7) << "0x80000 lifts the gate";
    u[217] = 0;
    EXPECT_EQ(BinkGetRects(b, 0), 7) << "cache answer with the gate clear";

    BinkClose(b);
}

// ============================================================================
// BinkGetRects emit scale (binkw32.c:3603-3610): a BINKWIDTHDOUBLING open
// lands 0x40000000 in u[159] through the main BinkCopyToBuffer latch, the
// emit loop then doubles x/w AND y/h, and the LABEL_37 clamps fold the
// result back into the handle's unpadded W/H (w == W for a full-frame rect
// whether or not the handle itself was doubled).
// ============================================================================

TEST(Video, GetRectsScaleWidthDoublingDoublesAndClamps) {
    char path[512];
    snprintf(path, sizeof(path), "%s/bik_gray_flag.bik", BINK_TEST_FIXTURE_DIR);
    FILE* probe = fopen(path, "rb");
    if (!probe)
        GTEST_SKIP() << "bik_gray_flag.bik not present at " << path;
    fclose(probe);

    HBINK b = BinkOpen(path, BINKWIDTHDOUBLING);
    ASSERT_NE(b, (HBINK)NULL);

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    BinkGetSummary(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = malloc((size_t)pitch * h);
    ASSERT_NE(buffer, (void*)NULL);

    ASSERT_EQ(BinkDoFrame(b), 0);
    // Main copy path latches (OpenFlags & 0x70030000) | copyFlags into
    // u[159] — GetRects reads that back as its emit scale.
    s32 cr = BinkCopyToBuffer(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
    ASSERT_TRUE(cr == 0 || cr == 1) << "copy=" << cr;

    s32 nr = BinkGetRects(b, 0);      // cache miss -> emit loop, scale 0x4
    EXPECT_EQ(nr, 1) << "keyframe bounding box is one rect";

    u32* u = (u32*)b;
    EXPECT_EQ(u[13], 0u) << "doubled x of the full-frame rect";
    EXPECT_EQ(u[15], u[0]) << "doubled+clamped w == handle W";
    EXPECT_EQ(u[14], 0u) << "doubled y of the full-frame rect";
    EXPECT_EQ(u[16], u[1]) << "doubled+clamped h == handle H";

    free(buffer);
    BinkClose(b);
}
