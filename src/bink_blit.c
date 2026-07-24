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
    float fy = (float)y;
    float fu = (float)(u - 128);
    float fv = (float)(v - 128);
    int ri = (int)(fy + 1.402f * fv);
    int gi = (int)(fy - 0.344136f * fu - 0.714136f * fv);
    int bi = (int)(fy + 1.772f * fu);
    *r = clamp(ri);
    *g = clamp(gi);
    *b = clamp(bi);
}

// ============================================================================
// Blit YUV planes to RGB565 buffer
// ============================================================================

static void blit_yuv_to_rgb565(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int dstW = pitch / 2; // 2 bytes per pixel for RGB565
    int yS = bink->yStride;
    int uvS = bink->uvStride;

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u16* dstLine = (u16*)(dst + row * pitch);
        const u8* yLine = bink->YPlane + sy * yS;
        if (!yLine) continue;
        const u8* uLine = bink->UPlane + (sy / 2) * uvS;
        const u8* vLine = bink->VPlane + (sy / 2) * uvS;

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
    int yS = bink->yStride;
    int uvS = bink->uvStride;

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u8* dstLine = dst + row * pitch;
        const u8* yLine = bink->YPlane + sy * yS;
        const u8* uLine = bink->UPlane + (sy / 2) * uvS;
        const u8* vLine = bink->VPlane + (sy / 2) * uvS;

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
    int yS = bink->yStride;
    int uvS = bink->uvStride;

    for (int row = 0; row < height && row < srcH - y; row++) {
        int sy = y + row;
        if (sy < 0) continue;

        u32* dstLine = (u32*)(dst + row * pitch);
        const u8* yLine = bink->YPlane + sy * yS;
        const u8* uLine = bink->UPlane + (sy / 2) * uvS;
        const u8* vLine = bink->VPlane + (sy / 2) * uvS;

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
    if (!bink->YPlane || !bink->UPlane || !bink->VPlane) return;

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
    case BINKSURFACEYV12: {
        // YV12: Y plane, then V plane, then U plane (V before U!)
        int srcW = bink->Width;
        int srcH = bink->Height;
        int yS = bink->yStride;
        int uvS = bink->uvStride;
        int uvW = srcW / 2;
        int uvH = srcH / 2;

        u8* dst8 = (u8*)buffer;
        // Y plane
        for (int row = 0; row < height && row < srcH; row++) {
            memcpy(dst8 + row * pitch, bink->YPlane + row * yS, srcW);
        }
        // V plane (YV12 has V before U)
        int vOffset = pitch * height;
        for (int row = 0; row < uvH; row++) {
            memcpy(dst8 + vOffset + row * (pitch / 2),
                   bink->VPlane + row * uvS, uvW);
        }
        // U plane
        int uOffset = vOffset + (pitch / 2) * uvH;
        for (int row = 0; row < uvH; row++) {
            memcpy(dst8 + uOffset + row * (pitch / 2),
                   bink->UPlane + row * uvS, uvW);
        }
        break;
    }
    default:
        // Default to RGB565
        blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y);
        break;
    }
}
