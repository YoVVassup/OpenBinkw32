// ============================================================================
// test_scale_switch.cpp — COPY2X scaling switch (orig BinkOpen / BinkCopyToBuffer)
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../include/binkw32.h"

extern "C" {
void blit_init_tables(void);
void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);
}

namespace {

void CreateScaleBik(const char* path, u32 width, u32 height, u32 numFrames) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);
    u32 fileSize = 40 + (numFrames + 1) * 4;
    u32 largestFrame = 1024;
    u32 frameRate = 30;
    u32 frameRateDiv = 1;
    u32 numTracks = 0;
    u32 flags = 0;
    fwrite(&fileSize, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&largestFrame, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&width, 4, 1, f);
    fwrite(&height, 4, 1, f);
    fwrite(&frameRate, 4, 1, f);
    fwrite(&frameRateDiv, 4, 1, f);
    fwrite(&flags, 4, 1, f);
    fwrite(&numTracks, 4, 1, f);
    for (u32 i = 0; i <= numFrames; i++) {
        u32 off = (i == 0) ? 0 : (u32)(i * 256);
        fwrite(&off, 4, 1, f);
    }
    fclose(f);
}

struct ModeSize { u32 openMode; u32 w; u32 h; };

const ModeSize kModeSizes[] = {
    {0, 320, 240},
    {1, 320, 480},
    {2, 320, 480},
    {3, 640, 240},
    {4, 640, 480},
    {5, 640, 480},
    {6, 320, 240},
    {7, 320, 240},
};

const int kBlitMode[8][8] = {
    {0, 1, 2, 3, 4, 5, 6, 7},
    {1, 1, 3, 3, 5, 5, 7, 7},
    {2, 3, 2, 3, 6, 7, 6, 7},
    {3, 3, 3, 3, 7, 7, 7, 7},
    {4, 5, 6, 7, 4, 5, 6, 7},
    {5, 5, 7, 7, 5, 5, 7, 7},
    {6, 7, 6, 7, 6, 7, 6, 7},
    {0, 1, 2, 3, 4, 5, 6, 7},
};

// Neutral chroma (U=V=128) turns the 10q YUV->RGB law into a pure luma ramp,
// so a Y plane of 0,32,64,...,224 yields eight distinct grey colours. These
// eight words are the golden values the layout tests below assert against.
const u32 kGrey[8] = {
    0x00000000u, 0x00121212u, 0x00373737u, 0x005D5D5Du,
    0x00828282u, 0x00A7A7A7u, 0x00CCCCCCu, 0x00F2F2F2u };

const u32 kSentinel = 0xABABABABu;

// Native 4x2 source: row 0 = kGrey[0..3], row 1 = kGrey[4..7].
struct BlitFixture {
    BINKSTRUCT b;
    u8 ypl[8];
    u8 upl[4];
    u8 vpl[4];
};

void InitFixture(BlitFixture* f, u32 openMode) {
    static const u8 yrow0[4] = {0, 32, 64, 96};
    static const u8 yrow1[4] = {128, 160, 192, 224};
    // Scaled handle dimensions for a native 4x2 frame - what bink_container_open
    // leaves in Width/Height. The helpers must recover 4x2 from these.
    static const u32 sw[8] = {4, 4, 4, 8, 8, 8, 4, 4};
    static const u32 sh[8] = {2, 4, 4, 2, 4, 4, 2, 2};
    memset(f, 0, sizeof(*f));
    memcpy(f->ypl, yrow0, 4);
    memcpy(f->ypl + 4, yrow1, 4);
    memset(f->upl, 128, sizeof(f->upl));
    memset(f->vpl, 128, sizeof(f->vpl));
    f->b.OpenFlags = openMode << 28;
    f->b.Width = sw[openMode];
    f->b.Height = sh[openMode];
    f->b.yStride = 4;
    f->b.uvStride = 2;
    f->b.YPlane = f->ypl;
    f->b.UPlane = f->upl;
    f->b.VPlane = f->vpl;
}

void FillSentinel(u32* buf, size_t nwords) {
    for (size_t i = 0; i < nwords; i++) buf[i] = kSentinel;
}

