// ============================================================================
// bink_deblock_avx2.c — AVX2 deblock (compiled with /arch:AVX2)
// ============================================================================

#include "bink_deblock.h"
#include "bink_config.h"
#include <stdlib.h>
#include <immintrin.h>

// Horizontal pass: processes 8 block boundaries (64 bytes) per iteration.
// Boundaries sit at row[bx-1] (left) and row[bx] (right) for bx = 8, 16, ...
// Gather the 8 left and right bytes with a dword permute + byte shuffle,
// compute in 16-bit lanes, then scatter the updated bytes back with a blend.
static void deblock_horizontal_avx2(uint8_t* plane, int stride, int width, int height, int thresh) {
    const __m256i t = _mm256_set1_epi16((short)thresh);
    const __m256i three = _mm256_set1_epi16(3);
    const __m256i two = _mm256_set1_epi16(2);
    // Pick dwords 0, 2, 4, 6 of each 32-byte window so every boundary pair
    // (left, right) lands in bytes 0 and 1 of a dword.
    const __m256i gather_idx = _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6);
    // Per 128-bit lane: [L0,L1,L2,L3,R0,R1,R2,R3] from the picked dwords.
    const __m256i gather_mask = _mm256_setr_epi8(
        0, 4, 8, 12, 1, 5, 9, 13, -128, -128, -128, -128, -128, -128, -128, -128,
        0, 4, 8, 12, 1, 5, 9, 13, -128, -128, -128, -128, -128, -128, -128, -128);
    // Byte positions of block boundaries inside each 32-byte half: 0,1,8,9,... per lane.
    const __m256i blend_mask = _mm256_setr_epi8(
        -1, -1, 0, 0, 0, 0, 0, 0, -1, -1, 0, 0, 0, 0, 0, 0,
        -1, -1, 0, 0, 0, 0, 0, 0, -1, -1, 0, 0, 0, 0, 0, 0);
    // packed bytes: [newL0..newL7, newR0..newR7] in each lane.
    // Scatter masks pick the boundary values for the first and second 32-byte half.
    const __m256i scatter_mask0 = _mm256_setr_epi8(
        0, 8, -128, -128, -128, -128, -128, -128, 1, 9, -128, -128, -128, -128, -128, -128,
        2, 10, -128, -128, -128, -128, -128, -128, 3, 11, -128, -128, -128, -128, -128, -128);
    const __m256i scatter_mask1 = _mm256_setr_epi8(
        4, 12, -128, -128, -128, -128, -128, -128, 5, 13, -128, -128, -128, -128, -128, -128,
        6, 14, -128, -128, -128, -128, -128, -128, 7, 15, -128, -128, -128, -128, -128, -128);

    for (int by = 0; by < height; by++) {
        uint8_t* row = plane + by * stride;
        int bx = 8;
        // Loads at row + bx - 1 cover 64 bytes, so stop before the row end.
        for (; bx + 64 <= width; bx += 64) {
            uint8_t* p = row + bx - 1;
            __m256i v0 = _mm256_loadu_si256((const __m256i*)p);
            __m256i v1 = _mm256_loadu_si256((const __m256i*)(p + 32));

            __m256i g0 = _mm256_shuffle_epi8(_mm256_permutevar8x32_epi32(v0, gather_idx), gather_mask);
            __m256i g1 = _mm256_shuffle_epi8(_mm256_permutevar8x32_epi32(v1, gather_idx), gather_mask);
            __m128i comb = _mm_unpacklo_epi32(_mm256_castsi256_si128(g0),
                                              _mm256_castsi256_si128(g1));
            __m256i lr = _mm256_cvtepu8_epi16(comb);
            __m256i l16 = _mm256_permute2x128_si256(lr, lr, 0x00);
            __m256i r16 = _mm256_permute2x128_si256(lr, lr, 0x11);

            __m256i diff = _mm256_sub_epi16(r16, l16);
            __m256i skip = _mm256_cmpgt_epi16(_mm256_abs_epi16(diff), t);
            __m256i a = _mm256_srai_epi16(
                _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(l16, three), r16), two), 2);
            __m256i b = _mm256_srai_epi16(
                _mm256_add_epi16(_mm256_add_epi16(l16, _mm256_mullo_epi16(r16, three)), two), 2);
            __m256i new_l = _mm256_blendv_epi8(a, l16, skip);
            __m256i new_r = _mm256_blendv_epi8(b, r16, skip);

            __m128i packed = _mm_packus_epi16(_mm256_castsi256_si128(new_l),
                                              _mm256_castsi256_si128(new_r));
            __m256i pb = _mm256_broadcastsi128_si256(packed);

            __m256i out0 = _mm256_blendv_epi8(v0, _mm256_shuffle_epi8(pb, scatter_mask0), blend_mask);
            __m256i out1 = _mm256_blendv_epi8(v1, _mm256_shuffle_epi8(pb, scatter_mask1), blend_mask);
            _mm256_storeu_si256((__m256i*)p, out0);
            _mm256_storeu_si256((__m256i*)(p + 32), out1);
        }
        for (; bx < width; bx += 8) {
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
}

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
        deblock_horizontal_avx2(plane, stride, width, height, thresh);
        deblock_vertical_avx2(plane, stride, width, height, thresh);
    }
}
