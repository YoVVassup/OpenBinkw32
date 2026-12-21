// ============================================================================
// bink_deblock_avx2.c — AVX2 vertical deblock (compiled with /arch:AVX2)
// ============================================================================

#include "bink_deblock.h"
#include "bink_config.h"
#include <stdlib.h>
#include <immintrin.h>

static void deblock_vertical_avx2(uint8_t* plane, int stride, int width, int height, int thresh) {
    __m256i t = _mm256_set1_epi16((short)thresh);
    for (int by = 8; by < height; by += 8) {
        uint8_t* prev = plane + (by - 1) * stride;
        uint8_t* cur = plane + by * stride;
        int bx = 0;
        for (; bx + 32 <= width; bx += 32) {
            __m256i top = _mm256_loadu_si256((const __m256i*)(prev + bx));
            __m256i bot = _mm256_loadu_si256((const __m256i*)(cur + bx));
            __m256i top_lo = _mm256_unpacklo_epi8(top, _mm256_setzero_si256());
            __m256i top_hi = _mm256_unpackhi_epi8(top, _mm256_setzero_si256());
            __m256i bot_lo = _mm256_unpacklo_epi8(bot, _mm256_setzero_si256());
            __m256i bot_hi = _mm256_unpackhi_epi8(bot, _mm256_setzero_si256());

            __m256i diff_lo = _mm256_sub_epi16(bot_lo, top_lo);
            __m256i diff_hi = _mm256_sub_epi16(bot_hi, top_hi);
            __m256i adiff_lo = _mm256_abs_epi16(diff_lo);
            __m256i adiff_hi = _mm256_abs_epi16(diff_hi);
            __m256i skip_lo = _mm256_cmpgt_epi16(adiff_lo, t);
            __m256i skip_hi = _mm256_cmpgt_epi16(adiff_hi, t);

            __m256i a_lo = _mm256_srai_epi16(_mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(top_lo, _mm256_set1_epi16(3)), bot_lo), _mm256_set1_epi16(2)), 2);
            __m256i a_hi = _mm256_srai_epi16(_mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(top_hi, _mm256_set1_epi16(3)), bot_hi), _mm256_set1_epi16(2)), 2);
            __m256i b_lo = _mm256_srai_epi16(_mm256_add_epi16(_mm256_add_epi16(top_lo, _mm256_mullo_epi16(bot_lo, _mm256_set1_epi16(3))), _mm256_set1_epi16(2)), 2);
            __m256i b_hi = _mm256_srai_epi16(_mm256_add_epi16(_mm256_add_epi16(top_hi, _mm256_mullo_epi16(bot_hi, _mm256_set1_epi16(3))), _mm256_set1_epi16(2)), 2);

            __m256i newtop_lo = _mm256_or_si256(_mm256_and_si256(skip_lo, top_lo), _mm256_andnot_si256(skip_lo, a_lo));
            __m256i newbot_lo = _mm256_or_si256(_mm256_and_si256(skip_lo, bot_lo), _mm256_andnot_si256(skip_lo, b_lo));
            __m256i newtop_hi = _mm256_or_si256(_mm256_and_si256(skip_hi, top_hi), _mm256_andnot_si256(skip_hi, a_hi));
            __m256i newbot_hi = _mm256_or_si256(_mm256_and_si256(skip_hi, bot_hi), _mm256_andnot_si256(skip_hi, b_hi));

            __m256i newtop = _mm256_packus_epi16(newtop_lo, newtop_hi);
            __m256i newbot = _mm256_packus_epi16(newbot_lo, newbot_hi);
            _mm256_storeu_si256((__m256i*)(prev + bx), newtop);
            _mm256_storeu_si256((__m256i*)(cur + bx), newbot);
        }
        for (; bx < width; bx++) {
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

void deblock_plane_avx2(uint8_t* plane, int stride, int width, int height) {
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
        deblock_vertical_avx2(plane, stride, width, height, thresh);
    }
}
