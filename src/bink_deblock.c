// ============================================================================
// bink_deblock.c — deblocking filter
// ============================================================================

#include "bink_deblock.h"
#include "bink_config.h"
#include <stdlib.h>

// Deblocking filter — smooth 8x8 block boundaries in YUV planes
// ============================================================================

void deblock_plane(uint8_t* plane, int stride, int width, int height) {
    int passes = g_binkConfig.deblock_passes;
    int base = g_binkConfig.deblock_thresh;
    for (int pass = 0; pass < passes; pass++) {
        int thresh = base - pass * (base / passes);
        if (thresh < 3) thresh = 3;
        for (int by = 0; by < height; by++) {
            uint8_t* row = plane + by * stride;
            for (int bx = 8; bx < width; bx += 8) {
                int left = row[bx - 1];
                int right = row[bx];
                int diff = right - left;
                if (abs(diff) > thresh) continue;
                int a = (left * 3 + right + 2) >> 2;
                int b = (left + right * 3 + 2) >> 2;
                row[bx - 1] = (uint8_t)a;
                row[bx] = (uint8_t)b;
            }
        }
        for (int by = 8; by < height; by += 8) {
            uint8_t* prev = plane + (by - 1) * stride;
            uint8_t* cur = plane + by * stride;
            for (int bx = 0; bx < width; bx++) {
                int top = prev[bx];
                int bottom = cur[bx];
                int diff = bottom - top;
                if (abs(diff) > thresh) continue;
                int a = (top * 3 + bottom + 2) >> 2;
                int b = (top + bottom * 3 + 2) >> 2;
                prev[bx] = (uint8_t)a;
                cur[bx] = (uint8_t)b;
            }
        }
    }
}

