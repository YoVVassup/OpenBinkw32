// ============================================================================
// test_bink_blit.cpp — Tests for YUV to RGB blitting via BinkCopyToBuffer
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <vector>
#include "../include/binkw32.h"
#include "../include/bink_deblock.h"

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

// The dirty map (u[55], stride u[56], bytes u[57]) is all-zero after a
// dataless DoFrame — no block was decoded, so nothing was marked. Orig
// CopyToBuffer's mask gate (Hex-Rays :15206-15210) then blits NOTHING: any
// zero byte in the map means "clean cells exist" -> mask path -> every cell
// clean -> no dest byte touched. Mark every cell dirty — what a real keyframe
// decode produces (all cells all-1 -> gate takes the full path) — so these
// fixtures exercise the blit math through the real API.
static void MarkAllDirty(HBINK b) {
    u32* u = (u32*)b;
    u8* map = (u8*)(uintptr_t)u[55];
    // u[57] is the allocation's byte count (bink_dirty_map_bytes), which is
    // the safe bound for every geometry, wrapped heights included.
    if (map) memset(map, 1, u[57]);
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
    MarkAllDirty(bink);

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

// Wrapped dirty map (u[56]*u[52] overflows in u32) + masked blit path: the
// scatter must walk only bink_dirty_map_rows_i() rows, never u[52]>>4. We
// build a 640-byte map (32 rows x 20 cells) whose u[52] (padded height) is
// huge so u[52]>>4 ~67M, while bink_dirty_map_bytes() wraps to 640.
// bink->Height stays 1<<20 (fits in int) so the loop ends on the allocation
// bound rather than an int overflow; only cell (0,0) is dirty, so the scatter
// lands in the 16-row output buffer. Before the fix the row count came from
// u[52]>>4 and the loop read past the 640-byte map (ASan heap-overflow).
TEST(BinkBlit, MaskedBlitWrappedDirtyMapStaysInBounds) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit_wrappedmask.bik");
    CreateMinimalBik(path, 320, 16);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL) << BinkGetErrorString();

    u32* u = (u32*)bink;
    // stride u[56]=20 for width 320. 1073742336 = 512 + 1*2^30: u[52]>>4
    // ~67M, but (20*u)>>4 wraps to 640 (32 rows).
    u[52] = 1073742336u;
    u8* map = (u8*)calloc(1, 640);
    ASSERT_NE(map, (u8*)NULL);
    if (u[55]) free((void*)(uintptr_t)u[55]);
    u[55] = (u32)(uintptr_t)map;
    u[57] = 640;

    // Small native height: no int overflow; partial-bottom breaks at 1<<20.
    bink->Height = 1 << 20;
    int yS = (320 + 15) & ~15;
    int uvS = yS >> 1;
    int uvH = (16 + 1) / 2;
    bink->yStride = yS;
    bink->uvStride = uvS;
    bink->YPlane = (u8*)calloc((size_t)yS * 16, 1);
    bink->UPlane = (u8*)calloc((size_t)uvS * uvH, 1);
    bink->VPlane = (u8*)calloc((size_t)uvS * uvH, 1);
    ASSERT_NE(bink->YPlane, (u8*)NULL);
    ASSERT_NE(bink->UPlane, (u8*)NULL);
    ASSERT_NE(bink->VPlane, (u8*)NULL);
    memset(bink->YPlane, 128, (size_t)yS * 16);
    memset(bink->UPlane, 128, (size_t)uvS * uvH);
    memset(bink->VPlane, 128, (size_t)uvS * uvH);

    // Exactly one dirty cell so the mask gate is taken and only cell (0,0)
    // is scattered (ry = 0), staying inside the 16-row output buffer.
    memset(map, 0, 640);
    map[0] = 1;

    const int pitch = (320 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, (size_t)pitch * 16);
    ASSERT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 16, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    u16* pixels = (u16*)buffer;
    int allZero = 1;
    for (int i = 0; i < 16; i++) if (pixels[i] != 0) { allZero = 0; break; }
    EXPECT_EQ(allZero, 0);

    u8* yp = bink->YPlane;
    u8* up = bink->UPlane;
    u8* vp = bink->VPlane;
    bink->YPlane = NULL;
    bink->UPlane = NULL;
    bink->VPlane = NULL;
    u[55] = 0;
    free(map);
    free(buffer);
    free(yp);
    free(up);
    free(vp);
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
    MarkAllDirty(bink);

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
    MarkAllDirty(bink);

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
    MarkAllDirty(bink);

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
    u16 pd = ((u16*)buffer)[1];
    EXPECT_EQ(((u16*)buffer)[2], px) << "column 2 (dither off)";
    EXPECT_EQ(((u16*)buffer)[3], pd) << "column 3 (dither on)";
    int dr = ((pd >> 11) & 31) - ((px >> 11) & 31);
    int dg = ((pd >> 5) & 63) - ((px >> 5) & 63);
    int db = (pd & 31) - (px & 31);
    EXPECT_GE(dr, 0) << "red dither never lowers";
    EXPECT_LE(dr, 1) << "red dither at most one step";
    EXPECT_GE(dg, 0) << "green dither never lowers";
    EXPECT_LE(dg, grayscale ? 2 : 1) << "green dither at most one step";
    EXPECT_GE(db, 0) << "blue dither never lowers";
    EXPECT_LE(db, 1) << "blue dither at most one step";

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
    MarkAllDirty(bink);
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
    MarkAllDirty(b);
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
// Surface dispatch: every BINKSURFACE* value 0..15 has its own path now.
// P8 does not blit at all (1.0q contract, and a 565 blit into a 1-byte/pixel
// stride would overrun); 24/32 come in plain and reversed byte orders with
// optional alpha; 16bpp formats use their own field layout + per-field dither.
// ============================================================================

static const int kDither2[2][2] = { {0, 2}, {3, 1} };

static void RefYuvToRgbRaw(int y, int u, int v, int* r, int* g, int* bl) {
    int yy = y - 16;
    if (yy < 0) yy = 0;
    int yr = (38154 * yy) >> 15;
    int trv = (-6694272 + 52299 * v) / 32768;
    int tgv = (3409792 - 26639 * v) / 32768;
    int tgu = (1643136 - 12837 * u) / 32768;
    int tbu = (-8460928 + 66101 * u) / 32768;
    *r = yr + trv;
    *g = yr + tgv + tgu;
    *bl = yr + tbu;
}

