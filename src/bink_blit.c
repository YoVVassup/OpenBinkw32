// ============================================================================
// bink_blit.c — YUV to RGB blitting with conditional scaling
// ============================================================================

#include "binkw32.h"
#include <string.h>

static inline int clamp(int v) {
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

static inline void yuv_to_rgb(int y, int u, int v, int* r, int* g, int* b) {
    /* BT.601 studio-range; verified byte-exact against the original DLL.
       yy is clamped ONLY at the low end (yy < 0 -> 0): the original does NOT
       clamp the super-white region (Y > 235 keeps yy = y-16 up to 239; final
       r/g/b clamp at 0..255 absorbs it). Proven on ra2mdre00.bik where the
       old [0,219] clamp diverged at 3698 pixels (Y=237..242), while all
       126 sampled Y<16 pixels require the low clamp (Agent.md f10/ra2 section). */
    int yy = y - 16;
    if (yy < 0) yy = 0;
    int yr = (38154 * yy) >> 15;
    int trv = (-6694272 + 52299 * v) / 32768;
    int tgv = (3409792 - 26639 * v) / 32768;
    int tgu = (1643136 - 12837 * u) / 32768;
    int tbu = (-8460928 + 66101 * u) / 32768;
    *r = clamp(yr + trv);
    *g = clamp(yr + tgv + tgu);
    *b = clamp(yr + tbu);
}

/* --- Table-driven fast blit, byte-exact by construction -------------------
   Every entry is DERIVED from the verified-exact yuv_to_rgb() above, so the
   lookup path cannot drift from the reference. yr depends only on luma Y; the
   four chroma terms depend only on V or U. Per-pixel work is 4 table lookups
   + 2 adds + clamp — no multiply or divide. */
static int g_blit_yr[256];        /* yr indexed by raw Y (NO upper clamp, as yuv_to_rgb) */
static int g_blit_yr_gray[256];   /* grayscale blit yr; the Y=229 entry is 247, not 248 */
static int g_blit_trv[256], g_blit_tgv[256], g_blit_tgu[256], g_blit_tbu[256];
static int g_blit_ready = 0;

static void blit_init_tables(void) {
    int i;
    if (g_blit_ready) return;
    for (i = 0; i < 256; ++i) {
        /* yuv_to_rgb(i,128,128) clamps the result to 255, but yr itself must
           stay unclamped (it can exceed 255 for Y>=236) so that a negative
           chroma term added later lands in the same place as the reference. */
        int yy = i - 16;
        if (yy < 0) yy = 0;
        g_blit_yr[i] = (38154 * yy) >> 15;
        /* chroma terms from the exact C expressions (== yuv_to_rgb's) */
        g_blit_trv[i] = (-6694272 + 52299 * i) / 32768;
        g_blit_tgv[i] = ( 3409792 - 26639 * i) / 32768;
        g_blit_tgu[i] = ( 1643136 - 12837 * i) / 32768;
        g_blit_tbu[i] = (-8460928 + 66101 * i) / 32768;
    }
    for (i = 0; i < 256; ++i) g_blit_yr_gray[i] = g_blit_yr[i];
    /* BINKGRAYSCALE parity: orig's grayscale blit reads 247 for Y=229 while its
       color blit reads the natural 248. Proven on the same content twice —
       bik_1.0m (color, 42 px at Y=229) matches only with 248, bik_gray_flag
       (grayscale, 34 px at Y=229, neutral chroma) matches only with 247; every
       other luma level agrees on both paths, so this is a single-entry delta. */
    g_blit_yr_gray[229] = 247;
    g_blit_ready = 1;
}

typedef void (*blit565_row_fn)(const u8*, const u8*, const u8*, u16*, int, int, int, int);
static void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int dstW, int gray);

/* Exact table-driven RGB565 row; no per-pixel div/mul. */
static blit565_row_fn blit_get_565_row(void) {
    blit_init_tables();
    return blit_row_565_tbl;
}

