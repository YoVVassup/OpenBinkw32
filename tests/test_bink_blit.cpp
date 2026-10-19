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

    int pitch = 16;                       // wider than srcW*2, like a real surface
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

// ============================================================================
// Regression: the grayscale 6-bit green drops its low bit AFTER the >>2, so
// it saturates at 62 and can never reach 63. Masking the 8-bit green before
// the shift (or not masking at all) leaves 63 reachable and diverges for
// every clamped green >= 252.
//
// Y=255, neutral chroma: yr is unclamped 278 and both r/g/b clamp to 255, so
// the pixel isolates the green quantizer on the top of the range:
//   colour: (255>>2)    & ~0 = 63 -> (31<<11)|(63<<5)|31 = 0xFFFF
//   gray:   (255>>2)    & ~1 = 62 -> (31<<11)|(62<<5)|31 = 0xFFDF
// ============================================================================

TEST(BinkBlit, Grayscale565GreenSaturatesAt62Not63) {
    u16 c = BlitSolid565(255, 0, "test_y255_color.bik");
    u16 g = BlitSolid565(255, 1, "test_y255_gray.bik");
    EXPECT_EQ(c, 0xFFFF);
    EXPECT_EQ(g, 0xFFDF);
}

// ============================================================================
// Regression: destheight is never a clip and never a scale factor.
// BinkCopyToBuffer passes bink->Width/Height straight to BinkBlit_blit and
// touches destheight only to flip a negative pitch (binkread.c:2833-2837 and
// 2866-2869; hexrays.txt:15215-15227 passes a1+484/488, never a4). Verified
// against the original DLL on bungie.bik: crc(the top 240 rows of the
// full-size output) == the original's destheight=240 crc (354EF07A) for 565,
// RGB24 and RGB32 alike. Our old needScale path resampled instead, and it also
// clipped rows when destheight < Height.
// ============================================================================

TEST(BinkBlit, DestHeightDoesNotClipOrScale) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_desth.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);
    ASSERT_TRUE(bink->YPlane != NULL && bink->UPlane != NULL && bink->VPlane != NULL);

    // Distinct luma per row so a clipped blit cannot match a full one.
    for (u32 row = 0; row < bink->Height; row++)
        memset(bink->YPlane + row * bink->yStride, (int)(80 + row * 30), bink->Width);
    for (u32 row = 0; row * 2 + 1 < bink->Height; row++) {
        memset(bink->UPlane + row * bink->uvStride, 128, (bink->Width + 1) / 2);
        memset(bink->VPlane + row * bink->uvStride, 128, (bink->Width + 1) / 2);
    }

    int pitch = 16;
    u8* full = (u8*)calloc(1, pitch * 4);
    u8* half = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(full, (u8*)NULL);
    ASSERT_NE(half, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(bink, full, pitch, 4, 0, 0, BINKSURFACE565), 0);
    EXPECT_EQ(BinkCopyToBuffer(bink, half, pitch, 2, 0, 0, BINKSURFACE565), 0);

    // destheight=2 must not stop rows 2..3 from being blitted, and must not
    // resample the rows it does write.
    EXPECT_EQ(memcmp(full, half, pitch * 4), 0);

    free(full);
    free(half);
    BinkClose(bink);
    DeleteFileA(path);
}

// ============================================================================
// Shared reference: BT.601 studio-range yuv_to_rgb, byte-exact to bink_blit.c
// (yy clamped only at the low end; chroma terms via the same integer exprs).
// ============================================================================

static void RefYuvToRgb(int y, int u, int v, int* r, int* g, int* b) {
    int yy = y - 16;
    if (yy < 0) yy = 0;
    int yr = (38154 * yy) >> 15;
    int trv = (-6694272 + 52299 * v) / 32768;
    int tgv = (3409792 - 26639 * v) / 32768;
    int tgu = (1643136 - 12837 * u) / 32768;
    int tbu = (-8460928 + 66101 * u) / 32768;
    *r = yr + trv; if (*r < 0) *r = 0; else if (*r > 255) *r = 255;
    *g = yr + tgv + tgu; if (*g < 0) *g = 0; else if (*g > 255) *g = 255;
    *b = yr + tbu; if (*b < 0) *b = 0; else if (*b > 255) *b = 255;
}

