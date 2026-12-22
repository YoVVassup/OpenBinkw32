// ============================================================================
// bink_deblock.c — deblocking filter
// ============================================================================

#include "bink_deblock.h"
#include "bink_config.h"
#include <stdlib.h>

#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#include <intrin.h>
#define BINK_X86 1
#else
#define BINK_X86 0
#endif

// Deblocking filter — smooth 8x8 block boundaries in YUV planes
// ============================================================================

void deblock_horizontal_scalar(uint8_t* plane, int stride, int width, int height, int thresh) {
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
}

static void deblock_vertical_scalar(uint8_t* plane, int stride, int width, int height, int thresh) {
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

static void deblock_plane_scalar(uint8_t* plane, int stride, int width, int height) {
    int passes = g_binkConfig.deblock_passes;
    int base = g_binkConfig.deblock_thresh;
    for (int pass = 0; pass < passes; pass++) {
        int thresh = base - pass * (base / passes);
        if (thresh < 3) thresh = 3;
        deblock_horizontal_scalar(plane, stride, width, height, thresh);
        deblock_vertical_scalar(plane, stride, width, height, thresh);
    }
}

#if BINK_X86
#include <emmintrin.h>

static void deblock_vertical_sse2(uint8_t* plane, int stride, int width, int height, int thresh) {
    __m128i t = _mm_set1_epi16((short)thresh);
    for (int by = 8; by < height; by += 8) {
        uint8_t* prev = plane + (by - 1) * stride;
        uint8_t* cur = plane + by * stride;
        int bx = 0;
        for (; bx + 16 <= width; bx += 16) {
            __m128i top = _mm_loadu_si128((const __m128i*)(prev + bx));
            __m128i bot = _mm_loadu_si128((const __m128i*)(cur + bx));
            __m128i top16_lo = _mm_unpacklo_epi8(top, _mm_setzero_si128());
            __m128i top16_hi = _mm_unpackhi_epi8(top, _mm_setzero_si128());
            __m128i bot16_lo = _mm_unpacklo_epi8(bot, _mm_setzero_si128());
            __m128i bot16_hi = _mm_unpackhi_epi8(bot, _mm_setzero_si128());

            __m128i diff_lo = _mm_sub_epi16(bot16_lo, top16_lo);
            __m128i diff_hi = _mm_sub_epi16(bot16_hi, top16_hi);
            __m128i adiff_lo = _mm_sub_epi16(_mm_max_epi16(diff_lo, _mm_setzero_si128()), _mm_min_epi16(diff_lo, _mm_setzero_si128()));
            __m128i adiff_hi = _mm_sub_epi16(_mm_max_epi16(diff_hi, _mm_setzero_si128()), _mm_min_epi16(diff_hi, _mm_setzero_si128()));
            __m128i skip_lo = _mm_cmpgt_epi16(adiff_lo, t);
            __m128i skip_hi = _mm_cmpgt_epi16(adiff_hi, t);

            __m128i a_lo = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(top16_lo, _mm_set1_epi16(3)), bot16_lo), _mm_set1_epi16(2)), 2);
            __m128i a_hi = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(top16_hi, _mm_set1_epi16(3)), bot16_hi), _mm_set1_epi16(2)), 2);
            __m128i b_lo = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(top16_lo, _mm_mullo_epi16(bot16_lo, _mm_set1_epi16(3))), _mm_set1_epi16(2)), 2);
            __m128i b_hi = _mm_srai_epi16(_mm_add_epi16(_mm_add_epi16(top16_hi, _mm_mullo_epi16(bot16_hi, _mm_set1_epi16(3))), _mm_set1_epi16(2)), 2);

            __m128i newtop_lo = _mm_or_si128(_mm_and_si128(skip_lo, top16_lo), _mm_andnot_si128(skip_lo, a_lo));
            __m128i newbot_lo = _mm_or_si128(_mm_and_si128(skip_lo, bot16_lo), _mm_andnot_si128(skip_lo, b_lo));
            __m128i newtop_hi = _mm_or_si128(_mm_and_si128(skip_hi, top16_hi), _mm_andnot_si128(skip_hi, a_hi));
            __m128i newbot_hi = _mm_or_si128(_mm_and_si128(skip_hi, bot16_hi), _mm_andnot_si128(skip_hi, b_hi));

            __m128i newtop = _mm_packus_epi16(newtop_lo, newtop_hi);
            __m128i newbot = _mm_packus_epi16(newbot_lo, newbot_hi);
            _mm_storeu_si128((__m128i*)(prev + bx), newtop);
            _mm_storeu_si128((__m128i*)(cur + bx), newbot);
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

static void deblock_plane_sse2(uint8_t* plane, int stride, int width, int height) {
    int passes = g_binkConfig.deblock_passes;
    int base = g_binkConfig.deblock_thresh;
    for (int pass = 0; pass < passes; pass++) {
        int thresh = base - pass * (base / passes);
        if (thresh < 3) thresh = 3;
        // horizontal boundaries (strided; scalar)
        deblock_horizontal_scalar(plane, stride, width, height, thresh);
        deblock_vertical_sse2(plane, stride, width, height, thresh);
    }
}
#endif

// AVX2 path (compiled separately with /arch:AVX2)
#if BINK_X86
extern void deblock_plane_avx2(uint8_t* plane, int stride, int width, int height);
#endif

static int has_sse2(void) {
#if defined(_M_X64) || defined(__x86_64__)
    return 1;
#elif BINK_X86
    int info[4];
    __cpuid(info, 1);
    return (info[3] & (1 << 26)) != 0;
#else
    return 0;
#endif
}

static int has_avx2(void) {
#if BINK_X86
    int info[4];
    __cpuid(info, 1);
    if (!(info[2] & (1 << 27))) return 0; // OSXSAVE
    if (!(info[2] & (1 << 28))) return 0; // AVX
    __cpuid(info, 7);
    if (!(info[1] & (1 << 5))) return 0; // AVX2
    // check XCR0
    {
        unsigned long long xcr0 = _xgetbv(0);
        if ((xcr0 & 0x6) != 0x6) return 0;
    }
    return 1;
#else
    return 0;
#endif
}

void deblock_plane(uint8_t* plane, int stride, int width, int height) {
#if BINK_X86
    // Cached CPU capability: -1 unknown, 0 scalar, 1 sse2, 2 avx2.
    // The ini simd= cap is applied on every call so it can force a slower
    // tier (for example sse2) for testing without a rebuild.
    static volatile long cpu_tier = -1;
    long tier = _InterlockedCompareExchange(&cpu_tier, -1, -1);
    if (tier == -1) {
        int detected = has_avx2() ? 2 : (has_sse2() ? 1 : 0);
        _InterlockedCompareExchange(&cpu_tier, (long)detected, -1);
        tier = _InterlockedCompareExchange(&cpu_tier, -1, -1);
    }
    if (tier == 2 && bink_simd_allows(3)) { deblock_plane_avx2(plane, stride, width, height); return; }
    if (tier >= 1 && bink_simd_allows(1)) { deblock_plane_sse2(plane, stride, width, height); return; }
#endif
    deblock_plane_scalar(plane, stride, width, height);
}