static void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int dstW, int gray) {
    /* Grayscale (BINKGRAYSCALE) 565 green: orig quantizes green to 6 bits with
       the low bit dropped, so the value is always EVEN and saturates at 62
       (not 63). The mask must be applied to the clamped 0..255 green BEFORE
       the >>2, so the top of the range lands on 62. Applying &~1 after a
       plain (g>>2) leaves 63 reachable and diverges for Y>=229 (12 Ys in the
       grayscale corpus). R/B come from the chroma tables and already match. */
    const int* yrTab = gray ? g_blit_yr_gray : g_blit_yr;
    int gshift = 2;
    int col;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        if (dc < 0 || dc >= dstW) continue;
        int yr = yrTab[yLine[col]];
        int ci = col >> 1;
        int r = yr + g_blit_trv[v0[ci]];
        int g = yr + g_blit_tgv[v0[ci]] + g_blit_tgu[u0[ci]];
        int b = yr + g_blit_tbu[u0[ci]];
        if (r < 0) r = 0; else if (r > 255) r = 255;
        if (g < 0) g = 0; else if (g > 255) g = 255;
        if (b < 0) b = 0; else if (b > 255) b = 255;
        /* Grayscale (BINKGRAYSCALE): orig's 6-bit green is always EVEN (the low
           bit is dropped), so it saturates at 62 not 63. Verified on all 2304000
           px of the grayscale corpus: orig G6 == (our G6 & ~1) on every pixel
           (our value is orig+1). The mask must land AFTER the shift so the top
           of the range becomes 62, not 63. */
        {
            int g6 = (g >> gshift) & (gray ? ~1 : ~0);
            dstLine[dc] = (u16)(((r >> 3) << 11) | (g6 << 5) | (b >> 3));
        }
    }
}

// ============================================================================
// RGB565
// ============================================================================

static void blit_yuv_to_rgb565(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 2;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int needScale = (srcW > dstW || srcH > height);
    int outW = needScale ? dstW : srcW;
    int outH = needScale ? height : srcH;
    int row, col;
    int gray = !!(bink->BinkType & BINKGRAYSCALE);
    blit565_row_fn rowfn = blit_get_565_row();

    for (row = 0; row < outH; row++) {
        int sy = needScale ? (row * srcH) / outH : row;
        int dstRow = y + row;
        if (sy < 0 || sy >= srcH || dstRow < 0 || dstRow >= height) continue;
        u16* dstLine = (u16*)(dst + dstRow * pitch);
        const u8* yLine = bink->YPlane + sy * yS;
        if (!yLine) continue;

        if (!needScale) {
            int uvRow = sy / 2;
            const u8* u0 = bink->UPlane + uvRow * uvS;
            const u8* v0 = bink->VPlane + uvRow * uvS;
            rowfn(yLine, u0, v0, dstLine, x, outW, dstW, gray);
        } else {
            const u8* uLine = bink->UPlane + (sy / 2) * uvS;
            const u8* vLine = bink->VPlane + (sy / 2) * uvS;
            for (col = 0; col < outW; col++) {
                int sx = (col * srcW) / outW;
                int dstCol = x + col;
                if (sx < 0 || sx >= srcW || dstCol < 0 || dstCol >= dstW) continue;
                int r, g, b;
                yuv_to_rgb(yLine[sx], uLine[sx / 2], vLine[sx / 2], &r, &g, &b);
                dstLine[dstCol] = (u16)(((r >> 3) << 11) | (((g >> 2)) << 5) | (b >> 3));
            }
        }
    }
}

// ============================================================================
// RGB888
// ============================================================================