void ExpectRow(const u32* buf, int row, int pitchBytes,
               const u32* want, int n, const char* what) {
    const u32* p = (const u32*)((const u8*)buf + row * pitchBytes);
    for (int c = 0; c < n; c++)
        ASSERT_EQ(p[c], want[c]) << what << " row " << row << " col " << c;
}

void ExpectSentinelRow(const u32* buf, int row, int pitchBytes,
                       int n, const char* what) {
    const u32* p = (const u32*)((const u8*)buf + row * pitchBytes);
    for (int c = 0; c < n; c++)
        ASSERT_EQ(p[c], kSentinel) << what << " row " << row << " col " << c;
}

}  // namespace

// ---------------------------------------------------------------------------
// Effective-mode derivation
// ---------------------------------------------------------------------------

TEST(ScaleSwitch, OpenModeSevenIsAliasForZero) {
    EXPECT_EQ(bink_scale_open_mode(0u << 28), 0u);
    for (u32 m = 1; m <= 6; m++) EXPECT_EQ(bink_scale_open_mode(m << 28), m);
    EXPECT_EQ(bink_scale_open_mode(7u << 28), 0u);
    EXPECT_EQ(bink_scale_open_mode(8u << 28), 0u);
    EXPECT_EQ(bink_scale_open_mode(15u << 28), 0u);
}

TEST(ScaleSwitch, OpenModeIgnoresLowBits) {
    EXPECT_EQ(bink_scale_open_mode(0x0000000Au), 0u);
    EXPECT_EQ(bink_scale_open_mode(0x4000000Au), 4u);
    EXPECT_EQ(bink_scale_open_mode(0xFFFFFFFFu), 0u);
}

TEST(ScaleSwitch, BlitModeIsOpenOrCopy) {
    for (int om = 0; om < 8; om++) {
        for (int cm = 0; cm < 8; cm++) {
            BINKSTRUCT b;
            memset(&b, 0, sizeof(b));
            b.OpenFlags = (u32)om << 28;
            u32 copyFlags = 0x0000000Au | ((u32)cm << 28);
            EXPECT_EQ(bink_scale_blit_mode(&b, copyFlags), (u32)kBlitMode[om][cm])
                << "open=" << om << " copy=" << cm;
        }
    }
}

TEST(ScaleSwitch, BlitModeSevenFallsBackToIdentity) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.OpenFlags = 0;
    EXPECT_EQ(bink_scale_blit_mode(&b, 7u << 28), 7u);
    b.OpenFlags = 1u << 28;
    EXPECT_EQ(bink_scale_blit_mode(&b, 6u << 28), 7u);
}

TEST(ScaleSwitch, NativeSizeUnscalesOpenMode) {
    for (int i = 0; i < 8; i++) {
        BINKSTRUCT b;
        memset(&b, 0, sizeof(b));
        b.OpenFlags = kModeSizes[i].openMode << 28;
        b.Width = kModeSizes[i].w;
        b.Height = kModeSizes[i].h;
        EXPECT_EQ(bink_native_w(&b), 320u) << "mode " << kModeSizes[i].openMode;
        EXPECT_EQ(bink_native_h(&b), 240u) << "mode " << kModeSizes[i].openMode;
    }
}

TEST(ScaleSwitch, NativeSizeIsHandleSizeWhenNoScaling) {
    BINKSTRUCT b;
    memset(&b, 0, sizeof(b));
    b.OpenFlags = 0;
    b.Width = 320;
    b.Height = 240;
    EXPECT_EQ(bink_native_w(&b), 320u);
    EXPECT_EQ(bink_native_h(&b), 240u);
}