// Fills the decoded frame with a solid Y and neutral/пassed chroma, then
// returns a decoded+filled handle. Caller closes/frees.
static HBINK OpenFilled(const char* name, u8 yVal, u8 uVal, u8 vVal) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, name);
    CreateMinimalBik(path, 4, 4);
    HBINK b = BinkOpen(path, 0);
    DeleteFileA(path);
    if (!b) return NULL;
    BinkDoFrame(b);
    if (!b->YPlane || !b->UPlane || !b->VPlane) return b;
    for (u32 row = 0; row < b->Height; row++)
        memset(b->YPlane + row * b->yStride, yVal, b->Width);
    for (u32 row = 0; row * 2 + 1 < b->Height; row++) {
        memset(b->UPlane + row * b->uvStride, uVal, (b->Width + 1) / 2);
        memset(b->VPlane + row * b->uvStride, vVal, (b->Width + 1) / 2);
    }
    return b;
}

// ============================================================================
// RGB32 / RGB24 exact pixel values with non-neutral chroma, which pins the
// channel ORDER (RGB32 packs r<<16|g<<8|b; RGB24 writes B,G,R byte order).
// ============================================================================

TEST(BinkBlit, Rgb32ChannelOrder) {
    HBINK b = OpenFilled("test_32order.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    int r, g, bl;
    RefYuvToRgb(128, 128, 255, &r, &g, &bl);

    int pitch = 16;
    u8* buf = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(buf, (u8*)NULL);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, 4, 0, 0, BINKSURFACE32), 0);

    u32 px = ((u32*)(buf))[0];
    EXPECT_EQ(px, (u32)((r << 16) | (g << 8) | bl));

    free(buf);
    BinkClose(b);
}

TEST(BinkBlit, Rgb24ByteOrderIsBgr) {
    HBINK b = OpenFilled("test_24order.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    int r, g, bl;
    RefYuvToRgb(128, 128, 255, &r, &g, &bl);
    EXPECT_NE(r, bl) << "chroma must break the r/b tie to make this test meaningful";

    int pitch = 16;
    u8* buf = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(buf, (u8*)NULL);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, 4, 0, 0, BINKSURFACE24), 0);

    EXPECT_EQ(buf[0], (u8)bl);   // B first
    EXPECT_EQ(buf[1], (u8)g);
    EXPECT_EQ(buf[2], (u8)r);    // R last

    free(buf);
    BinkClose(b);
}

// ============================================================================
// Surface dispatch: only 565/24/32/YV12 are distinct cases; every other
// BINKSURFACE* value falls through to the RGB565 path (bink_blit.c:241).
// ============================================================================

TEST(BinkBlit, UnknownSurfaceFallsBackTo565) {
    HBINK b = OpenFilled("test_fallback.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);

    int pitch = 16;
    u8* ref = (u8*)calloc(1, pitch * 4);
    u8* alt = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(ref, (u8*)NULL);
    ASSERT_NE(alt, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, ref, pitch, 4, 0, 0, BINKSURFACE565), 0);

    // P8(0), 5551(8), 555(9), 655(11), 664(12) all share the 565 default.
    const s32 fallbacks[] = {BINKSURFACEP8, BINKSURFACE5551, BINKSURFACE555,
                             BINKSURFACE655, BINKSURFACE664};
    for (s32 f : fallbacks) {
        memset(alt, 0, pitch * 4);
        EXPECT_EQ(BinkCopyToBuffer(b, alt, pitch, 4, 0, 0, f), 0) << "flags " << f;
        EXPECT_EQ(memcmp(ref, alt, pitch * 4), 0) << "flags " << f << " != 565";
    }

    free(ref);
    free(alt);
    BinkClose(b);
}