struct Surf16 { int rS, rB, gS, gB, bS, bB; };

static u16 Expected16(const Surf16& f, int r, int g, int bl, int dt) {
    int v, rq, gq, bq;
    v = r + (dt << (6 - f.rB)); if (v < 0) v = 0; else if (v > 255) v = 255;
    rq = v >> (8 - f.rB);
    v = g + (dt << (6 - f.gB)); if (v < 0) v = 0; else if (v > 255) v = 255;
    gq = v >> (8 - f.gB);
    v = bl + (dt << (6 - f.bB)); if (v < 0) v = 0; else if (v > 255) v = 255;
    bq = v >> (8 - f.bB);
    return (u16)((rq << f.rS) | (gq << f.gS) | (bq << f.bS));
}

TEST(BinkBlit, P8DoesNotBlit) {
    HBINK b = OpenFilled("test_p8.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)malloc(pitch * height);
    ASSERT_NE(buf, (u8*)NULL);
    memset(buf, 0xA5, pitch * height);

    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACEP8), 0);
    for (int i = 0; i < pitch * height; i++)
        ASSERT_EQ(buf[i], (u8)0xA5) << "byte " << i;

    free(buf);
    BinkClose(b);
}

TEST(BinkBlit, ReversedSurfaceByteOrder) {
    HBINK b = OpenFilled("test_rev.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    int r, g, bl;
    RefYuvToRgb(128, 128, 255, &r, &g, &bl);
    ASSERT_NE(r, bl) << "chroma must break the r/b tie to make this test meaningful";

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)calloc(1, pitch * height);
    ASSERT_NE(buf, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE24R), 0);
    EXPECT_EQ(buf[0], (u8)r);
    EXPECT_EQ(buf[1], (u8)g);
    EXPECT_EQ(buf[2], (u8)bl);

    memset(buf, 0, pitch * height);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE32R), 0);
    EXPECT_EQ(((u32*)buf)[0], (u32)((bl << 16) | (g << 8) | r));

    free(buf);
    BinkClose(b);
}

TEST(BinkBlit, AlphaSurfacesHaveZeroAlphaWithoutAPlane) {
    HBINK b = OpenFilled("test_alpha.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    int r, g, bl;
    RefYuvToRgb(128, 128, 255, &r, &g, &bl);

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)calloc(1, pitch * height);
    ASSERT_NE(buf, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE32A), 0);
    u32 px = ((u32*)buf)[0];
    EXPECT_EQ((int)(px >> 24), 0);
    EXPECT_EQ(px & 0x00FFFFFFu, (u32)((r << 16) | (g << 8) | bl));

    memset(buf, 0, pitch * height);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE32RA), 0);
    px = ((u32*)buf)[0];
    EXPECT_EQ((int)(px >> 24), 0);
    EXPECT_EQ(px & 0x00FFFFFFu, (u32)((bl << 16) | (g << 8) | r));

    memset(buf, 0, pitch * height);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE5551), 0);
    EXPECT_EQ((int)(((u16*)buf)[0] >> 15), 0);

    memset(buf, 0, pitch * height);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACE4444), 0);
    EXPECT_EQ((int)(((u16*)buf)[0] >> 12), 0);

    free(buf);
    BinkClose(b);
}

TEST(BinkBlit, SixteenBitFieldLayouts) {
    HBINK b = OpenFilled("test_16.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    int r, g, bl;
    RefYuvToRgbRaw(128, 128, 255, &r, &g, &bl);

    const Surf16 fmts[] = {
        { 10, 5, 5, 5,  0, 5 },   // BINKSURFACE555
        { 11, 5, 6, 5,  0, 6 },   // BINKSURFACE655
        { 12, 4, 6, 6,  0, 6 },   // BINKSURFACE664
        { 10, 5, 5, 5,  0, 5 },   // BINKSURFACE5551 (alpha checked separately)
        {  8, 4, 4, 4,  0, 4 },   // BINKSURFACE4444
    };
    const int flags[] = { BINKSURFACE555, BINKSURFACE655, BINKSURFACE664,
                          BINKSURFACE5551, BINKSURFACE4444 };

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)calloc(1, pitch * height);
    ASSERT_NE(buf, (u8*)NULL);

    for (int i = 0; i < 5; i++) {
        memset(buf, 0, pitch * height);
        EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, flags[i]), 0)
            << "flags " << flags[i];
        u16* out = (u16*)buf;
        for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            EXPECT_EQ((int)out[row * (pitch / 2) + col],
                      (int)Expected16(fmts[i], r, g, bl, 0))
                << "flags " << flags[i] << " row " << row << " col " << col;
        }
        }
    }

    free(buf);
    BinkClose(b);
}

TEST(BinkBlit, PackedYuvLayouts) {
    HBINK b = OpenFilled("test_packed.bik", 128, 128, 255);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    const int pitch = 16;
    const int height = 4;
    u8* buf = (u8*)calloc(1, pitch * height);
    ASSERT_NE(buf, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACEYUY2), 0);
    EXPECT_EQ(buf[0], 128);  // Y0
    EXPECT_EQ(buf[1], 128);  // U
    EXPECT_EQ(buf[2], 128);  // Y1
    EXPECT_EQ(buf[3], 255);  // V

    memset(buf, 0, pitch * height);
    EXPECT_EQ(BinkCopyToBuffer(b, buf, pitch, height, 0, 0, BINKSURFACEUYVY), 0);
    EXPECT_EQ(buf[0], 128);  // U
    EXPECT_EQ(buf[1], 128);  // Y0
    EXPECT_EQ(buf[2], 255);  // V
    EXPECT_EQ(buf[3], 128);  // Y1

    free(buf);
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