TEST(ScaleSwitch, BinkOpenReportsScaledDimensions) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_scale_open.bik");
    CreateScaleBik(path, 320, 240, 3);

    for (int i = 0; i < 8; i++) {
        HBINK bink = BinkOpen(path, kModeSizes[i].openMode << 28);
        ASSERT_NE(bink, (HBINK)NULL) << "mode " << kModeSizes[i].openMode;
        EXPECT_EQ(bink->Width, kModeSizes[i].w) << "mode " << kModeSizes[i].openMode;
        EXPECT_EQ(bink->Height, kModeSizes[i].h) << "mode " << kModeSizes[i].openMode;
        EXPECT_EQ(bink_native_w(bink), 320u) << "mode " << kModeSizes[i].openMode;
        EXPECT_EQ(bink_native_h(bink), 240u) << "mode " << kModeSizes[i].openMode;
        BinkClose(bink);
    }
    DeleteFileA(path);
}

TEST(ScaleSwitch, SummaryFollowsScaledDimensions) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_scale_summary.bik");
    CreateScaleBik(path, 320, 240, 3);

    HBINK bink = BinkOpen(path, 3u << 28);
    ASSERT_NE(bink, (HBINK)NULL);
    BINKSUMMARY summary;
    BinkGetSummary(bink, &summary);
    EXPECT_EQ(summary.Width, 640);
    EXPECT_EQ(summary.Height, 240);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(ScaleSwitch, ZeroFlagsKeepNativeDimensions) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_scale_zero.bik");
    CreateScaleBik(path, 320, 240, 3);

    HBINK bink = BinkOpen(path, 0x0000000Au);
    ASSERT_NE(bink, (HBINK)NULL);
    EXPECT_EQ(bink->Width, 320u);
    EXPECT_EQ(bink->Height, 240u);
    EXPECT_EQ(bink_scale_blit_mode(bink, 0x0000000Au), 0u);
    BinkClose(bink);
    DeleteFileA(path);
}

// ---------------------------------------------------------------------------
// Nearest-neighbour layout: dense (mode 0/1/3/4) and field (mode 2/5/6)
// ---------------------------------------------------------------------------

TEST(ScaleSwitch, Mode0AndSevenCopyNativeFrameDensely) {
    BlitFixture f;
    static u32 buf[4 * 4];
    const u32 row0[4] = {kGrey[0], kGrey[1], kGrey[2], kGrey[3]};
    const u32 row1[4] = {kGrey[4], kGrey[5], kGrey[6], kGrey[7]};
    blit_init_tables();

    for (u32 mode : {0u, 7u}) {
        InitFixture(&f, mode);
        FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
        bink_blit_to_buffer(&f.b, buf, 4 * 4, 2, 0, 0, BINKSURFACE32);
        ExpectRow(buf, 0, 16, row0, 4, "mode0 row0");
        ExpectRow(buf, 1, 16, row1, 4, "mode0 row1");
    }
}

TEST(ScaleSwitch, Mode1DoublesEverySourceRowDensely) {
    BlitFixture f;
    static u32 buf[4 * 4];
    const u32 row0[4] = {kGrey[0], kGrey[1], kGrey[2], kGrey[3]};
    const u32 row1[4] = {kGrey[4], kGrey[5], kGrey[6], kGrey[7]};
    InitFixture(&f, 1);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 4 * 4, 4, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 16, row0, 4, "mode1 row0");
    ExpectRow(buf, 1, 16, row0, 4, "mode1 row1");
    ExpectRow(buf, 2, 16, row1, 4, "mode1 row2");
    ExpectRow(buf, 3, 16, row1, 4, "mode1 row3");
}

TEST(ScaleSwitch, Mode2DoublesHeightButLeavesOddRowsUntouched) {
    BlitFixture f;
    static u32 buf[4 * 4];
    const u32 row0[4] = {kGrey[0], kGrey[1], kGrey[2], kGrey[3]};
    const u32 row1[4] = {kGrey[4], kGrey[5], kGrey[6], kGrey[7]};
    InitFixture(&f, 2);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 4 * 4, 4, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 16, row0, 4, "mode2 even0");
    ExpectSentinelRow(buf, 1, 16, 4, "mode2 odd1");
    ExpectRow(buf, 2, 16, row1, 4, "mode2 even2");
    ExpectSentinelRow(buf, 3, 16, 4, "mode2 odd3");
}