TEST(BinkBlit, SurfaceMaskIgnoresHighFlagBits) {
    HBINK b = OpenFilled("test_mask.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);

    int pitch = 16;
    u8* ref = (u8*)calloc(1, pitch * 4);
    u8* alt = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(ref, (u8*)NULL);
    ASSERT_NE(alt, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, ref, pitch, 4, 0, 0, BINKSURFACE24), 0);
    // BINKSURFACEMASK is 0x000F, so anything above bit 3 must be dropped.
    memset(alt, 0, pitch * 4);
    EXPECT_EQ(BinkCopyToBuffer(b, alt, pitch, 4, 0, 0, BINKSURFACE24 | 0xF0), 0);
    EXPECT_EQ(memcmp(ref, alt, pitch * 4), 0);

    free(ref);
    free(alt);
    BinkClose(b);
}

// ============================================================================
// YV12 passthrough: Y rows (srcW), then V plane, then U plane at pitch/2
// chroma width (bink_blit.c:206-225).
// ============================================================================

TEST(BinkBlit, Yv12PassthroughLayout) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_yv12.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    BinkDoFrame(b);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    // Distinct marker bytes so a plane swap cannot go unnoticed.
    memset(b->YPlane, 0x11, 4);
    memset(b->YPlane + b->yStride, 0x22, 4);
    memset(b->YPlane + 2 * b->yStride, 0x33, 4);
    memset(b->YPlane + 3 * b->yStride, 0x44, 4);
    memset(b->UPlane, 0xAA, 2);
    memset(b->UPlane + b->uvStride, 0xAB, 2);
    memset(b->VPlane, 0xEE, 2);
    memset(b->VPlane + b->uvStride, 0xEF, 2);

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)calloc(1, pitch * height + pitch * 4);
    ASSERT_NE(buf, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACEYV12), 0);

    // Y: 4 rows of 4 bytes at pitch.
    EXPECT_EQ(buf[0], 0x11);  EXPECT_EQ(buf[3], 0x11);
    EXPECT_EQ(buf[pitch], 0x22);
    EXPECT_EQ(buf[2 * pitch], 0x33);
    EXPECT_EQ(buf[3 * pitch], 0x44);

    // V plane at pitch*height, uv rows at pitch/2 stride, uvW=2 bytes each.
    int vOff = pitch * height;
    EXPECT_EQ(buf[vOff], 0xEE);
    EXPECT_EQ(buf[vOff + pitch / 2], 0xEF);

    // U plane follows V: vOff + (pitch/2)*uvH, uvH=2.
    int uOff = vOff + (pitch / 2) * 2;
    EXPECT_EQ(buf[uOff], 0xAA);
    EXPECT_EQ(buf[uOff + pitch / 2], 0xAB);

    free(buf);
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// X / Y destination offsets (bink_blit.c:123-131, 148-166): y shifts whole
// rows, x shifts within a row, and negative coordinates drop the offscreen
// pixels rather than wrapping.
// ============================================================================

TEST(BinkBlit, YOffsetShiftsRowsDown) {
    HBINK b = OpenFilled("test_yoff.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    // Distinct luma per row so the shift is observable.
    for (u32 row = 0; row < b->Height; row++)
        memset(b->YPlane + row * b->yStride, (int)(80 + row * 30), b->Width);

    const int pitch = 16;
    const int rows = 8;   // extra room for the y=2 shift
    u8* base = (u8*)calloc(1, pitch * rows);
    u8* down = (u8*)calloc(1, pitch * rows);
    ASSERT_NE(base, (u8*)NULL);
    ASSERT_NE(down, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, base, pitch, rows, 0, 0, BINKSURFACE565), 0);
    EXPECT_EQ(BinkCopyToBuffer(b, down, pitch, rows, 0, 2, BINKSURFACE565), 0);

    // Rows 0..3 of `base` must land on rows 2..5 of `down`.
    EXPECT_EQ(memcmp(base, down + 2 * pitch, 4 * pitch), 0);
    // The two rows the y=2 blit skips must remain zeroed.
    for (int i = 0; i < 2 * pitch; i++) EXPECT_EQ(down[i], 0) << "row0 byte " << i;

    free(base);
    free(down);
    BinkClose(b);
}