// x=1 writes source column c at destination column c+1, leaving column 0
// untouched. YV12 ignores x and P8 is a no-op, so neither can shift columns.
TEST(BinkBlit, XOffsetShiftsWithinRow) {
    struct Surface {
        int flags;
        int bpp;
        const char* name;
    };
    static const Surface surfaces[] = {
        { BINKSURFACE24,   3, "24" },
        { BINKSURFACE24R,  3, "24R" },
        { BINKSURFACE32,   4, "32" },
        { BINKSURFACE32R,  4, "32R" },
        { BINKSURFACE32A,  4, "32A" },
        { BINKSURFACE32RA, 4, "32RA" },
        { BINKSURFACE4444, 2, "4444" },
        { BINKSURFACE5551, 2, "5551" },
        { BINKSURFACE555,  2, "555" },
        { BINKSURFACE565,  2, "565" },
        { BINKSURFACE655,  2, "655" },
        { BINKSURFACE664,  2, "664" },
        { BINKSURFACEYUY2, 2, "YUY2" },
        { BINKSURFACEUYVY, 2, "UYVY" },
    };
    const int pitch = 32;

    HBINK b = OpenFilled("test_xoff.bik", 128, 128, 128);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);

    // Distinct luma per column: col c -> Y = 64 + c*40.
    for (u32 row = 0; row < b->Height; row++)
        for (u32 col = 0; col < b->Width; col++)
            b->YPlane[row * b->yStride + col] = (u8)(64 + col * 40);

    u8* base = (u8*)calloc(1, pitch * 4);
    u8* off = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(base, (u8*)NULL);
    ASSERT_NE(off, (u8*)NULL);

    for (const Surface& s : surfaces) {
        memset(off, 0, pitch * 4);
        ASSERT_EQ(BinkCopyToBuffer(b, base, pitch, 4, 0, 0, s.flags), 0)
            << s.name;
        ASSERT_EQ(BinkCopyToBuffer(b, off, pitch, 4, 1, 0, s.flags), 0)
            << s.name;

        for (int i = 0; i < s.bpp; i++)
            EXPECT_EQ(off[i], 0)
                << s.name << " destination column 0 byte " << i
                << " must stay untouched";
        for (int c = 0; c < 4; c++)
            EXPECT_EQ(memcmp(off + (c + 1) * s.bpp, base + c * s.bpp, s.bpp), 0)
                << s.name << " source column " << c << " shifted to " << c + 1;
    }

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
    // Use the linked import rather than LoadLibrary so the test does not depend
    // on binkw32.dll being on PATH / next to the test binary (CI layout).

    HBINK b = OpenFilled("test_rect.bik", 200, 100, 160);
    ASSERT_NE(b, (HBINK)NULL);

    const int pitch = 16;
    u8* a = (u8*)calloc(1, pitch * 4);
    u8* c = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(a, (u8*)NULL);
    ASSERT_NE(c, (u8*)NULL);

    EXPECT_EQ(BinkCopyToBuffer(b, a, pitch, 4, 0, 0, BINKSURFACE565), 0);
    EXPECT_EQ(BinkCopyToBufferRect(b, c, pitch, 4, 0, 0, 0, 0, 4, 4, BINKSURFACE565), 0);
    EXPECT_EQ(memcmp(a, c, pitch * 4), 0);

    // Null handle / null buffer must both bail out with 0.
    EXPECT_EQ(BinkCopyToBufferRect(NULL, a, pitch, 4, 0, 0, 0, 0, 4, 4, BINKSURFACE565), 0);
    EXPECT_EQ(BinkCopyToBufferRect(b, NULL, 0, 0, 0, 0, 0, 0, 0, 0, BINKSURFACE565), 0);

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

    // CreateMinimalBik carries no frame payload (both frame offsets are 0, so
    // DoFrame's absOffset>0 gate skips decoding), so the surface holds the
    // open-time Y|V|U block from binkw32.c:2421 — the same bytes orig serves
    // from the 10008559-10008582 alloc. Orig itself AVs on this fixture
    // (exc=C0000005) instead of producing a gray fill, so assert the YV12
    // contract itself: a verbatim plane copy laid out exactly as
    // blit_yuv_to_yv12 (bink_blit.c:206-225) does it, and YV12 ignores the
    // dirty mask.
    ASSERT_TRUE(bink->YPlane != NULL && bink->UPlane != NULL && bink->VPlane != NULL);
    for (int row = 0; row < 8; row++)
        EXPECT_EQ(0, memcmp(buffer + row * pitch, bink->YPlane + row * bink->yStride, 8));
    const int vOff = pitch * 8;
    const int uOff = vOff + ((((pitch >> 1) - 2 * (pitch & 1)) * 8) >> 1);
    for (int row = 0; row < 4; row++) {
        EXPECT_EQ(0, memcmp(buffer + vOff + row * (pitch / 2),
                            bink->VPlane + row * bink->uvStride, 4));
        EXPECT_EQ(0, memcmp(buffer + uOff + row * (pitch / 2),
                            bink->UPlane + row * bink->uvStride, 4));
    }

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
    MarkAllDirty(bink);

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
    u16* dstLine, int x0, int outW, int gray, int y0);
void blit_row_565_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0);
void blit_row_565_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0);
void blit_row_16_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f);
void blit_row_16_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f);
void blit_row_16_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f);
void blit_row_32_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed);
void blit_row_32_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed);
void blit_row_32_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed);
void blit_row_24_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed);
void blit_row_24_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed);
void blit_row_24_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed);
void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);
}

// 27g blit mode (blit_mode=27g): YUV->RGB must reproduce the 2.7g reference
// captured on the real binkw32_2.7g.dll (C:\Temp\opencode\fit_raw.txt, fill
// y=40 -> Y=88, U=213, V=179, 4x2 phase grid at x0=0,y0=0).
TEST(BinkBlit, Mode27gMatches27gReferencePhases) {
    BinkConfig saved = g_binkConfig;
    BINKSTRUCT b;
    u8 ypl[4 * 2], upl[2], vpl[2];
    static u32 buf32[4 * 2];
    static u16 buf565[4 * 2];
    const u32 exp32[8] = {
        0xFFA409FEu, 0xFFA40AFEu, 0xFFA409FEu, 0xFFA40AFEu,
        0xFFA50AFEu, 0xFFA409FEu, 0xFFA50AFEu, 0xFFA409FEu };
    const u16 exp565[8] = { 0xA05F, 0xA85F, 0xA05F, 0xA85F,
                             0xA87F, 0xA05F, 0xA87F, 0xA05F };

    strcpy_s(g_binkConfig.blit_mode, "27g");
    memset(&b, 0, sizeof(b));
    memset(ypl, 88, sizeof(ypl));
    memset(upl, 213, sizeof(upl));
    memset(vpl, 179, sizeof(vpl));
    b.Width = 4; b.Height = 2;
    b.yStride = 4; b.uvStride = 2;
    b.YPlane = ypl; b.UPlane = upl; b.VPlane = vpl;
    memset(buf32, 0, sizeof(buf32));
    bink_blit_to_buffer(&b, buf32, 4 * 4, 2, 0, 0, BINKSURFACE32);
    memset(buf565, 0, sizeof(buf565));
    bink_blit_to_buffer(&b, buf565, 4 * 2, 2, 0, 0, BINKSURFACE565);
    g_binkConfig = saved;

    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(buf32[i], exp32[i]) << "32bpp px " << i;
        EXPECT_EQ(buf565[i], exp565[i]) << "565 px " << i;
    }
}

