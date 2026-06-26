// ============================================================================
// bink_blit.c — YUV to RGB blitting
//
// Converts decoded YUV planes to various RGB surface formats.
// Supports: RGB565 (16-bit), RGB888 (24-bit), RGB8888 (32-bit)
// ============================================================================

#include "binkw32.h"
#include <string.h>

// ============================================================================
// YUV to RGB conversion (BT.601)
// ============================================================================

static inline int clamp(int v) {
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

static inline void yuv_to_rgb(int y, int u, int v, int* r, int* g, int* b) {
    y -= 16;
    u -= 128;
    v -= 128;
    *r = clamp((298 * y + 409 * v + 128) >> 8);
    *g = clamp((298 * y - 100 * u - 208 * v + 128) >> 8);
    *b = clamp((298 * y + 516 * u + 128) >> 8);
}

// ============================================================================
// Blit YUV planes to RGB565 buffer
// ============================================================================

static void blit_yuv_to_rgb565(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 2; // 2 bytes per pixel for RGB565

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u16* dstLine = (u16*)(dst + row * pitch);
        const u8* yLine = bink->YPlane + sy * srcW;
        const u8* uLine = bink->UPlane + (sy / 2) * (srcW / 2);
        const u8* vLine = bink->VPlane + (sy / 2) * (srcW / 2);

        for (int col = 0; col < dstW - x && col < srcW - x; col++) {
            int sx = x + col;
            if (sx < 0) continue;

            int yp = yLine[sx];
            int up = uLine[sx / 2];
            int vp = vLine[sx / 2];

            int r, g, b;
            yuv_to_rgb(yp, up, vp, &r, &g, &b);

            // RGB565: RRRRRGGGGGGBBBBB
            dstLine[col] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }
}

// ============================================================================
// Blit YUV planes to RGB888 buffer
// ============================================================================

static void blit_yuv_to_rgb888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 3;

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u8* dstLine = dst + row * pitch;
        const u8* yLine = bink->YPlane + sy * srcW;
        const u8* uLine = bink->UPlane + (sy / 2) * (srcW / 2);
        const u8* vLine = bink->VPlane + (sy / 2) * (srcW / 2);

        for (int col = 0; col < dstW - x && col < srcW - x; col++) {
            int sx = x + col;
            if (sx < 0) continue;

            int yp = yLine[sx];
            int up = uLine[sx / 2];
            int vp = vLine[sx / 2];

            int r, g, b;
            yuv_to_rgb(yp, up, vp, &r, &g, &b);

            int offset = col * 3;
            dstLine[offset + 0] = (u8)b;
            dstLine[offset + 1] = (u8)g;
            dstLine[offset + 2] = (u8)r;
        }
    }
}

// ============================================================================
// Blit YUV planes to RGB8888 buffer
// ============================================================================

static void blit_yuv_to_rgb8888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 4;

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u32* dstLine = (u32*)(dst + row * pitch);
        const u8* yLine = bink->YPlane + sy * srcW;
        const u8* uLine = bink->UPlane + (sy / 2) * (srcW / 2);
        const u8* vLine = bink->VPlane + (sy / 2) * (srcW / 2);

        for (int col = 0; col < dstW - x && col < srcW - x; col++) {
            int sx = x + col;
            if (sx < 0) continue;

            int yp = yLine[sx];
            int up = uLine[sx / 2];
            int vp = vLine[sx / 2];

            int r, g, b;
            yuv_to_rgb(yp, up, vp, &r, &g, &b);

            dstLine[col] = (u32)(0xFF000000 | (r << 16) | (g << 8) | b);
        }
    }
}

// ============================================================================
// Main blit dispatch
// ============================================================================

void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags) {
    if (!bink || !buffer) return;

    int surfaceType = flags & BINKSURFACEMASK;

    switch (surfaceType) {
    case BINKSURFACE565:
        blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y);
        break;
    case BINKSURFACE24:
        blit_yuv_to_rgb888(bink, (u8*)buffer, pitch, height, x, y);
        break;
    case BINKSURFACE32:
        blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y);
        break;
    default:
        // Default to RGB565
        blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y);
        break;
    }
}