TEST(ScaleSwitch, Mode3DoublesWidthDensely) {
    BlitFixture f;
    static u32 buf[8 * 2];
    const u32 row0[8] = {kGrey[0], kGrey[0], kGrey[1], kGrey[1],
                         kGrey[2], kGrey[2], kGrey[3], kGrey[3]};
    const u32 row1[8] = {kGrey[4], kGrey[4], kGrey[5], kGrey[5],
                         kGrey[6], kGrey[6], kGrey[7], kGrey[7]};
    InitFixture(&f, 3);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 8 * 4, 2, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 32, row0, 8, "mode3 row0");
    ExpectRow(buf, 1, 32, row1, 8, "mode3 row1");
}

TEST(ScaleSwitch, Mode4DoublesBothAxesDensely) {
    BlitFixture f;
    static u32 buf[8 * 4];
    const u32 even0[8] = {kGrey[0], kGrey[0], kGrey[1], kGrey[1],
                          kGrey[2], kGrey[2], kGrey[3], kGrey[3]};
    const u32 even1[8] = {kGrey[4], kGrey[4], kGrey[5], kGrey[5],
                          kGrey[6], kGrey[6], kGrey[7], kGrey[7]};
    InitFixture(&f, 4);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 8 * 4, 4, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 32, even0, 8, "mode4 row0");
    ExpectRow(buf, 1, 32, even0, 8, "mode4 row1");
    ExpectRow(buf, 2, 32, even1, 8, "mode4 row2");
    ExpectRow(buf, 3, 32, even1, 8, "mode4 row3");
}

TEST(ScaleSwitch, Mode5DoublesBothAxesButLeavesOddRowsUntouched) {
    BlitFixture f;
    static u32 buf[8 * 4];
    const u32 even0[8] = {kGrey[0], kGrey[0], kGrey[1], kGrey[1],
                          kGrey[2], kGrey[2], kGrey[3], kGrey[3]};
    const u32 even1[8] = {kGrey[4], kGrey[4], kGrey[5], kGrey[5],
                          kGrey[6], kGrey[6], kGrey[7], kGrey[7]};
    InitFixture(&f, 5);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 8 * 4, 4, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 32, even0, 8, "mode5 even0");
    ExpectSentinelRow(buf, 1, 32, 8, "mode5 odd1");
    ExpectRow(buf, 2, 32, even1, 8, "mode5 even2");
    ExpectSentinelRow(buf, 3, 32, 8, "mode5 odd3");
}

TEST(ScaleSwitch, Mode6CopiesOnlyEvenSourceRows) {
    BlitFixture f;
    static u32 buf[4 * 4];
    const u32 row0[4] = {kGrey[0], kGrey[1], kGrey[2], kGrey[3]};
    InitFixture(&f, 6);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    // Native height stays 2, so the field covers rows 0..1 and only the even
    // source row is copied.
    bink_blit_to_buffer(&f.b, buf, 4 * 4, 4, 0, 0, BINKSURFACE32);
    ExpectRow(buf, 0, 16, row0, 4, "mode6 even src0");
    ExpectSentinelRow(buf, 1, 16, 4, "mode6 odd src1");
    ExpectSentinelRow(buf, 2, 16, 4, "mode6 beyond span");
    ExpectSentinelRow(buf, 3, 16, 4, "mode6 beyond span");
}

TEST(ScaleSwitch, CopyFlagsOverrideOpenModeViaEffectiveOr) {
    BlitFixture f;
    static u32 buf[8 * 4];
    const u32 even0[8] = {kGrey[0], kGrey[0], kGrey[1], kGrey[1],
                          kGrey[2], kGrey[2], kGrey[3], kGrey[3]};
    // Open mode 0, copy mode 3 -> effective 3 (width doubling).
    InitFixture(&f, 0);
    FillSentinel(buf, sizeof(buf) / sizeof(buf[0]));
    blit_init_tables();
    bink_blit_to_buffer(&f.b, buf, 8 * 4, 2, 0, 0, BINKSURFACE32 | (3u << 28));
    ExpectRow(buf, 0, 32, even0, 8, "copy3 row0");
}