// Default mode must keep the 1.0q conversion (no dither, X byte = 0)
TEST(BinkBlit, Mode10qStaysByteExact) {
    BinkConfig saved = g_binkConfig;
    BINKSTRUCT b;
    u8 ypl[4 * 2], upl[2], vpl[2];
    static u32 buf32[4 * 2];

    ASSERT_STREQ(g_binkConfig.blit_mode, "10q");
    memset(&b, 0, sizeof(b));
    memset(ypl, 88, sizeof(ypl));
    memset(upl, 213, sizeof(upl));
    memset(vpl, 179, sizeof(vpl));
    b.Width = 4; b.Height = 2;
    b.yStride = 4; b.uvStride = 2;
    b.YPlane = ypl; b.UPlane = upl; b.VPlane = vpl;
    memset(buf32, 0, sizeof(buf32));
    bink_blit_to_buffer(&b, buf32, 4 * 4, 2, 0, 0, BINKSURFACE32);
    g_binkConfig = saved;

    for (int i = 0; i < 8; ++i) EXPECT_EQ(buf32[i], 0x00A409FEu) << "px " << i;
}

TEST(BinkBlit, EverySurfaceTypeRunsIn27gAndRbinvert) {
    static const int kTypes[] = {
        BINKSURFACE24, BINKSURFACE24R, BINKSURFACE32, BINKSURFACE32R,
        BINKSURFACE32A, BINKSURFACE32RA, BINKSURFACE4444, BINKSURFACE5551,
        BINKSURFACE555, BINKSURFACE565, BINKSURFACE655, BINKSURFACE664,
        BINKSURFACEYUY2, BINKSURFACEUYVY, BINKSURFACEYV12, BINKSURFACEP8
    };
    BinkConfig saved = g_binkConfig;
    BINKSTRUCT b;
    u8 ypl[4 * 2], upl[2], vpl[2], apl[4 * 2];
    static u8 buf[256];

    memset(ypl, 88, sizeof(ypl));
    memset(upl, 213, sizeof(upl));
    memset(vpl, 179, sizeof(vpl));
    memset(apl, 0x40, sizeof(apl));

    for (int pass = 0; pass < 4; ++pass) {
        strcpy_s(g_binkConfig.blit_mode, (pass < 2) ? "27g" : "10q");
        for (size_t t = 0; t < sizeof(kTypes) / sizeof(kTypes[0]); ++t) {
            memset(&b, 0, sizeof(b));
            b.Width = 4; b.Height = 2;
            b.yStride = 4; b.uvStride = 2;
            b.YPlane = ypl; b.UPlane = upl; b.VPlane = vpl; b.APlane = apl;
            b.BinkType = (pass & 1) ? BINKRBINVERT : 0;
            memset(buf, 0, sizeof(buf));
            bink_blit_to_buffer(&b, buf, 64, 2, 0, 0, kTypes[t]);
        }
    }
    g_binkConfig = saved;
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
                blit_row_565_tbl(yLine, uLine, vLine, ref, 0, w, grayModes[gi], row & 1);
                blit_row_565_sse2(yLine, uLine, vLine, sse, 0, w, grayModes[gi], row & 1);
                for (i = 0; i < w; ++i) {
                    ASSERT_EQ(ref[i], sse[i])
                        << "gray=" << grayModes[gi] << " w=" << w
                        << " row=" << row << " col=" << i;
                }
            }
        }
    }
}

TEST(BinkBlit, Avx2RowMatchesScalarOnRandomData) {
    unsigned int seed = 0xBEEFu;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129};
    int grayModes[] = {0, 1};
    int rows = 64;
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[160], avx[160];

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
                if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                if (row == 1 && w > 233) { yLine[233] = 255; }
                if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                memset(ref, 0xCD, sizeof(ref));
                memset(avx, 0xCD, sizeof(avx));
                blit_row_565_tbl(yLine, uLine, vLine, ref, 0, w, grayModes[gi], row & 1);
                blit_row_565_avx2(yLine, uLine, vLine, avx, 0, w, grayModes[gi], row & 1);
                for (i = 0; i < w; ++i) {
                    if (ref[i] != avx[i]) {
                        int k;
                        printf("REF :");
                        for (k = 0; k < w; ++k) printf(" %04X", ref[k]);
                        printf("\nAVX :");
                        for (k = 0; k < w; ++k) printf(" %04X", avx[k]);
                        printf("\n");
                        break;
                    }
                }
                for (i = 0; i < w; ++i) {
                    ASSERT_EQ(ref[i], avx[i])
                        << "gray=" << grayModes[gi] << " w=" << w
                        << " row=" << row << " col=" << i;
                }
            }
        }
    }
}

// g_blit_rbinvert is internal to bink_blit.c; a minimal real blit call is
// the supported way to set it (same trick as EverySurfaceTypeRunsIn27g...).
static void ForceRbinvert(int on) {
    BINKSTRUCT b;
    u8 ypl[4 * 2], upl[2], vpl[2];
    static u8 buf[64 * 2];   // pitch 64 x 2 rows

    memset(&b, 0, sizeof(b));
    memset(ypl, 88, sizeof(ypl));
    memset(upl, 213, sizeof(upl));
    memset(vpl, 179, sizeof(vpl));
    b.Width = 4; b.Height = 2;
    b.yStride = 4; b.uvStride = 2;
    b.YPlane = ypl; b.UPlane = upl; b.VPlane = vpl;
    b.BinkType = on ? BINKRBINVERT : 0;
    memset(buf, 0, sizeof(buf));
    bink_blit_to_buffer(&b, buf, 64, 2, 0, 0, BINKSURFACE565);
}