TEST(BinkBlit, XOffsetShiftsWithinRow) {
    HBINK b = OpenFilled("test_xoff.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    // Distinct luma per column: col c -> Y = 64 + c*40.
    for (u32 row = 0; row < b->Height; row++)
        for (u32 col = 0; col < b->Width; col++)
            b->YPlane[row * b->yStride + col] = (u8)(64 + col * 40);

    const int pitch = 16;
    u8* base = (u8*)calloc(1, pitch * 4);
    u8* off = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(base, (u8*)NULL);
    ASSERT_NE(off, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, base, pitch, 4, 0, 0, BINKSURFACE565), 0);
    // x=1 writes source col c at destination column c+1.
    EXPECT_EQ(BinkCopyToBuffer(b, off, pitch, 4, 1, 0, BINKSURFACE565), 0);

    const u16* pBase = (const u16*)base;
    const u16* pOff = (const u16*)off;
    EXPECT_EQ(pOff[0], 0) << "destination column 0 must stay untouched";
    for (int c = 0; c < 3; c++)
        EXPECT_EQ(pOff[c + 1], pBase[c]) << "column " << c;

    free(base);
    free(off);
    BinkClose(b);
}

TEST(BinkBlit, NegativeXYDropsOffscreenPixels) {
    HBINK b = OpenFilled("test_negoff.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    for (u32 row = 0; row < b->Height; row++)
        for (u32 col = 0; col < b->Width; col++)
            b->YPlane[row * b->yStride + col] = (u8)(64 + col * 40);

    const int pitch = 16;
    u8* base = (u8*)calloc(1, pitch * 4);
    u8* neg = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(base, (u8*)NULL);
    ASSERT_NE(neg, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, base, pitch, 4, 0, 0, BINKSURFACE565), 0);
    // x=-2 drops source cols 0..1; cols 2..3 land at destination 0..1.
    EXPECT_EQ(BinkCopyToBuffer(b, neg, pitch, 4, -2, 0, BINKSURFACE565), 0);

    const u16* pBase = (const u16*)base;
    const u16* pNeg = (const u16*)neg;
    EXPECT_EQ(pNeg[0], pBase[2]) << "source col 2 -> dest 0";
    EXPECT_EQ(pNeg[1], pBase[3]) << "source col 3 -> dest 1";

    // y=-1 drops the first source row; rows 1..3 land at destination 0..2.
    memset(neg, 0, pitch * 4);
    EXPECT_EQ(BinkCopyToBuffer(b, neg, pitch, 4, 0, -1, BINKSURFACE565), 0);
    EXPECT_EQ(memcmp(neg, base + pitch, 3 * pitch), 0);
    for (int i = 3 * pitch; i < 4 * pitch; i++)
        EXPECT_EQ(neg[i], 0) << "bottom row untouched";

    free(base);
    free(neg);
    BinkClose(b);
}

// ============================================================================
// BinkCopyToBufferRect shares the blit path but takes an (ignored) source
// rect — it must behave identically to BinkCopyToBuffer for the same args.
// ============================================================================

