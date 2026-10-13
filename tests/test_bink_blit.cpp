// ============================================================================
// test_bink_blit.cpp — Tests for YUV to RGB blitting via BinkCopyToBuffer
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "../include/binkw32.h"

// ============================================================================
// Helper: Create minimal .bik + decode first frame
// ============================================================================

static void CreateMinimalBik(const char* path, u32 width, u32 height) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 fileSize = 4 + 40 + 4; // marker + header + 1 frame index entry
    u32 numFrames = 1;
    u32 largestFrame = 1024;
    u32 frameRate = 30, frameRateDiv = 1, flags = 0, numTracks = 0;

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

    // Write 2 frame index entries (numFrames + 1 = 2)
    u32 offset = 0;
    fwrite(&offset, 4, 1, f);
    fwrite(&offset, 4, 1, f);

    fclose(f);
}

// ============================================================================
// Tests
// ============================================================================

TEST(BinkBlit, Rgb565ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit565.bik");
    CreateMinimalBik(path, 4, 4);

    printf("File: %s\n", path);
    DWORD attr = GetFileAttributesA(path);
    printf("File exists: %d\n", attr != INVALID_FILE_ATTRIBUTES);

    HBINK bink = BinkOpen(path, 0);
    printf("BinkOpen: %p\n", bink);
    ASSERT_NE(bink, (HBINK)NULL);

    BinkDoFrame(bink);

    int pitch = (4 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    // Buffer should have been written to (not all zeros for gray fill)
    u16* pixels = (u16*)buffer;
    int allZero = 1;
    for (int i = 0; i < 16; i++) {
        if (pixels[i] != 0) { allZero = 0; break; }
    }
    // With Y=128 gray fill, pixels should NOT be all zero
    EXPECT_EQ(allZero, 0);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, Rgb24ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit24.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    int pitch = (4 * 3 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE24);
    EXPECT_EQ(result, 0);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, Rgb32ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit32.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    int pitch = (4 * 4 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE32);
    EXPECT_EQ(result, 0);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, CopyToBufferNull) {
    u8 buf[100];
    s32 result = BinkCopyToBuffer(NULL, buf, 100, 10, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);
}

TEST(BinkBlit, CopyToBufferNullBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit_null.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    s32 result = BinkCopyToBuffer(bink, NULL, 0, 0, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    BinkClose(bink);
    DeleteFileA(path);
}

// ============================================================================
// Regression: the Y=229 entry of the 565 luma table differs between the colour
// and the grayscale blit. Proven on identical content twice (bik_1.0m colour,
// 42 px at Y=229, matches only with the natural 248; bik_gray_flag grayscale,
// 34 px at Y=229, matches only with 247), and every other luma level agrees on
// both paths. A single-entry edit of g_blit_yr_gray[229] used to make
// bungie.bik diverge on 282 pixels of frame 142.
//
// With neutral chroma (U=V=128) all four chroma tables evaluate to 0, so
// r == g == b == yr and the expected RGB565 (R:15-11, G:10-5, B:4-0) is fully
// determined by yr:
//   colour Y=229: yr=248 -> (31<<11)|(62<<5)|31 = 0xFFDF
//   gray   Y=229: yr=247 -> (30<<11)|(60<<5)|30 = 0xF79E
//   Y=216 (control): yr=232 on both paths, g6=58 already even -> 0xEF5D
// ============================================================================

static u16 BlitSolid565(u8 yVal, int grayscale, const char* name) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, name);
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    EXPECT_NE(bink, (HBINK)NULL);
    if (!bink) return 0;
    BinkDoFrame(bink);

    if (grayscale) bink->BinkType |= BINKGRAYSCALE;

    // Neutral chroma keeps the chroma tables at 0 so the pixel isolates yr.
    if (bink->YPlane && bink->UPlane && bink->VPlane) {
        u32 yS = bink->yStride, uvS = bink->uvStride;
        for (u32 row = 0; row < 4 && row < bink->Height; row++)
            memset(bink->YPlane + row * yS, yVal, bink->Width);
        for (u32 row = 0; row * 2 < bink->Height && row * 2 + 1 < bink->Height; row++) {
            memset(bink->UPlane + row * uvS, 128, (bink->Width + 1) / 2);
            memset(bink->VPlane + row * uvS, 128, (bink->Width + 1) / 2);
        }
    } else {
        ADD_FAILURE() << "planes not allocated";
        BinkClose(bink);
        DeleteFileA(path);
        return 0;
    }

    int pitch = 16;                       // dstW=8 > srcW=4 => no scaling path
    u8* buffer = (u8*)calloc(1, pitch * 4);
    EXPECT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    u16 px = ((u16*)buffer)[0];
    for (int i = 1; i < 4; i++)
        EXPECT_EQ(((u16*)buffer)[i], px) << "column " << i;

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
    return px;
}

TEST(BinkBlit, Y229Uses248InColourPath) {
    EXPECT_EQ(BlitSolid565(229, 0, "test_y229_color.bik"), 0xFFDF);
}

TEST(BinkBlit, Y229Uses247InGrayscalePath) {
    EXPECT_EQ(BlitSolid565(229, 1, "test_y229_gray.bik"), 0xF79E);
}

TEST(BinkBlit, Y216IdenticalOnBothPaths) {
    u16 c = BlitSolid565(216, 0, "test_y216_color.bik");
    u16 g = BlitSolid565(216, 1, "test_y216_gray.bik");
    EXPECT_EQ(c, 0xEF5D);
    EXPECT_EQ(g, c);
}