static void FillYuvTestLines(unsigned int& seed, int w,
    u8* yLine, u8* uLine, u8* vLine) {
    for (int i = 0; i < w; ++i) {
        seed = seed * 1664525u + 1013904223u;
        yLine[i] = (u8)(seed >> 24);
    }
    for (int i = 0; i < (w + 1) / 2; ++i) {
        seed = seed * 1664525u + 1013904223u;
        uLine[i] = (u8)(seed >> 24);
        seed = seed * 1664525u + 1013904223u;
        vLine[i] = (u8)(seed >> 24);
    }
}

// Masked-cell blit calls the 565 row function with x0 = cell x * 16 > 0.
// SIMD rows must write dstLine[x0 + col] and leave every other word intact.
TEST(BinkBlit, Row565OffsetMatchesScalar) {
    unsigned int seed = 0x5EED1234u;
    int widths[] = {1, 8, 15, 16, 17, 33};
    int xoffs[] = {-3, 0, 16, 37};
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[256], sse[256], avx[256];

    blit_init_tables();

    for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); ++wi) {
        int w = widths[wi];
        for (int xi = 0; xi < (int)(sizeof(xoffs) / sizeof(xoffs[0])); ++xi) {
            int x0 = xoffs[xi];
            int gray = xi & 1;
            FillYuvTestLines(seed, w, yLine, uLine, vLine);
            memset(ref, 0xCD, sizeof(ref));
            memset(sse, 0xCD, sizeof(sse));
            memset(avx, 0xCD, sizeof(avx));
            blit_row_565_tbl(yLine, uLine, vLine, ref, x0, w, gray, 0);
            blit_row_565_sse2(yLine, uLine, vLine, sse, x0, w, gray, 0);
            blit_row_565_avx2(yLine, uLine, vLine, avx, x0, w, gray, 0);
            ASSERT_EQ(0, memcmp(ref, sse, sizeof(ref)))
                << "sse gray=" << gray << " w=" << w << " x0=" << x0;
            ASSERT_EQ(0, memcmp(ref, avx, sizeof(ref)))
                << "avx gray=" << gray << " w=" << w << " x0=" << x0;
        }
    }
}

TEST(BinkBlit, Row32OffsetMatchesScalar) {
    unsigned int seed = 0x32EED123u;
    int widths[] = {1, 8, 15, 16, 17, 33};
    int xoffs[] = {-3, 0, 16, 37};
    u8 yLine[160], uLine[80], vLine[80];
    u32 ref[256], sse[256], avx[256];

    blit_init_tables();

    for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); ++wi) {
        int w = widths[wi];
        int ri = wi & 1;
        ForceRbinvert(ri);
        for (int xi = 0; xi < (int)(sizeof(xoffs) / sizeof(xoffs[0])); ++xi) {
            int x0 = xoffs[xi];
            int rev = xi & 1;
            FillYuvTestLines(seed, w, yLine, uLine, vLine);
            memset(ref, 0xCD, sizeof(ref));
            memset(sse, 0xCD, sizeof(sse));
            memset(avx, 0xCD, sizeof(avx));
            blit_row_32_tbl(yLine, uLine, vLine, ref, x0, w, rev);
            blit_row_32_sse2(yLine, uLine, vLine, sse, x0, w, rev);
            blit_row_32_avx2(yLine, uLine, vLine, avx, x0, w, rev);
            ASSERT_EQ(0, memcmp(ref, sse, sizeof(ref)))
                << "sse rbinvert=" << ri << " reversed=" << rev
                << " w=" << w << " x0=" << x0;
            ASSERT_EQ(0, memcmp(ref, avx, sizeof(ref)))
                << "avx rbinvert=" << ri << " reversed=" << rev
                << " w=" << w << " x0=" << x0;
        }
    }
    ForceRbinvert(0);
}

TEST(BinkBlit, Row24OffsetMatchesScalar) {
    unsigned int seed = 0x24EED123u;
    int widths[] = {1, 8, 15, 16, 17, 33};
    int xoffs[] = {-3, 0, 16, 37};
    u8 yLine[160], uLine[80], vLine[80];
    u8 ref[256 * 3], sse[256 * 3], avx[256 * 3];

    blit_init_tables();

    for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); ++wi) {
        int w = widths[wi];
        int ri = wi & 1;
        ForceRbinvert(ri);
        for (int xi = 0; xi < (int)(sizeof(xoffs) / sizeof(xoffs[0])); ++xi) {
            int x0 = xoffs[xi];
            int rev = xi & 1;
            FillYuvTestLines(seed, w, yLine, uLine, vLine);
            memset(ref, 0xCD, sizeof(ref));
            memset(sse, 0xCD, sizeof(sse));
            memset(avx, 0xCD, sizeof(avx));
            blit_row_24_tbl(yLine, uLine, vLine, ref, x0, w, rev);
            blit_row_24_sse2(yLine, uLine, vLine, sse, x0, w, rev);
            blit_row_24_avx2(yLine, uLine, vLine, avx, x0, w, rev);
            ASSERT_EQ(0, memcmp(ref, sse, sizeof(ref)))
                << "sse rbinvert=" << ri << " reversed=" << rev
                << " w=" << w << " x0=" << x0;
            ASSERT_EQ(0, memcmp(ref, avx, sizeof(ref)))
                << "avx rbinvert=" << ri << " reversed=" << rev
                << " w=" << w << " x0=" << x0;
        }
    }
    ForceRbinvert(0);
}