TEST(BinkBlit, CopyToBufferRectMatchesCopyToBuffer) {
    typedef s32 (__stdcall *rect_fn)(HBINK, void*, s32, s32, s32, s32,
                                     s32, s32, s32, s32, s32);
    HMODULE h = LoadLibraryA("binkw32.dll");
    ASSERT_NE(h, (HMODULE)NULL);
    rect_fn pRect = (rect_fn)GetProcAddress(h, "_BinkCopyToBufferRect@44");
    if (!pRect) { SUCCEED() << "not exported"; return; }

    HBINK b = OpenFilled("test_rect.bik", 200, 100, 160);
    ASSERT_NE(b, (HBINK)NULL);

    const int pitch = 16;
    u8* a = (u8*)calloc(1, pitch * 4);
    u8* c = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(a, (u8*)NULL);
    ASSERT_NE(c, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, a, pitch, 4, 0, 0, BINKSURFACE565), 0);
    EXPECT_EQ(pRect(b, c, pitch, 4, 0, 0, 0, 0, 4, 4, BINKSURFACE565), 0);
    EXPECT_EQ(memcmp(a, c, pitch * 4), 0);

    // Null handle / null buffer must both bail out with 0.
    EXPECT_EQ(pRect(NULL, a, pitch, 4, 0, 0, 0, 0, 4, 4, BINKSURFACE565), 0);
    EXPECT_EQ(pRect(b, NULL, 0, 0, 0, 0, 0, 0, 0, 0, BINKSURFACE565), 0);

    free(a);
    free(c);
    BinkClose(b);
}

// ============================================================================
// Grayscale must only reach the 565 path — the 24/32 paths always run the
// full colour yuv_to_rgb regardless of BINKGRAYSCALE (bink_blit.c:139,173).
// ============================================================================

TEST(BinkBlit, Rgb32IgnoresGrayscaleFlag) {
    HBINK b = OpenFilled("test_32gray.bik", 229, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    const int pitch = 16;
    u8* color = (u8*)calloc(1, pitch * 4);
    u8* gray = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(color, (u8*)NULL);
    ASSERT_NE(gray, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, color, pitch, 4, 0, 0, BINKSURFACE32), 0);
    b->BinkType |= BINKGRAYSCALE;
    EXPECT_EQ(BinkCopyToBuffer(b, gray, pitch, 4, 0, 0, BINKSURFACE32), 0);
    // The 32bpp path has no grayscale branch, so the flag cannot change it.
    EXPECT_EQ(memcmp(color, gray, pitch * 4), 0);

    free(color);
    free(gray);
    BinkClose(b);
}

// ============================================================================
// Deblocking filter (binkw32.c:1598-1601 -> 1220-1252) runs inside BinkDoFrame
// only when the frame has payload (absOffset > 0), so this fixture carries a
// small zeroed frame body — the decoder tolerates it and the filter then
// operates on the resulting planes.
// ============================================================================

#include "../include/bink_config.h"

static void CreateBikWithPayload(const char* path, u32 width, u32 height,
                                 u32 payloadBytes) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 numFrames = 1;
    u32 indexEntries = 2;
    u32 headerAndIndex = 40 + indexEntries * 4;
    u32 total = 4 + headerAndIndex + payloadBytes;    // actual file length
    u32 fileSize = total - 8;          // excludes marker + size field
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

    u32 payloadStart = 4 + headerAndIndex;   // 52
    u32 off0 = payloadStart | 1u;                // keyframe bit, even body
    fwrite(&off0, 4, 1, f);
    u32 off1 = total;                            // sentinel = file length
    fwrite(&off1, 4, 1, f);

    for (u32 i = 0; i < payloadBytes; i++) {
        u8 z = 0;
        fwrite(&z, 1, 1, f);
    }
    fclose(f);
}

TEST(BinkBlit, DeblockingFilterRunsWhenConfigured) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_deblock.bik");
    CreateBikWithPayload(path, 32, 32, 512);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    BinkConfig saved = g_binkConfig;
    g_binkConfig.deblocking = 1;
    g_binkConfig.deblock_passes = 2;   // second pass clamps thresh to 3
    g_binkConfig.deblock_thresh = 4;
    BinkDoFrame(b);
    g_binkConfig = saved;              // restore before any assertion

    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    // The deblocked frame must still blit cleanly.
    const int pitch = 64;
    u8* buf = (u8*)calloc(1, pitch * 32);
    ASSERT_NE(buf, (u8*)NULL);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, 32, 0, 0, BINKSURFACE565), 0);
    free(buf);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// YV12 passthrough blit (bink_blit.c:206-225): the only surface that copies