static void blit_yuv_to_rgb888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 3;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int needScale = (srcW > dstW || srcH > height);
    int outW = needScale ? dstW : srcW;
    int outH = needScale ? height : srcH;
    int row, col;

    for (row = 0; row < outH; row++) {
        int sy = needScale ? (row * srcH) / outH : row;
        int dstRow = y + row;
        if (sy < 0 || sy >= srcH || dstRow < 0 || dstRow >= height) continue;
        u8* dstLine = dst + dstRow * pitch;
        const u8* yLine = bink->YPlane + sy * yS;
        if (!yLine) continue;

        if (!needScale) {
            int uvRow = sy / 2;
            const u8* u0 = bink->UPlane + uvRow * uvS;
            const u8* v0 = bink->VPlane + uvRow * uvS;
            for (col = 0; col < outW; col++) {
                int dstCol = x + col;
                if (dstCol < 0 || dstCol >= dstW) continue;
                int r, g, b;
                yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
                int off = dstCol * 3;
                dstLine[off] = (u8)b; dstLine[off + 1] = (u8)g; dstLine[off + 2] = (u8)r;
            }
        } else {
            const u8* uLine = bink->UPlane + (sy / 2) * uvS;
            const u8* vLine = bink->VPlane + (sy / 2) * uvS;
            for (col = 0; col < outW; col++) {
                int sx = (col * srcW) / outW;
                int dstCol = x + col;
                if (sx < 0 || sx >= srcW || dstCol < 0 || dstCol >= dstW) continue;
                int r, g, b;
                yuv_to_rgb(yLine[sx], uLine[sx / 2], vLine[sx / 2], &r, &g, &b);
                int off = dstCol * 3;
                dstLine[off] = (u8)b; dstLine[off + 1] = (u8)g; dstLine[off + 2] = (u8)r;
            }
        }
    }
}

// ============================================================================
// RGB8888
// ============================================================================

static void blit_yuv_to_rgb8888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 4;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int needScale = (srcW > dstW || srcH > height);
    int outW = needScale ? dstW : srcW;
    int outH = needScale ? height : srcH;
    int row, col;

    for (row = 0; row < outH; row++) {
        int sy = needScale ? (row * srcH) / outH : row;
        int dstRow = y + row;
        if (sy < 0 || sy >= srcH || dstRow < 0 || dstRow >= height) continue;
        u32* dstLine = (u32*)(dst + dstRow * pitch);
        const u8* yLine = bink->YPlane + sy * yS;
        if (!yLine) continue;

        if (!needScale) {
            int uvRow = sy / 2;
            const u8* u0 = bink->UPlane + uvRow * uvS;
            const u8* v0 = bink->VPlane + uvRow * uvS;
            for (col = 0; col < outW; col++) {
                int dstCol = x + col;
                if (dstCol < 0 || dstCol >= dstW) continue;
                int r, g, b;
                yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
                dstLine[dstCol] = (u32)((r << 16) | (g << 8) | b);
            }
        } else {
            const u8* uLine = bink->UPlane + (sy / 2) * uvS;
            const u8* vLine = bink->VPlane + (sy / 2) * uvS;
            for (col = 0; col < outW; col++) {
                int sx = (col * srcW) / outW;
                int dstCol = x + col;
                if (sx < 0 || sx >= srcW || dstCol < 0 || dstCol >= dstW) continue;
                int r, g, b;
                yuv_to_rgb(yLine[sx], uLine[sx / 2], vLine[sx / 2], &r, &g, &b);
                dstLine[dstCol] = (u32)((r << 16) | (g << 8) | b);
            }
        }
    }
}

// ============================================================================
// YV12 passthrough
// ============================================================================

static void blit_yuv_to_yv12(BINKSTRUCT* bink, u8* dst, int pitch, int height) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int uvW = srcW / 2;
    int uvH = srcH / 2;
    int row;

    for (row = 0; row < height && row < srcH; row++)
        memcpy(dst + row * pitch, bink->YPlane + row * yS, srcW);

    int vOff = pitch * height;
    for (row = 0; row < uvH; row++)
        memcpy(dst + vOff + row * (pitch / 2), bink->VPlane + row * uvS, uvW);

    int uOff = vOff + (pitch / 2) * uvH;
    for (row = 0; row < uvH; row++)
        memcpy(dst + uOff + row * (pitch / 2), bink->UPlane + row * uvS, uvW);
}

// ============================================================================
// Main dispatch
// ============================================================================

void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags) {
    if (!bink || !buffer) return;
    if (!bink->YPlane || !bink->UPlane || !bink->VPlane) return;

    switch (flags & BINKSURFACEMASK) {
    case BINKSURFACE565:  blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACE24:   blit_yuv_to_rgb888(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACE32:   blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACEYV12: blit_yuv_to_yv12(bink, (u8*)buffer, pitch, height); break;
    default:              blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y); break;
    }
}