TEST(BinkBlit, Row16OffsetMatchesScalar) {
    unsigned int seed = 0x16EED123u;
    int widths[] = {1, 8, 15, 16, 17, 33};
    int xoffs[] = {-3, 0, 16, 37};
    const BLIT16FMT fmts[] = {
        { 10, 5, 5, 5,  0, 5,  0, 0 },   // 555
        { 11, 5, 6, 5,  0, 6,  0, 0 },   // 655
        { 12, 4, 6, 6,  0, 6,  0, 0 },   // 664
        { 10, 5, 5, 5,  0, 5, 15, 1 },   // 5551
        {  8, 4, 4, 4,  0, 4, 12, 4 },   // 4444
    };
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[256], sse[256], avx[256];

    blit_init_tables();

    for (int fi = 0; fi < (int)(sizeof(fmts) / sizeof(fmts[0])); ++fi) {
        for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); ++wi) {
            int w = widths[wi];
            int ri = (fi + wi) & 1;
            ForceRbinvert(ri);
            for (int xi = 0; xi < (int)(sizeof(xoffs) / sizeof(xoffs[0])); ++xi) {
                int x0 = xoffs[xi];
                int gray = xi & 1;
                FillYuvTestLines(seed, w, yLine, uLine, vLine);
                memset(ref, 0xCD, sizeof(ref));
                memset(sse, 0xCD, sizeof(sse));
                memset(avx, 0xCD, sizeof(avx));
                blit_row_16_tbl(yLine, uLine, vLine, ref, x0, w, gray, &fmts[fi]);
                blit_row_16_sse2(yLine, uLine, vLine, sse, x0, w, gray, &fmts[fi]);
                blit_row_16_avx2(yLine, uLine, vLine, avx, x0, w, gray, &fmts[fi]);
                ASSERT_EQ(0, memcmp(ref, sse, sizeof(ref)))
                    << "sse fmt=" << fi << " gray=" << gray
                    << " rbinvert=" << ri << " w=" << w << " x0=" << x0;
                ASSERT_EQ(0, memcmp(ref, avx, sizeof(ref)))
                    << "avx fmt=" << fi << " gray=" << gray
                    << " rbinvert=" << ri << " w=" << w << " x0=" << x0;
            }
        }
    }
    ForceRbinvert(0);
}

TEST(BinkBlit, Sse2Row16MatchesScalarOnRandomData) {
    unsigned int seed = 0xBEEF16u;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129};
    int grayModes[] = {0, 1};
    const BLIT16FMT fmts[] = {
        { 10, 5, 5, 5,  0, 5,  0, 0 },   // BINKSURFACE555
        { 11, 5, 6, 5,  0, 6,  0, 0 },   // BINKSURFACE655
        { 12, 4, 6, 6,  0, 6,  0, 0 },   // BINKSURFACE664
    };
    int rows = 64;
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[160], sse[160];

    blit_init_tables();

    for (int ri = 0; ri < 2; ++ri) {
        ForceRbinvert(ri);
        for (int fi = 0; fi < 3; ++fi) {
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
                        /* same forced quirk pixels as the 565 test: y=229 hits
                           the grayAdj 229->247 special case */
                        if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                        if (row == 1 && w > 233) { yLine[233] = 255; }
                        if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                        if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                        memset(ref, 0xCD, sizeof(ref));
                        memset(sse, 0xCD, sizeof(sse));
                        blit_row_16_tbl(yLine, uLine, vLine, ref, 0, w, grayModes[gi], &fmts[fi]);
                        blit_row_16_sse2(yLine, uLine, vLine, sse, 0, w, grayModes[gi], &fmts[fi]);
                        for (i = 0; i < w; ++i) {
                            ASSERT_EQ(ref[i], sse[i])
                                << "rbinvert=" << ri << " fmt=" << fi
                                << " gray=" << grayModes[gi] << " w=" << w
                                << " row=" << row << " col=" << i;
                        }
                    }
                }
            }
        }
    }
    ForceRbinvert(0);  // restore the default for later tests
}

// ============================================================================
// 32bpp / 24bpp: scalar table vs SSE2 vs AVX2 row paths — byte-exact parity
// sweep over random Y/U/V, widths 1..129, both reversed modes and rbinvert
// (covers the <16 tails, the SSE2 8-px loop and the AVX2 16-px loop).
// ============================================================================

TEST(BinkBlit, Rgb32RowSse2Avx2MatchScalarOnRandomData) {
    unsigned int seed = 0x32BEEFu;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 48,
                    63, 64, 65, 95, 96, 127, 128, 129};
    int rows = 48;
    u8 yLine[160], uLine[80], vLine[80];
    u32 ref[160], sse[160], avx[160];

    blit_init_tables();

    for (int ri = 0; ri < 2; ++ri) {
        ForceRbinvert(ri);
        for (int rev = 0; rev < 2; ++rev) {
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
                    /* known corner pixels: y=229 grayAdj quirk, all-0, all-255 */
                    if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                    if (row == 1 && w > 233) { yLine[233] = 255; }
                    if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                    if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                    memset(ref, 0xCD, sizeof(ref));
                    memset(sse, 0xCD, sizeof(sse));
                    memset(avx, 0xCD, sizeof(avx));
                    blit_row_32_tbl(yLine, uLine, vLine, ref, 0, w, rev);
                    blit_row_32_sse2(yLine, uLine, vLine, sse, 0, w, rev);
                    blit_row_32_avx2(yLine, uLine, vLine, avx, 0, w, rev);
                    for (i = 0; i < w; ++i) {
                        ASSERT_EQ(ref[i], sse[i])
                            << "sse2 rbinvert=" << ri << " reversed=" << rev
                            << " w=" << w << " row=" << row << " col=" << i;
                        ASSERT_EQ(ref[i], avx[i])
                            << "avx2 rbinvert=" << ri << " reversed=" << rev
                            << " w=" << w << " row=" << row << " col=" << i;
                    }
                }
            }
        }
    }
    ForceRbinvert(0);  // restore the default for later tests
}