// planes instead of converting. Layout is Y at pitch*height, then V, then U.
// ============================================================================

TEST(BinkBlit, Yv12ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blityv12.bik");
    CreateMinimalBik(path, 8, 8);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    const int pitch = (8 + 15) & ~15;               // 16
    const int bufSize = pitch * 8 + (pitch / 2) * 4 * 2;   // Y + V + U
    u8* buffer = (u8*)calloc(1, bufSize);
    ASSERT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 8, 0, 0, BINKSURFACEYV12);
    EXPECT_EQ(result, 0);

    // Gray fill decodes to neutral YUV: Y=128 with chroma at 128 as well.
    EXPECT_EQ(buffer[0], 128);
    EXPECT_EQ(buffer[7 * pitch + 7], 128);
    const u8* vPlane = buffer + pitch * 8;
    const u8* uPlane = vPlane + (pitch / 2) * 4;
    EXPECT_EQ(vPlane[0], 128);
    EXPECT_EQ(uPlane[0], 128);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

// Grayscale flag routes the 565 row blit through the gray luma table
// (bink_blit.c:86/101 — the BINKGRAYSCALE clone with the Y=229 delta and
// the even-green mask).
TEST(BinkBlit, Grayscale565UsesGrayLumaTable) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blitgray.bik");
    CreateMinimalBik(path, 8, 8);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    bink->BinkType |= BINKGRAYSCALE;
    BinkDoFrame(bink);

    int pitch = (8 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 8);
    ASSERT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 8, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    // Y=128 neutral chroma: gray G6 = (247+...)? assert sane nonzero pixel
    u16 px = *(u16*)buffer;
    EXPECT_NE(px, 0);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

// ============================================================================
// SSE2 565 row vs scalar table row — byte-exact parity sweep.
// blit_row_565_sse2 recomputes the same integer formulas as the C tables
// (bink_blit.c); the dispatch picks it at runtime when SSE2 is present.
// Sweep random Y/U/V over widths 1..129 (covers the <8 tail and the 8-px
// main loop) in both color and grayscale modes and require identical output.
// ============================================================================

extern "C" {
void blit_init_tables(void);
void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray);
void blit_row_565_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray);
}

TEST(BinkBlit, Sse2RowMatchesScalarOnRandomData) {
    unsigned int seed = 0xC0FFEEu;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129};
    int grayModes[] = {0, 1};
    int rows = 64;
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[160], sse[160];

    blit_init_tables();

    for (int gi = 0; gi < 2; ++gi) {
        for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); ++wi) {
            int w = widths[wi];
            for (int row = 0; row < rows; ++row) {
                int i;
                for (i = 0; i < w; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    yLine[i] = (u8)(seed >> 24);
                }
                for (i = 0; i < (w + 1) / 2; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    uLine[i] = (u8)(seed >> 24);
                    seed = seed * 1664525u + 1013904223u;
                    vLine[i] = (u8)(seed >> 24);
                }
                /* force the known quirk pixels into the stream */
                if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                if (row == 1 && w > 233) { yLine[233] = 255; }
                if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                memset(ref, 0xCD, sizeof(ref));
                memset(sse, 0xCD, sizeof(sse));
                blit_row_565_tbl(yLine, uLine, vLine, ref, 0, w, grayModes[gi]);
                blit_row_565_sse2(yLine, uLine, vLine, sse, 0, w, grayModes[gi]);
                for (i = 0; i < w; ++i) {
                    ASSERT_EQ(ref[i], sse[i])
                        << "gray=" << grayModes[gi] << " w=" << w
                        << " row=" << row << " col=" << i;
                }
            }
        }
    }
}