TEST(BinkBlit, Rgb24RowSse2Avx2MatchScalarOnRandomData) {
    unsigned int seed = 0x24BEEFu;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 48,
                    63, 64, 65, 95, 96, 127, 128, 129};
    int rows = 48;
    u8 yLine[160], uLine[80], vLine[80];
    u8 ref[160 * 3], sse[160 * 3], avx[160 * 3];

    blit_init_tables();

    for (int ri = 0; ri < 2; ++ri) {
        ForceRbinvert(ri);
        for (int rev = 0; rev < 2; ++rev) {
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
                    if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                    if (row == 1 && w > 233) { yLine[233] = 255; }
                    if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                    if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                    memset(ref, 0xCD, sizeof(ref));
                    memset(sse, 0xCD, sizeof(sse));
                    memset(avx, 0xCD, sizeof(avx));
                    blit_row_24_tbl(yLine, uLine, vLine, ref, 0, w, rev);
                    blit_row_24_sse2(yLine, uLine, vLine, sse, 0, w, rev);
                    blit_row_24_avx2(yLine, uLine, vLine, avx, 0, w, rev);
                    for (i = 0; i < w * 3; ++i) {
                        if (ref[i] != avx[i]) {
                            int k;
                            printf("W=%d row=%d rev=%d ri=%d\nY  :", w, row, rev, ri);
                            for (k = 0; k < w; ++k) printf(" %02X", yLine[k]);
                            printf("\nREF:");
                            for (k = 0; k < w * 3; ++k) printf(" %02X", ref[k]);
                            printf("\nAVX:");
                            for (k = 0; k < w * 3; ++k) printf(" %02X", avx[k]);
                            printf("\n");
                            break;
                        }
                    }
                    for (i = 0; i < w * 3; ++i) {
                        ASSERT_EQ(ref[i], sse[i])
                            << "sse2 rbinvert=" << ri << " reversed=" << rev
                            << " w=" << w << " row=" << row << " byte=" << i;
                        ASSERT_EQ(ref[i], avx[i])
                            << "avx2 rbinvert=" << ri << " reversed=" << rev
                            << " w=" << w << " row=" << row << " byte=" << i;
                    }
                }
            }
        }
    }
    ForceRbinvert(0);  // restore the default for later tests
}

TEST(BinkBlit, Avx2Row16MatchesScalarOnRandomData) {
    unsigned int seed = 0xBEEFA16u;
    int widths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 48,
                    63, 64, 65, 95, 96, 127, 128, 129};
    int grayModes[] = {0, 1};
    const BLIT16FMT fmts[] = {
        { 10, 5, 5, 5,  0, 5,  0, 0 },   // BINKSURFACE555
        { 11, 5, 6, 5,  0, 6,  0, 0 },   // BINKSURFACE655
        { 12, 4, 6, 6,  0, 6,  0, 0 },   // BINKSURFACE664
    };
    int rows = 64;
    u8 yLine[160], uLine[80], vLine[80];
    u16 ref[160], avx[160];

    blit_init_tables();

    for (int ri = 0; ri < 2; ++ri) {
        ForceRbinvert(ri);
        for (int fi = 0; fi < 3; ++fi) {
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
                        /* same forced quirk pixels as the other 16 tests:
                           y=229 hits the grayAdj 229->247 special case */
                        if (row == 0 && w > 229) { yLine[229] = 229; uLine[114] = 128; vLine[114] = 128; }
                        if (row == 1 && w > 233) { yLine[233] = 255; }
                        if (row == 2) { memset(yLine, 0, w); memset(uLine, 0, (w + 1) / 2); memset(vLine, 0, (w + 1) / 2); }
                        if (row == 3) { memset(yLine, 255, w); memset(uLine, 255, (w + 1) / 2); memset(vLine, 255, (w + 1) / 2); }

                        memset(ref, 0xCD, sizeof(ref));
                        memset(avx, 0xCD, sizeof(avx));
                        blit_row_16_tbl(yLine, uLine, vLine, ref, 0, w, grayModes[gi], &fmts[fi]);
                        blit_row_16_avx2(yLine, uLine, vLine, avx, 0, w, grayModes[gi], &fmts[fi]);
                        for (i = 0; i < w; ++i) {
                            ASSERT_EQ(ref[i], avx[i])
                                << "rbinvert=" << ri << " fmt=" << fi
                                << " gray=" << grayModes[gi] << " w=" << w
                                << " row=" << row << " col=" << i;
                        }
                    }
                }
            }
        }
    }
    ForceRbinvert(0);  // restore the default for later tests
}

TEST(BinkDeblock, SimdMatchesScalarOnRandomPlanes) {
    struct SimdGuard {
        char saved[sizeof(g_binkConfig.simd)];
        SimdGuard() {
            strncpy(saved, g_binkConfig.simd, sizeof(saved) - 1);
            saved[sizeof(saved) - 1] = 0;
        }
        ~SimdGuard() {
            strncpy(g_binkConfig.simd, saved, sizeof(g_binkConfig.simd) - 1);
            g_binkConfig.simd[sizeof(g_binkConfig.simd) - 1] = 0;
        }
    } guard;
    unsigned int seed = 0xDEB10C0u;
    int widths[] = {7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257};
    int heights[] = {8, 16, 24, 32, 64};
    int pads[] = {0, 1, 13, 32, 64};
    const char* simdModes[] = {"auto", "sse2", "off"};
    for (int mi = 0; mi < (int)(sizeof(simdModes)/sizeof(simdModes[0])); mi++) {
        strncpy(g_binkConfig.simd, simdModes[mi], sizeof(g_binkConfig.simd) - 1);
        g_binkConfig.simd[sizeof(g_binkConfig.simd) - 1] = 0;
        for (int wi = 0; wi < (int)(sizeof(widths)/sizeof(widths[0])); wi++) {
            for (int hi = 0; hi < (int)(sizeof(heights)/sizeof(heights[0])); hi++) {
                for (int pi = 0; pi < (int)(sizeof(pads)/sizeof(pads[0])); pi++) {
                    int w = widths[wi];
                    int h = heights[hi];
                    int stride = w + pads[pi];
                    if (h < 8) h = 8;
                    std::vector<u8> a((size_t)stride*h), b((size_t)stride*h);
                    for (size_t i = 0; i < a.size(); i++) {
                        seed = seed * 1664525u + 1013904223u;
                        a[i] = b[i] = (u8)(seed >> 24);
                    }
                    g_binkConfig.deblock_passes = 2;
                    g_binkConfig.deblock_thresh = 12;
                    // scalar reference
                    {
                        int passes = g_binkConfig.deblock_passes;
                        int base = g_binkConfig.deblock_thresh;
                        for (int pass = 0; pass < passes; pass++) {
                            int thresh = base - pass * (base / passes);
                            if (thresh < 3) thresh = 3;
                            for (int by = 0; by < h; by++) {
                                u8* row = a.data() + by * stride;
                                for (int bx = 8; bx < w; bx += 8) {
                                    int left = row[bx-1];
                                    int right = row[bx];
                                    int diff = right - left;
                                    if (abs(diff) > thresh) continue;
                                    int aa = (left*3 + right + 2) >> 2;
                                    int bb = (left + right*3 + 2) >> 2;
                                    row[bx-1] = (u8)aa;
                                    row[bx] = (u8)bb;
                                }
                            }
                            for (int by = 8; by < h; by += 8) {
                                u8* prev = a.data() + (by-1)*stride;
                                u8* cur = a.data() + by*stride;
                                for (int bx = 0; bx < w; bx++) {
                                    int top = prev[bx];
                                    int bottom = cur[bx];
                                    int diff = bottom - top;
                                    if (abs(diff) > thresh) continue;
                                    int aa = (top*3 + bottom + 2) >> 2;
                                    int bb = (top + bottom*3 + 2) >> 2;
                                    prev[bx] = (u8)aa;
                                    cur[bx] = (u8)bb;
                                }
                            }
                        }
                    }
                    deblock_plane(b.data(), stride, w, h);
                    for (size_t i = 0; i < a.size(); i++) {
                        ASSERT_EQ(a[i], b[i]) << "simd=" << simdModes[mi]
                            << " w=" << w << " h=" << h << " stride=" << stride << " i=" << i;
                    }
                }
            }
        }
    }
}
// ============================================================================
// Tests for BinkCopyToBuffer on the three 16-bit surfaces (555/565/655) with
// non-zero destination offsets, a non-trivial pitch and a partial dirty rect.
// They exercise the offset arithmetic (x/y shift, pitch stride) and the masked
// blit path, which only touches dirty cells.
// ============================================================================

TEST(BinkBlit, SixteenBitSurfacesNonZeroOffsetAndPitch) {
    const int surfaces[] = { BINKSURFACE555, BINKSURFACE565, BINKSURFACE655 };
    const int bpp = 2;
    const int w = 16, hgt = 16;
    const int dx = 3, dy = 2;
    const int pitch = 64;

    for (int si = 0; si < 3; si++) {
        HBINK b = OpenFilled("test_16off.bik", 128, 128, 255);
        ASSERT_NE(b, (HBINK)NULL);
        ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);
        MarkAllDirty(b);

        u8* buf = (u8*)calloc(1, (size_t)pitch * (hgt + dy + 2));
        ASSERT_NE(buf, (u8*)NULL);
        memset(buf, 0x5A, (size_t)pitch * (hgt + dy + 2));

        s32 r = BinkCopyToBuffer(b, buf, pitch, hgt + dy + 2, dx, dy, surfaces[si]);
        EXPECT_EQ(r, 0) << "surface " << surfaces[si];

        u8* dst = buf + dy * pitch + dx * bpp;
        int touched = 0;
        for (int i = 0; i < w * bpp; i++) if (dst[i] != 0x5A) { touched = 1; break; }
        EXPECT_TRUE(touched) << "surface " << surfaces[si] << " did not write at offset";

        for (int i = 0; i < dy * pitch; i++)
            EXPECT_EQ(buf[i], (u8)0x5A) << "surface " << surfaces[si];

        for (int row = 0; row < hgt; row++) {
            for (int i = 0; i < dx * bpp; i++)
                EXPECT_EQ(buf[(dy + row) * pitch + i], (u8)0x5A)
                    << "surface " << surfaces[si] << " row " << row;
        }

        free(buf);
        BinkClose(b);
    }
}

TEST(BinkBlit, SixteenBitSurfacesPartialDirtyRect) {
    const int surfaces[] = { BINKSURFACE555, BINKSURFACE565, BINKSURFACE655 };
    const int w = 32, hgt = 32;
    const int pitch = w * 2;

    for (int si = 0; si < 3; si++) {
        char path[MAX_PATH];
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, "test_16dirty.bik");
        CreateMinimalBik(path, w, hgt);
        HBINK b = BinkOpen(path, 0);
        DeleteFileA(path);
        ASSERT_NE(b, (HBINK)NULL);
        BinkDoFrame(b);
        MarkAllDirty(b);
        ASSERT_TRUE(b->YPlane != NULL && b->UPlane != NULL && b->VPlane != NULL);
        for (u32 row = 0; row < b->Height; row++)
            memset(b->YPlane + row * b->yStride, 128, b->Width);
        for (u32 row = 0; row * 2 + 1 < b->Height; row++) {
            memset(b->UPlane + row * b->uvStride, 128, (b->Width + 1) / 2);
            memset(b->VPlane + row * b->uvStride, 128, (b->Width + 1) / 2);
        }

        u32* u = (u32*)b;
        u8* map = (u8*)(uintptr_t)u[55];
        u32 mapSz = u[57];
        ASSERT_NE(map, (u8*)NULL);
        ASSERT_GT(mapSz, 0u);

        memset(map, 1, mapSz);
        u8* allBuf = (u8*)calloc(1, (size_t)pitch * hgt);
        ASSERT_NE(allBuf, (u8*)NULL);
        memset(allBuf, 0, (size_t)pitch * hgt);
        EXPECT_EQ(BinkCopyToBuffer(b, allBuf, pitch, hgt, 0, 0, surfaces[si]), 0)
            << "surface " << surfaces[si];

        // Only the first cell dirty: masked path blits that cell only, so the
        // rest of the surface stays at the initial (zero) value.
        memset(map, 0, mapSz);
        if (mapSz > 0) map[0] = 1;
        u8* partBuf = (u8*)calloc(1, (size_t)pitch * hgt);
        ASSERT_NE(partBuf, (u8*)NULL);
        memset(partBuf, 0, (size_t)pitch * hgt);
        EXPECT_EQ(BinkCopyToBuffer(b, partBuf, pitch, hgt, 0, 0, surfaces[si]), 0)
            << "surface " << surfaces[si];

        EXPECT_NE(memcmp(allBuf, partBuf, (size_t)pitch * hgt), 0)
            << "surface " << surfaces[si] << " partial dirty did not change output";

        free(allBuf);
        free(partBuf);
        BinkClose(b);
    }
}
