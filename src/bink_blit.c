// ============================================================================
// bink_blit.c — YUV to RGB blitting with conditional scaling
// ============================================================================

#include "binkw32.h"
#include "bink_config.h"
#include "bink_log.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

// bink_container.c — dirty-map row bound shared by every consumer.
int bink_dirty_map_rows_i(const BINKSTRUCT* bink);

static BINK_NOINLINE int clamp(int v) {
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

/* BINKRBINVERT (0x10000, set by the BIKf/BIKg marker): orig sub_1000D610
   (hexrays :18719-18760) swaps the LIVE chroma tables when the flag is set —
   trv<->tbu and tgv<->tgu (copied over the originals from the backup made at
   init, hexrays :17165) — so the blit computes
     r = yr + tbu[v],  g = yr + tgu[v] + tgv[u],  b = yr + trv[u]
   instead of the usual trv[v] / tgv[v]+tgu[u] / tbu[u]. Equivalently: normal
   formulas on (u,v) swapped, then R and B exchanged (G is symmetric under the
   double swap). Proven on oldfmt_f.bik (orig RGB565 0xFE19 vs our 0xFD99 —
   only G differed; with the swap both channels match byte-exact) while
   oldfmt_h.bik (no flag) needs the standard order. Updated per blit call like
   orig's per-call table swap (orig state guard dword_1004F13C). */
static int g_blit_rbinvert = 0;

static const int g_dither2[2][2] = { {0, 2}, {3, 1} };

static BINK_NOINLINE void yuv_to_rgb(int y, int u, int v, int* r, int* g, int* b) {
    /* BT.601 studio-range; verified byte-exact against the original DLL.
       yy is clamped ONLY at the low end (yy < 0 -> 0): the original does NOT
       clamp the super-white region (Y > 235 keeps yy = y-16 up to 239; final
       r/g/b clamp at 0..255 absorbs it). Proven on ra2mdre00.bik where the
       old [0,219] clamp diverged at 3698 pixels (Y=237..242), while all
       126 sampled Y<16 pixels require the low clamp (Agent.md f10/ra2 section). */
    int yy = y - 16;
    if (yy < 0) yy = 0;
    int yr = (38154 * yy) >> 15;
    if (g_blit_rbinvert) {
        *r = clamp(yr + (-8460928 + 66101 * v) / 32768);          /* tbu[v] */
        *g = clamp(yr + (1643136 - 12837 * v) / 32768
                     + (3409792 - 26639 * u) / 32768);             /* tgu[v] + tgv[u] */
        *b = clamp(yr + (-6694272 + 52299 * u) / 32768);           /* trv[u] */
    } else {
        int trv = (-6694272 + 52299 * v) / 32768;
        int tgv = (3409792 - 26639 * v) / 32768;
        int tgu = (1643136 - 12837 * u) / 32768;
        int tbu = (-8460928 + 66101 * u) / 32768;
        *r = clamp(yr + trv);
        *g = clamp(yr + tgv + tgu);
        *b = clamp(yr + tbu);
    }
}

/* --- Table-driven fast blit, byte-exact by construction -------------------
   Every entry is DERIVED from the verified-exact yuv_to_rgb() above, so the
   lookup path cannot drift from the reference. yr depends only on luma Y; the
   four chroma terms depend only on V or U. Per-pixel work is 4 table lookups
   + 2 adds + clamp — no multiply or divide. */
static int g_blit_yr[256];        /* yr indexed by raw Y (NO upper clamp, as yuv_to_rgb);
                                    ALSO the grayscale blit table for the tail pixels
                                    (col >= W&~7 or row >= H&~1: unmasked >>2) */
static int g_blit_yr_gray[256];   /* grayscale blit yr, MAIN 8x2-block body only; the
                                    Y=229 entry is 247, not 248 (tail reads g_blit_yr:
                                    248) */
static int g_blit_trv[256], g_blit_tgv[256], g_blit_tgu[256], g_blit_tbu[256];
static int g_blit_ready = 0;

static int g_27g_yr[256], g_27g_vr[256], g_27g_vg[256], g_27g_ug[256], g_27g_ub[256];
static const int g_27g_br = -1790;
static const int g_27g_bg = 1090;
static const int g_27g_bb = -2224;
static int g_blit27g = 0;
static int g_blit_uvpair = 0;

void blit_init_tables(void) {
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
    /* BINKGRAYSCALE parity: orig's grayscale BODY blit reads 247 for Y=229
       while its color blit reads the natural 248 (and so does the grayscale
       tail, see blit_yuv_to_rgb565). Proven on the same content twice —
       bik_1.0m (color, 42 px at Y=229) matches only with 248, bik_gray_flag
       (grayscale, 34 px at Y=229, neutral chroma) matches only with 247; every
       other luma level agrees on both paths, so this is a single-entry delta. */
    g_blit_yr_gray[229] = 247;
    for (i = 0; i < 256; ++i) {
        g_27g_yr[i] = (i * 4768) >> 9;
        g_27g_vr[i] = (i * 6536) >> 9;
        g_27g_vg[i] = (i * -3332) >> 9;
        g_27g_ug[i] = (i * -1604) >> 9;
        g_27g_ub[i] = (i * 8265) >> 9;
    }
    g_blit_ready = 1;
}

/* binkw32 2.7g conversion: raw Y/U/V + fixed-point coeffs (round(float*4096)),
   per-term floor(x*c/512), per-field int biases that bake the -16/-128 offsets;
   dither = the shared g_dither2 pattern added in the PACK domain (fit against
   12 uniform fills: 32bpp (S+2p)>>3, 565 R5/B5 (S+16p)>>6, G6 (S+8p)>>5,
   all field-clamped). rbinvert swaps the chroma terms like the 1.0q path. */
static BINK_NOINLINE void yuv_to_rgb_27g_s(int y, int u, int v, int* sr, int* sg, int* sb) {
    if (g_blit_rbinvert) {
        *sr = g_27g_yr[y] + g_27g_ub[v] + g_27g_br;
        *sg = g_27g_yr[y] + g_27g_ug[v] + g_27g_vg[u] + g_27g_bg;
        *sb = g_27g_yr[y] + g_27g_vr[u] + g_27g_bb;
    } else {
        *sr = g_27g_yr[y] + g_27g_vr[v] + g_27g_br;
        *sg = g_27g_yr[y] + g_27g_vg[v] + g_27g_ug[u] + g_27g_bg;
        *sb = g_27g_yr[y] + g_27g_ub[u] + g_27g_bb;
    }
}

static BINK_NOINLINE int s27_out8(int s, int p) {
    return clamp((s + 2 * p) >> 3);
}

static BINK_NOINLINE int s27_field(int s, int p, int bits) {
    int v = (s + ((16 * p) >> (8 - bits))) >> (11 - bits);
    int mx = (1 << bits) - 1;
    if (v < 0) return 0;
    if (v > mx) return mx;
    return v;
}

typedef void (*blit565_row_fn)(const u8*, const u8*, const u8*, u16*, int, int, int, int);
void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0);

/* Exact table-driven RGB565 row; no per-pixel div/mul. */
static BINK_NOINLINE blit565_row_fn blit_get_565_row(void);

static BINK_NOINLINE void blit_row_565_27g(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0) {
    int col;
    int ypar = y0 & 1;
    (void)gray;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        int ci = col >> 1;
        int p, sr, sg, sb, r5, g6, b5;
        if (dc < 0) continue;
        yuv_to_rgb_27g_s(yLine[col], u0[ci], v0[ci], &sr, &sg, &sb);
        p = g_dither2[ypar][col & 1];
        r5 = (sr + 16 * p) >> 6;
        g6 = (sg + 8 * p) >> 5;
        b5 = (sb + 16 * p) >> 6;
        if (r5 < 0) r5 = 0; else if (r5 > 31) r5 = 31;
        if (g6 < 0) g6 = 0; else if (g6 > 63) g6 = 63;
        if (b5 < 0) b5 = 0; else if (b5 > 31) b5 = 31;
        dstLine[dc] = (u16)((r5 << 11) | (g6 << 5) | b5);
    }
}

void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0) {
    /* Grayscale (BINKGRAYSCALE) 565 green, BODY pixels only (gray=1): the low
       bit is dropped AFTER the >>2, so the 6-bit green is always EVEN and
       saturates at 62, never 63. Masking the 8-bit green BEFORE the shift is
       NOT equivalent: it leaves 63 reachable and diverges for every clamped
       green >= 252 (Y >= 233 on neutral chroma).
       The caller (blit_yuv_to_rgb565) splits grayscale rows: the main body
       [0, W&~7) x [0, H&~1) is blitted with gray=1, everything outside
       (orig's scalar tail) with gray=0, which selects g_blit_yr -> plain
       unmasked >>2 (e.g. Y=229 -> 62, not 60). R/B come from the chroma
       tables and match on both paths. */
    const int* yrTab = gray ? g_blit_yr_gray : g_blit_yr;
    int gshift = 2;
    int col;
    int ri = g_blit_rbinvert;
    (void)y0;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        if (dc < 0) continue;
        int yr = yrTab[yLine[col]];
        int ci = col >> 1;
        int r, g, b;
        if (ri) {
            /* RBINVERT table swap (orig sub_1000D610): trv<->tbu, tgv<->tgu */
            r = yr + g_blit_tbu[v0[ci]];
            g = yr + g_blit_tgu[v0[ci]] + g_blit_tgv[u0[ci]];
            b = yr + g_blit_trv[u0[ci]];
        } else {
            r = yr + g_blit_trv[v0[ci]];
            g = yr + g_blit_tgv[v0[ci]] + g_blit_tgu[u0[ci]];
            b = yr + g_blit_tbu[u0[ci]];
        }
        if (r < 0) r = 0; else if (r > 255) r = 255;
        if (g < 0) g = 0; else if (g > 255) g = 255;
        if (b < 0) b = 0; else if (b > 255) b = 255;
        {
            int g6 = (g >> gshift) & (gray ? ~1 : ~0);
            dstLine[dc] = (u16)(((r >> 3) << 11) | (g6 << 5) | (b >> 3));
        }
    }
}

/* ---- SSE2 fast path (runtime-dispatched; C tables stay the reference) ----
   Recomputes the SAME integer math as the tables, 8 pixels per iteration:
     yr   = (38154 * max(y-16, 0)) >> 15
            (38154 = 32768 + 5386 -> (yy<<15 + yy*5386)>>15, exact)
     trv  = trunc((-6694272 + 52299*v) / 32768)
            (52299 = 65536 - 13237; C '/' truncates toward zero, so negative
             numerators need the +32767 bias before the arithmetic shift)
     tgv  = trunc(( 3409792 - 26639*v) / 32768)
     tgu  = trunc(( 1643136 - 12837*u) / 32768)
     tbu  = trunc((-8460928 + 66101*u) / 32768)
            (66101 = 65536 + 565)
   Formulas cross-checked for every x in 0..255 against the C table
   expressions (C:\Temp\opencode\verify_sse2_formulas.py). The 4x dword
   multiply-by-constant uses pmaddwd on the low word (value < 256 so the
   high word is zero). Gray Y=229 -> yr 247 (not 248) via a compare mask. */
#if defined(_M_IX86) || defined(_M_X64)
#define BINK_BLIT_SSE2 1
#include <immintrin.h>
#include <intrin.h>

static int g_blit_sse2 = -1;   /* -1 = not probed yet */

static BINK_NOINLINE int blit_detect_sse2(void) {
    int info[4];
    if (!bink_simd_allows(1)) return 0;     /* ini simd= cap */
    __cpuid(info, 1);
    return (info[3] & (1 << 26)) != 0;   /* EDX bit 26 = SSE2 */
}

/* 8 px of RGB565 row: same verified math as blit_row_565_sse2.
   Expanded twice per loop iteration (independent register sets)
   so both halves issue in parallel. */
#define BLIT565_8PX(YPTR, VPTR, UPTR, DSTPTR) do { \
    /* luma: 8 bytes -> 8 words -> clamp low -> two dword lanes */ \
    y_w = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(YPTR)), zero); \
    yy_w = _mm_max_epi16(_mm_sub_epi16(y_w, c16w), zero); \
    d0 = _mm_unpacklo_epi16(yy_w, zero); \
    d1 = _mm_unpackhi_epi16(yy_w, zero); \
    yr0 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d0, 15), \
        _mm_madd_epi16(d0, pm5386)), 15); \
    yr1 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d1, 15), \
        _mm_madd_epi16(d1, pm5386)), 15); \
    if (gray) { \
        mw = _mm_cmpeq_epi16(y_w, c229w); \
        md0 = _mm_unpacklo_epi16(mw, mw); \
        md1 = _mm_unpackhi_epi16(mw, mw); \
        yr0 = _mm_sub_epi32(yr0, _mm_and_si128(md0, grayAdj)); \
        yr1 = _mm_sub_epi32(yr1, _mm_and_si128(md1, grayAdj)); \
    } \
 \
    /* chroma: 4 shared samples -> 4 dwords -> duplicated dword pairs */ \
    v_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(VPTR)), zero); \
    u_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(UPTR)), zero); \
    vd = _mm_unpacklo_epi16(v_b, zero); \
    ud = _mm_unpacklo_epi16(u_b, zero); \
    vlo = _mm_unpacklo_epi32(vd, vd); \
    vhi = _mm_unpackhi_epi32(vd, vd); \
    ulo = _mm_unpacklo_epi32(ud, ud); \
    uhi = _mm_unpackhi_epi32(ud, ud); \
 \
    /* trv = trunc((-6694272 + (v<<16) - 13237*v) / 32768) */ \
    n = _mm_add_epi32(_mm_slli_epi32(vlo, 16), _mm_madd_epi16(vlo, pmN13237)); \
    n = _mm_add_epi32(n, kTrv); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    t0 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15); \
    n = _mm_add_epi32(_mm_slli_epi32(vhi, 16), _mm_madd_epi16(vhi, pmN13237)); \
    n = _mm_add_epi32(n, kTrv); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    t1 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15); \
    /* g += trunc((3409792 - 26639*v) / 32768) */ \
    n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vlo, pm26639)); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    g0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
    n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vhi, pm26639)); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    g1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
    r0 = _mm_add_epi32(yr0, t0); \
    r1 = _mm_add_epi32(yr1, t1); \
 \
    /* tgu = trunc((1643136 - 12837*u) / 32768) */ \
    n = _mm_sub_epi32(kTgu, _mm_madd_epi16(ulo, pm12837)); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    g0 = _mm_add_epi32(g0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
    n = _mm_sub_epi32(kTgu, _mm_madd_epi16(uhi, pm12837)); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    g1 = _mm_add_epi32(g1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
    /* b = yr + trunc((-8460928 + (u<<16) + 565*u) / 32768) */ \
    n = _mm_add_epi32(_mm_slli_epi32(ulo, 16), _mm_madd_epi16(ulo, pm565)); \
    n = _mm_add_epi32(n, kTbu); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    b0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
    n = _mm_add_epi32(_mm_slli_epi32(uhi, 16), _mm_madd_epi16(uhi, pm565)); \
    n = _mm_add_epi32(n, kTbu); \
    bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767); \
    b1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15)); \
 \
    /* channels stay in int16 for all y/u/v 0..255 (r -204..480, \
       g -153..432, b -258..534), so packs_epi32 saturates nothing and \
       the 0..255 clamp runs in the word domain (6 ops vs 36 dwords) */ \
    rw = _mm_packs_epi32(r0, r1); \
    gw = _mm_packs_epi32(g0, g1); \
    bw = _mm_packs_epi32(b0, b1); \
    rw = _mm_min_epi16(_mm_max_epi16(rw, zero), c255w); \
    gw = _mm_min_epi16(_mm_max_epi16(gw, zero), c255w); \
    bw = _mm_min_epi16(_mm_max_epi16(bw, zero), c255w); \
    if (ri) {          /* swapped tables: bw holds tbu[v] = final R */ \
        r50 = _mm_slli_epi16(_mm_srli_epi16(bw, 3), 11); \
        b50 = _mm_srli_epi16(rw, 3); \
    } else { \
        r50 = _mm_slli_epi16(_mm_srli_epi16(rw, 3), 11); \
        b50 = _mm_srli_epi16(bw, 3); \
    } \
    g60 = _mm_slli_epi16(_mm_srli_epi16(gw, 2), 5); \
    if (gray) g60 = _mm_and_si128(g60, grayMaskW); \
    pw = _mm_or_si128(_mm_or_si128(r50, g60), b50); \
    _mm_storeu_si128((__m128i*)(DSTPTR), pw); \
     \
} while (0)

void blit_row_565_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i c16w = _mm_set1_epi16(16);
    const __m128i c229w = _mm_set1_epi16(229);
    const __m128i c255w = _mm_set1_epi16(255);
    const __m128i pm5386 = _mm_set_epi16(0, 5386, 0, 5386, 0, 5386, 0, 5386);
    const __m128i pmN13237 = _mm_set_epi16(0, -13237, 0, -13237, 0, -13237, 0, -13237);
    const __m128i pm26639 = _mm_set_epi16(0, 26639, 0, 26639, 0, 26639, 0, 26639);
    const __m128i pm12837 = _mm_set_epi16(0, 12837, 0, 12837, 0, 12837, 0, 12837);
    const __m128i pm565 = _mm_set_epi16(0, 565, 0, 565, 0, 565, 0, 565);
    const __m128i c32767 = _mm_set1_epi32(32767);
    const __m128i kTrv = _mm_set1_epi32(-6694272);
    const __m128i kTgv = _mm_set1_epi32(3409792);
    const __m128i kTgu = _mm_set1_epi32(1643136);
    const __m128i kTbu = _mm_set1_epi32(-8460928);
    const __m128i grayMask = _mm_set1_epi32(~1);
    const __m128i grayMaskW = _mm_set1_epi16(~0x20); /* even G6: bit5 of pixel */
    const __m128i grayAdj = _mm_set1_epi32(gray ? 1 : 0);
    __m128i y_w, yy_w, d0, d1, yr0, yr1, mw, md0, md1;
    __m128i v_b, u_b, vd, ud, vlo, vhi, ulo, uhi;
    __m128i n, bias, t0, t1;
    __m128i r0, r1, g0, g1, b0, b1;
    __m128i r50, g60, b50, rw, gw, bw, pw;
    int col = 0;
    /* RBINVERT: orig swaps the live chroma tables (trv<->tbu, tgv<->tgu).
       In SIMD terms that is feeding the u-samples through the v-side
       expressions (and vice versa) and then exchanging the packed R5/B5
       fields — G is symmetric under the double swap, so gw is untouched. */
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    /* Clipped/offset rows keep the exact scalar path. */
    if (x0 != 0) {
        blit_row_565_tbl(yLine, u0, v0, dstLine, x0, outW, gray, y0);
        return;
    }

    for (; col + 16 <= outW; col += 16) {
        BLIT565_8PX(yLine + col, vSrc + (col >> 1), uSrc + (col >> 1),
            dstLine + col);
        BLIT565_8PX(yLine + col + 8, vSrc + (col >> 1) + 4,
            uSrc + (col >> 1) + 4, dstLine + col + 8);
    }
    if (col + 8 <= outW) {
        BLIT565_8PX(yLine + col, vSrc + (col >> 1), uSrc + (col >> 1),
            dstLine + col);
        col += 8;
    }

    if (col < outW)
        blit_row_565_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, gray, y0);
}

#undef BLIT565_8PX

/* ---- AVX2 fast path (runtime-dispatched; SSE2 stays the fallback) ----
   Same verified integer math as blit_row_565_sse2, 16 px per iteration.
   Caveat: AVX2 unpack/insert/permute work per 128-bit lane. d0/d1 therefore
   come out lane-shuffled ([y0..y3, y8..y11] / [y4..y7, y12..y15]); chroma
   dup pairs are built to match, and packs(r0, r1)'s lane-crossing then
   reassembles pixels in order -- no vpermq fixup. All madd coefficients use
   set1_epi16: the high word of every dword operand is 0, so
   lo*coef+hi*coef == lo*coef. */
static int g_blit_avx2 = -1;   /* -1 = not probed yet */

static BINK_NOINLINE int blit_detect_avx2(void) {
    int info[4];
    if (getenv("BINK_NO_AVX2")) return 0;     /* A/B bench escape hatch */
    if (!bink_simd_allows(3)) return 0;       /* ini simd= cap */
    __cpuid(info, 1);
    if (!(info[2] & (1 << 27))) return 0;     /* OSXSAVE: xgetbv safe */
    if (!(info[2] & (1 << 28))) return 0;     /* AVX */
    if ((_xgetbv(0) & 0x6) != 0x6) return 0;  /* OS saves XMM+YMM state */
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;         /* AVX2 */
}

void blit_row_565_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, int y0) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c16w = _mm256_set1_epi16(16);
    const __m256i c229w = _mm256_set1_epi16(229);
    const __m256i c255w = _mm256_set1_epi16(255);
    const __m256i c38154 = _mm256_set1_epi32(38154);
    const __m256i c52299 = _mm256_set1_epi32(52299);
    const __m256i c66101 = _mm256_set1_epi32(66101);
    const __m256i pm26639 = _mm256_set1_epi16(26639);
    const __m256i pm12837 = _mm256_set1_epi16(12837);
    const __m256i c32767 = _mm256_set1_epi32(32767);
    const __m256i kTrv = _mm256_set1_epi32(-6694272);
    const __m256i kTgv = _mm256_set1_epi32(3409792);
    const __m256i kTgu = _mm256_set1_epi32(1643136);
    const __m256i kTbu = _mm256_set1_epi32(-8460928);
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_565_tbl(yLine, u0, v0, dstLine, x0, outW, gray, y0);
        return;
    }

    if (!gray && !ri) {
        for (; col + 16 <= outW; col += 16) {
            __m256i y_w = _mm256_cvtepu8_epi16(
                _mm_loadu_si128((const __m128i*)(yLine + col)));
            __m256i yy_w = _mm256_max_epi16(_mm256_sub_epi16(y_w, c16w), zero);
            __m256i d0 = _mm256_unpacklo_epi16(yy_w, zero);
            __m256i d1 = _mm256_unpackhi_epi16(yy_w, zero);
            __m256i yr0 = _mm256_srai_epi32(_mm256_mullo_epi32(d0, c38154), 15);
            __m256i yr1 = _mm256_srai_epi32(_mm256_mullo_epi32(d1, c38154), 15);

            /* chroma: 8 shared samples per channel -> 8 dwords -> dup pairs.
               AVX2 unpack/insert work per 128-bit lane, so d0/d1 above are
               lane-shuffled: d0 = [y0..y3, y8..y11], d1 = [y4..y7, y12..y15].
               unpacklo/hi_epi32 on [v0..v7] yields vlo = [v0,v0,v1,v1,v4,v4,
               v5,v5] / vhi = [v2,v2,v3,v3,v6,v6,v7,v7], which pairs correctly
               with that shuffled layout (ci = 0,0,1,1,4,4,5,5 / 2,2,3,3,6,6,
               7,7). packs(r0, r1) then lane-crossing-reassembles pixel order:
               DEST = [px0-3, px4-7, px8-11, px12-15] -- no permute needed. */
            __m256i vd = _mm256_cvtepu8_epi32(
                _mm_loadl_epi64((const __m128i*)(vSrc + (col >> 1))));
            __m256i ud = _mm256_cvtepu8_epi32(
                _mm_loadl_epi64((const __m128i*)(uSrc + (col >> 1))));
            __m256i vlo = _mm256_unpacklo_epi32(vd, vd);
            __m256i vhi = _mm256_unpackhi_epi32(vd, vd);
            __m256i ulo = _mm256_unpacklo_epi32(ud, ud);
            __m256i uhi = _mm256_unpackhi_epi32(ud, ud);

            /* trv = trunc((52299*v - 6694272) / 32768) -- same value as
               (v<<16) + madd(v, -13237) + kTrv, one mullo instead of three;
               folded directly into r = yr + trv */
            __m256i n = _mm256_add_epi32(_mm256_mullo_epi32(vlo, c52299), kTrv);
            __m256i bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i r0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_add_epi32(_mm256_mullo_epi32(vhi, c52299), kTrv);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i r1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            /* g += trunc((3409792 - 26639*v) / 32768) */
            n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vlo, pm26639));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i g0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vhi, pm26639));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i g1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

            /* tgu = trunc((1643136 - 12837*u) / 32768) */
            n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(ulo, pm12837));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            g0 = _mm256_add_epi32(g0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(uhi, pm12837));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            g1 = _mm256_add_epi32(g1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            /* b = yr + trunc((66101*u - 8460928) / 32768) -- same value as
               (u<<16) + madd(u, 565) + kTbu, one mullo instead of three */
            n = _mm256_add_epi32(_mm256_mullo_epi32(ulo, c66101), kTbu);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i b0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_add_epi32(_mm256_mullo_epi32(uhi, c66101), kTbu);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i b1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

            /* word-domain clamp; packs(r0, r1) lane-crossing yields
               [px0-3, px4-7 | px8-11, px12-15] -- already pixel order thanks
               to the lane-shuffled d0/d1 + chroma pairing, no permute needed */
            __m256i rw = _mm256_packus_epi32(r0, r1);
            __m256i gw = _mm256_packus_epi32(g0, g1);
            __m256i bw = _mm256_packus_epi32(b0, b1);
            rw = _mm256_min_epi16(rw, c255w);
            gw = _mm256_min_epi16(gw, c255w);
            bw = _mm256_min_epi16(bw, c255w);
            {
                __m256i r50, g60, b50, pw;
                r50 = _mm256_slli_epi16(_mm256_srli_epi16(rw, 3), 11);
                b50 = _mm256_srli_epi16(bw, 3);
                g60 = _mm256_slli_epi16(_mm256_srli_epi16(gw, 2), 5);
                pw = _mm256_or_si256(_mm256_or_si256(r50, g60), b50);
                _mm256_storeu_si256((__m256i*)(dstLine + col), pw);
            }
        }

    } else {
        const __m256i grayMaskW = _mm256_set1_epi16(~0x20);
        const __m256i grayAdj = _mm256_set1_epi32(gray ? 1 : 0);
        for (; col + 16 <= outW; col += 16) {
            __m256i y_w = _mm256_cvtepu8_epi16(
                _mm_loadu_si128((const __m128i*)(yLine + col)));
            __m256i yy_w = _mm256_max_epi16(_mm256_sub_epi16(y_w, c16w), zero);
            __m256i d0 = _mm256_unpacklo_epi16(yy_w, zero);
            __m256i d1 = _mm256_unpackhi_epi16(yy_w, zero);
            __m256i yr0 = _mm256_srai_epi32(_mm256_mullo_epi32(d0, c38154), 15);
            __m256i yr1 = _mm256_srai_epi32(_mm256_mullo_epi32(d1, c38154), 15);
            if (gray) {
                __m256i mw = _mm256_cmpeq_epi16(y_w, c229w);
                yr0 = _mm256_sub_epi32(yr0, _mm256_and_si256(
                    _mm256_unpacklo_epi16(mw, mw), grayAdj));
                yr1 = _mm256_sub_epi32(yr1, _mm256_and_si256(
                    _mm256_unpackhi_epi16(mw, mw), grayAdj));
            }

            /* chroma: 8 shared samples per channel -> 8 dwords -> dup pairs.
               AVX2 unpack/insert work per 128-bit lane, so d0/d1 above are
               lane-shuffled: d0 = [y0..y3, y8..y11], d1 = [y4..y7, y12..y15].
               unpacklo/hi_epi32 on [v0..v7] yields vlo = [v0,v0,v1,v1,v4,v4,
               v5,v5] / vhi = [v2,v2,v3,v3,v6,v6,v7,v7], which pairs correctly
               with that shuffled layout (ci = 0,0,1,1,4,4,5,5 / 2,2,3,3,6,6,
               7,7). packs(r0, r1) then lane-crossing-reassembles pixel order:
               DEST = [px0-3, px4-7, px8-11, px12-15] -- no permute needed. */
            __m256i vd = _mm256_cvtepu8_epi32(
                _mm_loadl_epi64((const __m128i*)(vSrc + (col >> 1))));
            __m256i ud = _mm256_cvtepu8_epi32(
                _mm_loadl_epi64((const __m128i*)(uSrc + (col >> 1))));
            __m256i vlo = _mm256_unpacklo_epi32(vd, vd);
            __m256i vhi = _mm256_unpackhi_epi32(vd, vd);
            __m256i ulo = _mm256_unpacklo_epi32(ud, ud);
            __m256i uhi = _mm256_unpackhi_epi32(ud, ud);

            /* trv = trunc((52299*v - 6694272) / 32768) -- same value as
               (v<<16) + madd(v, -13237) + kTrv, one mullo instead of three;
               folded directly into r = yr + trv */
            __m256i n = _mm256_add_epi32(_mm256_mullo_epi32(vlo, c52299), kTrv);
            __m256i bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i r0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_add_epi32(_mm256_mullo_epi32(vhi, c52299), kTrv);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i r1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            /* g += trunc((3409792 - 26639*v) / 32768) */
            n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vlo, pm26639));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i g0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vhi, pm26639));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i g1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

            /* tgu = trunc((1643136 - 12837*u) / 32768) */
            n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(ulo, pm12837));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            g0 = _mm256_add_epi32(g0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(uhi, pm12837));
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            g1 = _mm256_add_epi32(g1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            /* b = yr + trunc((66101*u - 8460928) / 32768) -- same value as
               (u<<16) + madd(u, 565) + kTbu, one mullo instead of three */
            n = _mm256_add_epi32(_mm256_mullo_epi32(ulo, c66101), kTbu);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i b0 = _mm256_add_epi32(yr0,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
            n = _mm256_add_epi32(_mm256_mullo_epi32(uhi, c66101), kTbu);
            bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
            __m256i b1 = _mm256_add_epi32(yr1,
                _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

            /* word-domain clamp; packs(r0, r1) lane-crossing yields
               [px0-3, px4-7 | px8-11, px12-15] -- already pixel order thanks
               to the lane-shuffled d0/d1 + chroma pairing, no permute needed */
            __m256i rw = _mm256_packus_epi32(r0, r1);
            __m256i gw = _mm256_packus_epi32(g0, g1);
            __m256i bw = _mm256_packus_epi32(b0, b1);
            rw = _mm256_min_epi16(rw, c255w);
            gw = _mm256_min_epi16(gw, c255w);
            bw = _mm256_min_epi16(bw, c255w);
            {
                __m256i r50, g60, b50, pw;
                if (ri) {
                    r50 = _mm256_slli_epi16(_mm256_srli_epi16(bw, 3), 11);
                    b50 = _mm256_srli_epi16(rw, 3);
                } else {
                    r50 = _mm256_slli_epi16(_mm256_srli_epi16(rw, 3), 11);
                    b50 = _mm256_srli_epi16(bw, 3);
                }
                g60 = _mm256_slli_epi16(_mm256_srli_epi16(gw, 2), 5);
                if (gray) g60 = _mm256_and_si256(g60, grayMaskW);
                pw = _mm256_or_si256(_mm256_or_si256(r50, g60), b50);
                _mm256_storeu_si256((__m256i*)(dstLine + col), pw);
            }
        }

    }
    if (col < outW)
        blit_row_565_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, gray, y0);
}

static BINK_NOINLINE blit565_row_fn blit_get_565_row(void) {
    blit_init_tables();
    if (g_blit27g) return blit_row_565_27g;
    if (g_blit_avx2 < 0) g_blit_avx2 = blit_detect_avx2();
    if (g_blit_avx2) return blit_row_565_avx2;
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
    return g_blit_sse2 ? blit_row_565_sse2 : blit_row_565_tbl;
}

/* ---- RGB8888 (32bpp) row: scalar reference + SSE2 fast path ----
   Same verified integer math as blit_row_565_sse2, but the clamped 8-bit
   R/G/B are assembled into 32-bit BGRx/RGBx pixels instead of packed 565.
   Alpha (per-pixel APlane) and 2.7g stay on the scalar path. */
typedef void (*blit32_row_fn)(const u8*, const u8*, const u8*, u32*, int, int, int);

BINK_NOINLINE void blit_row_32_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed) {
    int col;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        int r, g, b;
        u32 px;
        if (dc < 0) continue;
        yuv_to_rgb(yLine[col], u0[col >> 1], v0[col >> 1], &r, &g, &b);
        if (reversed) px = (u32)((b << 16) | (g << 8) | r);
        else          px = (u32)((r << 16) | (g << 8) | b);
        dstLine[dc] = px;
    }
}

BINK_NOINLINE void blit_row_32_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i c16w = _mm_set1_epi16(16);
    const __m128i c255w = _mm_set1_epi16(255);
    const __m128i pm5386 = _mm_set_epi16(0, 5386, 0, 5386, 0, 5386, 0, 5386);
    const __m128i pmN13237 = _mm_set_epi16(0, -13237, 0, -13237, 0, -13237, 0, -13237);
    const __m128i pm26639 = _mm_set_epi16(0, 26639, 0, 26639, 0, 26639, 0, 26639);
    const __m128i pm12837 = _mm_set_epi16(0, 12837, 0, 12837, 0, 12837, 0, 12837);
    const __m128i pm565 = _mm_set_epi16(0, 565, 0, 565, 0, 565, 0, 565);
    const __m128i c32767 = _mm_set1_epi32(32767);
    const __m128i kTrv = _mm_set1_epi32(-6694272);
    const __m128i kTgv = _mm_set1_epi32(3409792);
    const __m128i kTgu = _mm_set1_epi32(1643136);
    const __m128i kTbu = _mm_set1_epi32(-8460928);
    __m128i y_w, yy_w, d0, d1, yr0, yr1, bias;
    __m128i v_b, u_b, vd, ud, vlo, vhi, ulo, uhi;
    __m128i n, t0, t1;
    __m128i r0, r1, g0, g1, b0, b1;
    __m128i R0, R1, G0, G1, B0, B1, hi, mid, lo, px;
    __m128i rw, gw, bw;
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_32_tbl(yLine, u0, v0, dstLine, x0, outW, reversed);
        return;
    }

    for (; col + 8 <= outW; col += 8) {
        y_w = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(yLine + col)), zero);
        yy_w = _mm_max_epi16(_mm_sub_epi16(y_w, c16w), zero);
        d0 = _mm_unpacklo_epi16(yy_w, zero);
        d1 = _mm_unpackhi_epi16(yy_w, zero);
        yr0 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d0, 15),
            _mm_madd_epi16(d0, pm5386)), 15);
        yr1 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d1, 15),
            _mm_madd_epi16(d1, pm5386)), 15);

        v_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(vSrc + (col >> 1))), zero);
        u_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(uSrc + (col >> 1))), zero);
        vd = _mm_unpacklo_epi16(v_b, zero);
        ud = _mm_unpacklo_epi16(u_b, zero);
        vlo = _mm_unpacklo_epi32(vd, vd);
        vhi = _mm_unpackhi_epi32(vd, vd);
        ulo = _mm_unpacklo_epi32(ud, ud);
        uhi = _mm_unpackhi_epi32(ud, ud);

        n = _mm_add_epi32(_mm_slli_epi32(vlo, 16), _mm_madd_epi16(vlo, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t0 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_add_epi32(_mm_slli_epi32(vhi, 16), _mm_madd_epi16(vhi, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t1 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vlo, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vhi, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        r0 = _mm_add_epi32(yr0, t0);
        r1 = _mm_add_epi32(yr1, t1);

        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(ulo, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(g0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(uhi, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(g1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(ulo, 16), _mm_madd_epi16(ulo, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(uhi, 16), _mm_madd_epi16(uhi, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));

        /* channels stay in int16 for all y/u/v 0..255 (see 565 kernel), so
           pack first and clamp 0..255 on words (9 ops vs 36 dwords); restore
           the dword lanes with unpacklo/hi_epi16 for pixel assembly */
        rw = _mm_packs_epi32(r0, r1);
        gw = _mm_packs_epi32(g0, g1);
        bw = _mm_packs_epi32(b0, b1);
        rw = _mm_min_epi16(_mm_max_epi16(rw, zero), c255w);
        gw = _mm_min_epi16(_mm_max_epi16(gw, zero), c255w);
        bw = _mm_min_epi16(_mm_max_epi16(bw, zero), c255w);

        /* rbinvert: the swapped sources put the final-R expression in b and
           the final-B expression in r; exchange them (G is symmetric). */
        if (ri) { px = rw; rw = bw; bw = px; }
        R0 = _mm_unpacklo_epi16(rw, zero); R1 = _mm_unpackhi_epi16(rw, zero);
        G0 = _mm_unpacklo_epi16(gw, zero); G1 = _mm_unpackhi_epi16(gw, zero);
        B0 = _mm_unpacklo_epi16(bw, zero); B1 = _mm_unpackhi_epi16(bw, zero);

        if (reversed) { hi = _mm_slli_epi32(B0, 16); lo = R0; }
        else          { hi = _mm_slli_epi32(R0, 16); lo = B0; }
        mid = _mm_slli_epi32(G0, 8);
        px = _mm_or_si128(_mm_or_si128(hi, mid), lo);
        _mm_storeu_si128((__m128i*)(dstLine + col), px);
        if (reversed) { hi = _mm_slli_epi32(B1, 16); lo = R1; }
        else          { hi = _mm_slli_epi32(R1, 16); lo = B1; }
        mid = _mm_slli_epi32(G1, 8);
        px = _mm_or_si128(_mm_or_si128(hi, mid), lo);
        _mm_storeu_si128((__m128i*)(dstLine + col + 4), px);
    }
    if (col < outW)
        blit_row_32_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, reversed);
}

void blit_row_32_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed);

static BINK_NOINLINE blit32_row_fn blit_get_32_row(void) {
    blit_init_tables();
    if (g_blit27g) return NULL;             /* 2.7g uses its own scalar path */
    if (g_blit_avx2 < 0) g_blit_avx2 = blit_detect_avx2();
    if (g_blit_avx2) return blit_row_32_avx2;
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
    return g_blit_sse2 ? blit_row_32_sse2 : blit_row_32_tbl;
}

/* ---- AVX2 fast path for 32bpp (runtime-dispatched; SSE2 stays the fallback)
   Same verified integer math as blit_row_32_sse2, 16 px per iteration.
   Lane caveats are identical to blit_row_565_avx2: d0/d1 come out
   lane-shuffled ([y0..y3, y8..y11] / [y4..y7, y12..y15]), the chroma dup
   pairs are built to match, and packs(r0, r1) reassembles the clamped
   words in pixel order. unpacklo/hi_epi16(r, zero) then yields
   R0 = [px0-3, px8-11], R1 = [px4-7, px12-15] per lane, so the two
   dword groups are lane-merged with permute2x128 (0x20 -> px0-7,
   0x31 -> px8-15) before the two 32B stores. */
void blit_row_32_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c16w = _mm256_set1_epi16(16);
    const __m256i c255w = _mm256_set1_epi16(255);
    const __m256i pm5386 = _mm256_set1_epi16(5386);
    const __m256i pmN13237 = _mm256_set1_epi16(-13237);
    const __m256i pm26639 = _mm256_set1_epi16(26639);
    const __m256i pm12837 = _mm256_set1_epi16(12837);
    const __m256i pm565 = _mm256_set1_epi16(565);
    const __m256i c32767 = _mm256_set1_epi32(32767);
    const __m256i kTrv = _mm256_set1_epi32(-6694272);
    const __m256i kTgv = _mm256_set1_epi32(3409792);
    const __m256i kTgu = _mm256_set1_epi32(1643136);
    const __m256i kTbu = _mm256_set1_epi32(-8460928);
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_32_tbl(yLine, u0, v0, dstLine, x0, outW, reversed);
        return;
    }

    for (; col + 16 <= outW; col += 16) {
        __m256i y_w = _mm256_cvtepu8_epi16(
            _mm_loadu_si128((const __m128i*)(yLine + col)));
        __m256i yy_w = _mm256_max_epi16(_mm256_sub_epi16(y_w, c16w), zero);
        __m256i d0 = _mm256_unpacklo_epi16(yy_w, zero);
        __m256i d1 = _mm256_unpackhi_epi16(yy_w, zero);
        __m256i yr0 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d0, 15), _mm256_madd_epi16(d0, pm5386)), 15);
        __m256i yr1 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d1, 15), _mm256_madd_epi16(d1, pm5386)), 15);

        /* 8 shared chroma samples per channel; lane-shuffled d0/d1 pair
           with vlo/vhi exactly as in blit_row_565_avx2 (ci = 0,0,1,1,4,4,
           5,5 / 2,2,3,3,6,6,7,7). */
        __m256i vd = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(vSrc + (col >> 1))));
        __m256i ud = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(uSrc + (col >> 1))));
        __m256i vlo = _mm256_unpacklo_epi32(vd, vd);
        __m256i vhi = _mm256_unpackhi_epi32(vd, vd);
        __m256i ulo = _mm256_unpacklo_epi32(ud, ud);
        __m256i uhi = _mm256_unpackhi_epi32(ud, ud);

        __m256i n = _mm256_add_epi32(_mm256_slli_epi32(vlo, 16),
            _mm256_madd_epi16(vlo, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        __m256i bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t0 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_add_epi32(_mm256_slli_epi32(vhi, 16),
            _mm256_madd_epi16(vhi, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t1 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vlo, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vhi, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        __m256i r0 = _mm256_add_epi32(yr0, t0);
        __m256i r1 = _mm256_add_epi32(yr1, t1);

        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(ulo, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g0 = _mm256_add_epi32(g0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(uhi, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g1 = _mm256_add_epi32(g1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(ulo, 16),
            _mm256_madd_epi16(ulo, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(uhi, 16),
            _mm256_madd_epi16(uhi, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

        /* word-domain clamp (channels fit int16 for all y/u/v 0..255) */
        __m256i rw = _mm256_packs_epi32(r0, r1);
        __m256i gw = _mm256_packs_epi32(g0, g1);
        __m256i bw = _mm256_packs_epi32(b0, b1);
        rw = _mm256_min_epi16(_mm256_max_epi16(rw, zero), c255w);
        gw = _mm256_min_epi16(_mm256_max_epi16(gw, zero), c255w);
        bw = _mm256_min_epi16(_mm256_max_epi16(bw, zero), c255w);

        /* rbinvert: swapped sources put the final-R expression in b and
           the final-B expression in r; exchange them (G is symmetric). */
        if (ri) { __m256i px = rw; rw = bw; bw = px; }
        {
            __m256i R0 = _mm256_unpacklo_epi16(rw, zero);
            __m256i R1 = _mm256_unpackhi_epi16(rw, zero);
            __m256i G0 = _mm256_unpacklo_epi16(gw, zero);
            __m256i G1 = _mm256_unpackhi_epi16(gw, zero);
            __m256i B0 = _mm256_unpacklo_epi16(bw, zero);
            __m256i B1 = _mm256_unpackhi_epi16(bw, zero);
            __m256i pA, pB;
            if (reversed) {
                pA = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(B0, 16), _mm256_slli_epi32(G0, 8)), R0);
                pB = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(B1, 16), _mm256_slli_epi32(G1, 8)), R1);
            } else {
                pA = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(R0, 16), _mm256_slli_epi32(G0, 8)), B0);
                pB = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(R1, 16), _mm256_slli_epi32(G1, 8)), B1);
            }
            _mm256_storeu_si256((__m256i*)(dstLine + col),
                _mm256_permute2x128_si256(pA, pB, 0x20));  /* px0-7 */
            _mm256_storeu_si256((__m256i*)(dstLine + col + 8),
                _mm256_permute2x128_si256(pA, pB, 0x31));  /* px8-15 */
        }
    }
    if (col < outW)
        blit_row_32_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, reversed);
}

typedef void (*blit24_row_fn)(const u8*, const u8*, const u8*, u8*, int, int, int);

BINK_NOINLINE void blit_row_24_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed) {
    int col;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        int r, g, b;
        u32 px;
        if (dc < 0) continue;
        yuv_to_rgb(yLine[col], u0[col >> 1], v0[col >> 1], &r, &g, &b);
        if (reversed) px = (u32)((b << 16) | (g << 8) | r);
        else          px = (u32)((r << 16) | (g << 8) | b);
        dstLine[dc * 3] = (u8)px;
        dstLine[dc * 3 + 1] = (u8)(px >> 8);
        dstLine[dc * 3 + 2] = (u8)(px >> 16);
    }
}

BINK_NOINLINE void blit_row_24_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i c16w = _mm_set1_epi16(16);
    const __m128i c255w = _mm_set1_epi16(255);
    const __m128i pm5386 = _mm_set_epi16(0, 5386, 0, 5386, 0, 5386, 0, 5386);
    const __m128i pmN13237 = _mm_set_epi16(0, -13237, 0, -13237, 0, -13237, 0, -13237);
    const __m128i pm26639 = _mm_set_epi16(0, 26639, 0, 26639, 0, 26639, 0, 26639);
    const __m128i pm12837 = _mm_set_epi16(0, 12837, 0, 12837, 0, 12837, 0, 12837);
    const __m128i pm565 = _mm_set_epi16(0, 565, 0, 565, 0, 565, 0, 565);
    const __m128i c32767 = _mm_set1_epi32(32767);
    const __m128i kTrv = _mm_set1_epi32(-6694272);
    const __m128i kTgv = _mm_set1_epi32(3409792);
    const __m128i kTgu = _mm_set1_epi32(1643136);
    const __m128i kTbu = _mm_set1_epi32(-8460928);
    const __m128i m24hi = _mm_set1_epi32(0x00FFFFFF);
    const __m128i m24w  = _mm_set1_epi32(0x0000FFFF);
    const __m128i m24b  = _mm_set1_epi32(0x000000FF);
    __m128i y_w, yy_w, d0, d1, yr0, yr1, bias;
    __m128i v_b, u_b, vd, ud, vlo, vhi, ulo, uhi;
    __m128i n, t0, t1;
    __m128i r0, r1, g0, g1, b0, b1;
    __m128i R0, R1, G0, G1, B0, B1, hi, mid, lo, px;
    __m128i rw, gw, bw;
    __m128i q, s, t, a, bb, c, s1, s2, xw;
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_24_tbl(yLine, u0, v0, dstLine, x0, outW, reversed);
        return;
    }

    for (; col + 8 <= outW; col += 8) {
        y_w = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(yLine + col)), zero);
        yy_w = _mm_max_epi16(_mm_sub_epi16(y_w, c16w), zero);
        d0 = _mm_unpacklo_epi16(yy_w, zero);
        d1 = _mm_unpackhi_epi16(yy_w, zero);
        yr0 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d0, 15),
            _mm_madd_epi16(d0, pm5386)), 15);
        yr1 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d1, 15),
            _mm_madd_epi16(d1, pm5386)), 15);

        v_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(vSrc + (col >> 1))), zero);
        u_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(uSrc + (col >> 1))), zero);
        vd = _mm_unpacklo_epi16(v_b, zero);
        ud = _mm_unpacklo_epi16(u_b, zero);
        vlo = _mm_unpacklo_epi32(vd, vd);
        vhi = _mm_unpackhi_epi32(vd, vd);
        ulo = _mm_unpacklo_epi32(ud, ud);
        uhi = _mm_unpackhi_epi32(ud, ud);

        n = _mm_add_epi32(_mm_slli_epi32(vlo, 16), _mm_madd_epi16(vlo, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t0 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_add_epi32(_mm_slli_epi32(vhi, 16), _mm_madd_epi16(vhi, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t1 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vlo, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vhi, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        r0 = _mm_add_epi32(yr0, t0);
        r1 = _mm_add_epi32(yr1, t1);

        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(ulo, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(g0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(uhi, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(g1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(ulo, 16), _mm_madd_epi16(ulo, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(uhi, 16), _mm_madd_epi16(uhi, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));

        /* channels stay in int16 for all y/u/v 0..255 (see 565 kernel), so
           pack first and clamp 0..255 on words (9 ops vs 36 dwords); restore
           the dword lanes with unpacklo/hi_epi16 for pixel assembly */
        rw = _mm_packs_epi32(r0, r1);
        gw = _mm_packs_epi32(g0, g1);
        bw = _mm_packs_epi32(b0, b1);
        rw = _mm_min_epi16(_mm_max_epi16(rw, zero), c255w);
        gw = _mm_min_epi16(_mm_max_epi16(gw, zero), c255w);
        bw = _mm_min_epi16(_mm_max_epi16(bw, zero), c255w);

        /* rbinvert: the swapped sources put the final-R expression in b and
           the final-B expression in r; exchange them (G is symmetric). */
        if (ri) { px = rw; rw = bw; bw = px; }
        R0 = _mm_unpacklo_epi16(rw, zero); R1 = _mm_unpackhi_epi16(rw, zero);
        G0 = _mm_unpacklo_epi16(gw, zero); G1 = _mm_unpackhi_epi16(gw, zero);
        B0 = _mm_unpacklo_epi16(bw, zero); B1 = _mm_unpackhi_epi16(bw, zero);

        if (reversed) { hi = _mm_slli_epi32(B0, 16); lo = R0; }
        else          { hi = _mm_slli_epi32(R0, 16); lo = B0; }
        mid = _mm_slli_epi32(G0, 8);
        px = _mm_or_si128(_mm_or_si128(hi, mid), lo);
        q = _mm_shuffle_epi32(px, _MM_SHUFFLE(0, 3, 2, 1));
        s = _mm_shuffle_epi32(px, _MM_SHUFFLE(1, 0, 3, 2));
        t = _mm_shuffle_epi32(px, _MM_SHUFFLE(2, 1, 0, 3));
        a = _mm_or_si128(_mm_and_si128(px, m24hi), _mm_slli_epi32(q, 24));
        bb = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(q, 8), m24w),
             _mm_slli_epi32(_mm_and_si128(s, m24w), 16));
        c = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(s, 16), m24b),
             _mm_slli_epi32(_mm_and_si128(t, m24hi), 8));
        s1 = _mm_unpacklo_epi32(a, bb);
        s2 = _mm_unpacklo_epi32(c, c);
        xw = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(s1), _mm_castsi128_ps(s2),
            _MM_SHUFFLE(1, 0, 1, 0)));
        _mm_storel_epi64((__m128i*)(dstLine + col * 3), xw);
        _mm_store_ss((float*)(dstLine + col * 3 + 8),
            _mm_shuffle_ps(_mm_castsi128_ps(xw), _mm_castsi128_ps(xw), _MM_SHUFFLE(2, 2, 2, 2)));

        if (reversed) { hi = _mm_slli_epi32(B1, 16); lo = R1; }
        else          { hi = _mm_slli_epi32(R1, 16); lo = B1; }
        mid = _mm_slli_epi32(G1, 8);
        px = _mm_or_si128(_mm_or_si128(hi, mid), lo);
        q = _mm_shuffle_epi32(px, _MM_SHUFFLE(0, 3, 2, 1));
        s = _mm_shuffle_epi32(px, _MM_SHUFFLE(1, 0, 3, 2));
        t = _mm_shuffle_epi32(px, _MM_SHUFFLE(2, 1, 0, 3));
        a = _mm_or_si128(_mm_and_si128(px, m24hi), _mm_slli_epi32(q, 24));
        bb = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(q, 8), m24w),
             _mm_slli_epi32(_mm_and_si128(s, m24w), 16));
        c = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(s, 16), m24b),
             _mm_slli_epi32(_mm_and_si128(t, m24hi), 8));
        s1 = _mm_unpacklo_epi32(a, bb);
        s2 = _mm_unpacklo_epi32(c, c);
        xw = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(s1), _mm_castsi128_ps(s2),
            _MM_SHUFFLE(1, 0, 1, 0)));
        _mm_storel_epi64((__m128i*)(dstLine + (col + 4) * 3), xw);
        _mm_store_ss((float*)(dstLine + (col + 4) * 3 + 8),
            _mm_shuffle_ps(_mm_castsi128_ps(xw), _mm_castsi128_ps(xw), _MM_SHUFFLE(2, 2, 2, 2)));
    }
    if (col < outW)
        blit_row_24_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col * 3, 0, outW - col, reversed);
}

/* ---- AVX2 fast path for 24bpp (runtime-dispatched; SSE2 stays the fallback)
   Same verified integer math as blit_row_24_sse2, 16 px per iteration.
   Lane caveats identical to blit_row_565_avx2 (lane-shuffled d0/d1 with
   matched chroma dup pairs); packs() reassembles the clamped words in
   pixel order, unpacklo/hi_epi16 gives R0 = [px0-3, px8-11],
   R1 = [px4-7, px12-15], assembled into pixel dwords px_A/px_B.
   vpshufb packs the 4 lane pixels (bytes 0,1,2 of each dword) into 12
   contiguous bytes + 4 pad; permute2x128 re-lays the lanes
   (0x20 -> [px0-3 | px4-7], 0x31 -> [px8-11 | px12-15]) and vpermd
   compacts the pad out so each 16B store spans pixels across groups:
     store1 = [px0-3 | px4-7[0..3]]          (dst+0)
     store2 = [px4-7[4..11] | px8-11[0..7]]  (dst+16)
     store3 = [px8-11[8..11] | px12-15]      (dst+32) */
void blit_row_24_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c16w = _mm256_set1_epi16(16);
    const __m256i c255w = _mm256_set1_epi16(255);
    const __m256i pm5386 = _mm256_set1_epi16(5386);
    const __m256i pmN13237 = _mm256_set1_epi16(-13237);
    const __m256i pm26639 = _mm256_set1_epi16(26639);
    const __m256i pm12837 = _mm256_set1_epi16(12837);
    const __m256i pm565 = _mm256_set1_epi16(565);
    const __m256i c32767 = _mm256_set1_epi32(32767);
    const __m256i kTrv = _mm256_set1_epi32(-6694272);
    const __m256i kTgv = _mm256_set1_epi32(3409792);
    const __m256i kTgu = _mm256_set1_epi32(1643136);
    const __m256i kTbu = _mm256_set1_epi32(-8460928);
    /* per-lane: bytes 0,1,2 of each of the 4 dwords, then zero pad */
    const __m256i sh24 = _mm256_setr_epi8(
        0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14,
        (char)0x80, (char)0x80, (char)0x80, (char)0x80,
        0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14,
        (char)0x80, (char)0x80, (char)0x80, (char)0x80);
    const __m256i cidx012_456 = _mm256_setr_epi32(0, 1, 2, 4, 5, 6, 0, 0);
    const __m256i cidx0123_4567 = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_24_tbl(yLine, u0, v0, dstLine, x0, outW, reversed);
        return;
    }

    for (; col + 16 <= outW; col += 16) {
        __m256i y_w = _mm256_cvtepu8_epi16(
            _mm_loadu_si128((const __m128i*)(yLine + col)));
        __m256i yy_w = _mm256_max_epi16(_mm256_sub_epi16(y_w, c16w), zero);
        __m256i d0 = _mm256_unpacklo_epi16(yy_w, zero);
        __m256i d1 = _mm256_unpackhi_epi16(yy_w, zero);
        __m256i yr0 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d0, 15), _mm256_madd_epi16(d0, pm5386)), 15);
        __m256i yr1 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d1, 15), _mm256_madd_epi16(d1, pm5386)), 15);

        /* 8 shared chroma samples per channel; lane-shuffled d0/d1 pair
           with vlo/vhi exactly as in blit_row_565_avx2 (ci = 0,0,1,1,4,4,
           5,5 / 2,2,3,3,6,6,7,7). */
        __m256i vd = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(vSrc + (col >> 1))));
        __m256i ud = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(uSrc + (col >> 1))));
        __m256i vlo = _mm256_unpacklo_epi32(vd, vd);
        __m256i vhi = _mm256_unpackhi_epi32(vd, vd);
        __m256i ulo = _mm256_unpacklo_epi32(ud, ud);
        __m256i uhi = _mm256_unpackhi_epi32(ud, ud);

        __m256i n = _mm256_add_epi32(_mm256_slli_epi32(vlo, 16),
            _mm256_madd_epi16(vlo, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        __m256i bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t0 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_add_epi32(_mm256_slli_epi32(vhi, 16),
            _mm256_madd_epi16(vhi, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t1 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vlo, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vhi, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        __m256i r0 = _mm256_add_epi32(yr0, t0);
        __m256i r1 = _mm256_add_epi32(yr1, t1);

        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(ulo, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g0 = _mm256_add_epi32(g0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(uhi, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g1 = _mm256_add_epi32(g1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(ulo, 16),
            _mm256_madd_epi16(ulo, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(uhi, 16),
            _mm256_madd_epi16(uhi, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

        /* word-domain clamp (channels fit int16 for all y/u/v 0..255) */
        __m256i rw = _mm256_packs_epi32(r0, r1);
        __m256i gw = _mm256_packs_epi32(g0, g1);
        __m256i bw = _mm256_packs_epi32(b0, b1);
        rw = _mm256_min_epi16(_mm256_max_epi16(rw, zero), c255w);
        gw = _mm256_min_epi16(_mm256_max_epi16(gw, zero), c255w);
        bw = _mm256_min_epi16(_mm256_max_epi16(bw, zero), c255w);

        /* rbinvert: swapped sources put the final-R expression in b and
           the final-B expression in r; exchange them (G is symmetric). */
        if (ri) { __m256i px = rw; rw = bw; bw = px; }
        {
            __m256i R0 = _mm256_unpacklo_epi16(rw, zero);
            __m256i R1 = _mm256_unpackhi_epi16(rw, zero);
            __m256i G0 = _mm256_unpacklo_epi16(gw, zero);
            __m256i G1 = _mm256_unpackhi_epi16(gw, zero);
            __m256i B0 = _mm256_unpacklo_epi16(bw, zero);
            __m256i B1 = _mm256_unpackhi_epi16(bw, zero);
            __m256i pA, pB;
            if (reversed) {
                pA = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(B0, 16), _mm256_slli_epi32(G0, 8)), R0);
                pB = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(B1, 16), _mm256_slli_epi32(G1, 8)), R1);
            } else {
                pA = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(R0, 16), _mm256_slli_epi32(G0, 8)), B0);
                pB = _mm256_or_si256(_mm256_or_si256(
                    _mm256_slli_epi32(R1, 16), _mm256_slli_epi32(G1, 8)), B1);
            }
            {
                __m256i A = _mm256_shuffle_epi8(pA, sh24);
                __m256i B = _mm256_shuffle_epi8(pB, sh24);
                __m256i X = _mm256_permute2x128_si256(A, B, 0x20);
                __m256i Y = _mm256_permute2x128_si256(A, B, 0x31);
                u8* d = dstLine + col * 3;
                _mm_storeu_si128((__m128i*)d,
                    _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(
                        X, cidx012_456)));
                /* dst+16 = [px4-7[4..11] | px8-11[0..7]] = lo64(X[5,6]) +
                   lo64(Y[0,1]) */
                _mm_storeu_si128((__m128i*)(d + 16), _mm_unpacklo_epi64(
                    _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(
                        X, _mm256_setr_epi32(5, 6, 0, 0, 0, 0, 0, 0))),
                    _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(
                        Y, cidx0123_4567))));
                _mm_storeu_si128((__m128i*)(d + 32),
                    _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(
                        Y, _mm256_setr_epi32(2, 4, 5, 6, 0, 0, 0, 0))));
            }
        }
    }
    if (col < outW)
        blit_row_24_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col * 3, 0, outW - col, reversed);
}

static BINK_NOINLINE blit24_row_fn blit_get_24_row(void) {
    blit_init_tables();
    if (g_blit27g) return NULL;
    if (g_blit_avx2 < 0) g_blit_avx2 = blit_detect_avx2();
    if (g_blit_avx2) return blit_row_24_avx2;
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
    return g_blit_sse2 ? blit_row_24_sse2 : blit_row_24_tbl;
}
#else
static BINK_NOINLINE blit565_row_fn blit_get_565_row(void) {
    blit_init_tables();
    if (g_blit27g) return blit_row_565_27g;
    return blit_row_565_tbl;
}
typedef void (*blit32_row_fn)(const u8*, const u8*, const u8*, u32*, int, int, int);
BINK_NOINLINE void blit_row_32_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u32* dstLine, int x0, int outW, int reversed) {
    int col;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        int r, g, b;
        u32 px;
        if (dc < 0) continue;
        yuv_to_rgb(yLine[col], u0[col >> 1], v0[col >> 1], &r, &g, &b);
        if (reversed) px = (u32)((b << 16) | (g << 8) | r);
        else          px = (u32)((r << 16) | (g << 8) | b);
        dstLine[dc] = px;
    }
}
static BINK_NOINLINE blit32_row_fn blit_get_32_row(void) {
    blit_init_tables();
    if (g_blit27g) return NULL;
    return blit_row_32_tbl;
}
typedef void (*blit24_row_fn)(const u8*, const u8*, const u8*, u8*, int, int, int);
BINK_NOINLINE void blit_row_24_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u8* dstLine, int x0, int outW, int reversed) {
    int col;
    for (col = 0; col < outW; ++col) {
        int dc = x0 + col;
        int r, g, b;
        u32 px;
        if (dc < 0) continue;
        yuv_to_rgb(yLine[col], u0[col >> 1], v0[col >> 1], &r, &g, &b);
        if (reversed) px = (u32)((b << 16) | (g << 8) | r);
        else          px = (u32)((r << 16) | (g << 8) | b);
        dstLine[dc * 3] = (u8)px;
        dstLine[dc * 3 + 1] = (u8)(px >> 8);
        dstLine[dc * 3 + 2] = (u8)(px >> 16);
    }
}
static BINK_NOINLINE blit24_row_fn blit_get_24_row(void) {
    blit_init_tables();
    if (g_blit27g) return NULL;
    return blit_row_24_tbl;
}
#endif

static BINK_NOINLINE int blit_uv_row(int row) {
    return g_blit_uvpair ? ((row & ~3) >> 1) : (row >> 1);
}

// ============================================================================
// RGB565
// ============================================================================

static void blit_yuv_to_rgb565(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y, int rx, int ry, int rw, int rh) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row;
    int gray = !!(bink->BinkType & BINKGRAYSCALE);
    blit565_row_fn rowfn = blit_get_565_row();
    int x1 = rx + rw, y1 = ry + rh;

    (void)height;  /* orig blits srcW x srcH 1:1; destheight only flips a
                      negative pitch (binkread.c:2833-2837, 2866-2869). */
    if (x1 > srcW) x1 = srcW;
    if (y1 > srcH) y1 = srcH;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    /* Grayscale: orig blit uses U=V=128 (neutral chroma) regardless of plane
       content. On the skip-decode path the open-block planes are zeroed, but
       orig still produces neutral-chroma output (div_0031: orig=0000 vs
       ours=04C0 at Y=0/U=V=0). Force neutral here; on decoded frames the
       planes are already 128, so this is a no-op for them. */
    static u8 neutralChroma[8192];
    static int neutralInit = 0;
    if (gray && !neutralInit) {
        memset(neutralChroma, 128, sizeof(neutralChroma));
        neutralInit = 1;
    }
    for (row = ry; row < y1; row++) {
        int dstRow = y + row;
        int uvRow = blit_uv_row(row);
        const u8* yLine = bink->YPlane + row * yS;
        const u8* uPtr, *vPtr;
        u16* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = (u16*)(dst + dstRow * pitch);
        if (gray) {
            /* All bytes are 128; rowfn indexes u0[col>>1] up to outW/2. */
            uPtr = neutralChroma;
            vPtr = neutralChroma;
        } else {
            uPtr = bink->UPlane + uvRow * uvS + (rx >> 1);
            vPtr = bink->VPlane + uvRow * uvS + (rx >> 1);
        }
        rowfn(yLine + rx, uPtr, vPtr,
            dstLine, x + rx, x1 - rx, gray, row);
    }
}

// ============================================================================
// RGB888
// ============================================================================

static BINK_NOINLINE int blit_alpha(BINKSTRUCT* bink, int row, int col) {
    if (!bink->APlane) return 0;
    return bink->APlane[row * bink->yStride + col];
}

static BINK_NOINLINE void blit_yuv_to_rgb888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y, int reversed, int rx, int ry, int rw, int rh) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row, col;
    blit24_row_fn rowfn;
    int x1 = rx + rw, y1 = ry + rh;

    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    if (x1 > srcW) x1 = srcW;
    if (y1 > srcH) y1 = srcH;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    rowfn = blit_get_24_row();
    if (rowfn && x == 0) {
        for (row = ry; row < y1; row++) {
            int dstRow = y + row;
            int uvRow = blit_uv_row(row);
            const u8* yLine = bink->YPlane + row * yS;
            u8* dstLine;
            if (dstRow < 0 || !yLine) continue;
            dstLine = dst + dstRow * pitch;
            rowfn(yLine + rx, bink->UPlane + uvRow * uvS + (rx >> 1),
                bink->VPlane + uvRow * uvS + (rx >> 1),
                dstLine, x + rx, x1 - rx, reversed);
        }
        return;
    }
    for (row = ry; row < y1; row++) {
        int dstRow = y + row;
        int uvRow = blit_uv_row(row);
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u8* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = dst + dstRow * pitch;
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        for (col = rx; col < x1; col++) {
            int dstCol = x + col;
            int r, g, b, off;
            if (dstCol < 0) continue;
            if (g_blit27g) {
                int sr, sg, sb, p = g_dither2[row & 1][col & 1];
                yuv_to_rgb_27g_s(yLine[col], u0[col / 2], v0[col / 2], &sr, &sg, &sb);
                r = s27_out8(sr, p);
                g = s27_out8(sg, p);
                b = s27_out8(sb, p);
            } else {
                yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
            }
            off = dstCol * 3;
            if (reversed) {
                dstLine[off] = (u8)r; dstLine[off + 1] = (u8)g; dstLine[off + 2] = (u8)b;
            } else {
                dstLine[off] = (u8)b; dstLine[off + 1] = (u8)g; dstLine[off + 2] = (u8)r;
            }
        }
    }
}

// ============================================================================
// RGB8888
// ============================================================================

static BINK_NOINLINE void blit_yuv_to_rgb8888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y, int reversed, int alpha,
    int rx, int ry, int rw, int rh) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row, col;
    blit32_row_fn rowfn;
    int x1 = rx + rw, y1 = ry + rh;

    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    if (x1 > srcW) x1 = srcW;
    if (y1 > srcH) y1 = srcH;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    /* SSE2/table row path: only when no per-pixel alpha and no 2.7g dither,
       both of which need the scalar loop below. */
    rowfn = (!alpha) ? blit_get_32_row() : NULL;
    if (rowfn && x == 0) {
        for (row = ry; row < y1; row++) {
            int dstRow = y + row;
            int uvRow = blit_uv_row(row);
            const u8* yLine = bink->YPlane + row * yS;
            u32* dstLine;
            if (dstRow < 0 || !yLine) continue;
            dstLine = (u32*)(dst + dstRow * pitch);
            rowfn(yLine + rx, bink->UPlane + uvRow * uvS + (rx >> 1),
                bink->VPlane + uvRow * uvS + (rx >> 1),
                dstLine, x + rx, x1 - rx, reversed);
        }
        return;
    }
    for (row = ry; row < y1; row++) {
        int dstRow = y + row;
        int uvRow = blit_uv_row(row);
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u32* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = (u32*)(dst + dstRow * pitch);
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        for (col = rx; col < x1; col++) {
            int dstCol = x + col;
            int r, g, b;
            u32 px;
            if (dstCol < 0) continue;
            if (g_blit27g) {
                int sr, sg, sb, p = g_dither2[row & 1][col & 1];
                yuv_to_rgb_27g_s(yLine[col], u0[col / 2], v0[col / 2], &sr, &sg, &sb);
                r = s27_out8(sr, p);
                g = s27_out8(sg, p);
                b = s27_out8(sb, p);
            } else {
                yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
            }
            if (reversed) px = (u32)((b << 16) | (g << 8) | r);
            else          px = (u32)((r << 16) | (g << 8) | b);
            if (alpha) px |= (u32)blit_alpha(bink, row, col) << 24;
            else if (g_blit27g) px |= 0xFF000000u;
            dstLine[dstCol] = px;
        }
    }
}

// ============================================================================
// YV12 passthrough
// ============================================================================

static BINK_NOINLINE void blit_yuv_to_yv12(BINKSTRUCT* bink, u8* dst, int pitch, int height) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int uvW = srcW / 2;
    int uvH = srcH / 2;
    int yCopyW = srcW & ~1;
    int yCopyH = srcH & ~1;
    int row;
    int vOff;
    int uOff;

    for (row = 0; row < yCopyH; row++)
        memcpy(dst + row * pitch, bink->YPlane + row * yS, yCopyW);

    vOff = pitch * height;
    for (row = 0; row < uvH; row++)
        memcpy(dst + vOff + row * (pitch / 2), bink->VPlane + row * uvS, uvW);

    uOff = vOff + ((((pitch >> 1) - 2 * (pitch & 1)) * height) >> 1);
    for (row = 0; row < uvH; row++)
        memcpy(dst + uOff + row * (pitch / 2), bink->UPlane + row * uvS, uvW);
}

// ============================================================================
// Generic 16bpp (555 / 655 / 664 / 5551 / 4444) and packed YUV surfaces
// ============================================================================

static const BLIT16FMT g_fmt555  = { 10, 5, 5, 5,  0, 5,  0, 0 };
static const BLIT16FMT g_fmt655  = { 11, 5, 6, 5,  0, 6,  0, 0 };
static const BLIT16FMT g_fmt664  = { 12, 4, 6, 6,  0, 6,  0, 0 };
static const BLIT16FMT g_fmt5551 = { 10, 5, 5, 5,  0, 5, 15, 1 };
static const BLIT16FMT g_fmt4444 = {  8, 4, 4, 4,  0, 4, 12, 4 };

typedef void (*blit16_row_fn)(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f);

/* Scalar row reference: same per-pixel math as blit_yuv_to_rgb16's loop,
   without the per-pixel alpha and 2.7g paths (the caller only picks a row
   fn for plain aBits==0 formats and never for 2.7g). External linkage: the
   unit tests compare it against blit_row_16_sse2. */
void blit_row_16_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f) {
    int col;
    const int* yrTab = gray ? g_blit_yr_gray : g_blit_yr;
    int ri = g_blit_rbinvert;
    for (col = 0; col < outW; col++) {
        int dc = x0 + col;
        int yr, ci, r, g, b;
        if (dc < 0) continue;
        ci = col >> 1;
        yr = yrTab[yLine[col]];
        if (ri) {
            r = yr + g_blit_tbu[v0[ci]];
            g = yr + g_blit_tgu[v0[ci]] + g_blit_tgv[u0[ci]];
            b = yr + g_blit_trv[u0[ci]];
        } else {
            r = yr + g_blit_trv[v0[ci]];
            g = yr + g_blit_tgv[v0[ci]] + g_blit_tgu[u0[ci]];
            b = yr + g_blit_tbu[u0[ci]];
        }
        if (r < 0) r = 0; else if (r > 255) r = 255;
        r >>= (8 - f->rBits);
        if (g < 0) g = 0; else if (g > 255) g = 255;
        g >>= (8 - f->gBits);
        if (b < 0) b = 0; else if (b > 255) b = 255;
        b >>= (8 - f->bBits);
        if (gray) g &= ~1;
        dstLine[dc] = (u16)((r << f->rShift) | (g << f->gShift) | (b << f->bShift));
    }
}

/* SIMD row path: same verified integer math as blit_row_565_sse2 (the LUT
   scalar path and the madd path are bit-exact for 0..255 inputs), then the
   field packing follows the runtime BLIT16FMT shifts (srl/sll take their
   count from an xmm register). rbinvert swaps the sources and exchanges the
   finished R/B words before the per-format shifts, mirroring the scalar
   r = yr + tbu[...] / b = yr + trv[...] swap under the format's own bits.
   External linkage: unit-tested against blit_row_16_tbl. */
void blit_row_16_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i c16w = _mm_set1_epi16(16);
    const __m128i c229w = _mm_set1_epi16(229);
    const __m128i c255w = _mm_set1_epi16(255);
    const __m128i cFFFE = _mm_set1_epi16(-2);   /* gray g &= ~1 field mask */
    const __m128i pm5386 = _mm_set_epi16(0, 5386, 0, 5386, 0, 5386, 0, 5386);
    const __m128i pmN13237 = _mm_set_epi16(0, -13237, 0, -13237, 0, -13237, 0, -13237);
    const __m128i pm26639 = _mm_set_epi16(0, 26639, 0, 26639, 0, 26639, 0, 26639);
    const __m128i pm12837 = _mm_set_epi16(0, 12837, 0, 12837, 0, 12837, 0, 12837);
    const __m128i pm565 = _mm_set_epi16(0, 565, 0, 565, 0, 565, 0, 565);
    const __m128i c32767 = _mm_set1_epi32(32767);
    const __m128i kTrv = _mm_set1_epi32(-6694272);
    const __m128i kTgv = _mm_set1_epi32(3409792);
    const __m128i kTgu = _mm_set1_epi32(1643136);
    const __m128i kTbu = _mm_set1_epi32(-8460928);
    const __m128i grayAdj = _mm_set1_epi32(gray ? 1 : 0);
    __m128i y_w, yy_w, d0, d1, yr0, yr1, mw, md0, md1;
    __m128i v_b, u_b, vd, ud, vlo, vhi, ulo, uhi;
    __m128i n, bias, t0, t1;
    __m128i r0, r1, g0, g1, b0, b1;
    __m128i rw, gw, bw, pw, cnt;
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_16_tbl(yLine, u0, v0, dstLine, x0, outW, gray, f);
        return;
    }

    for (; col + 8 <= outW; col += 8) {
        y_w = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(yLine + col)), zero);
        yy_w = _mm_max_epi16(_mm_sub_epi16(y_w, c16w), zero);
        d0 = _mm_unpacklo_epi16(yy_w, zero);
        d1 = _mm_unpackhi_epi16(yy_w, zero);
        yr0 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d0, 15),
            _mm_madd_epi16(d0, pm5386)), 15);
        yr1 = _mm_srai_epi32(_mm_add_epi32(_mm_slli_epi32(d1, 15),
            _mm_madd_epi16(d1, pm5386)), 15);
        if (gray) {
            mw = _mm_cmpeq_epi16(y_w, c229w);
            md0 = _mm_unpacklo_epi16(mw, mw);
            md1 = _mm_unpackhi_epi16(mw, mw);
            yr0 = _mm_sub_epi32(yr0, _mm_and_si128(md0, grayAdj));
            yr1 = _mm_sub_epi32(yr1, _mm_and_si128(md1, grayAdj));
        }

        v_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(vSrc + (col >> 1))), zero);
        u_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(uSrc + (col >> 1))), zero);
        vd = _mm_unpacklo_epi16(v_b, zero);
        ud = _mm_unpacklo_epi16(u_b, zero);
        vlo = _mm_unpacklo_epi32(vd, vd);
        vhi = _mm_unpackhi_epi32(vd, vd);
        ulo = _mm_unpacklo_epi32(ud, ud);
        uhi = _mm_unpackhi_epi32(ud, ud);

        n = _mm_add_epi32(_mm_slli_epi32(vlo, 16), _mm_madd_epi16(vlo, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t0 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_add_epi32(_mm_slli_epi32(vhi, 16), _mm_madd_epi16(vhi, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t1 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vlo, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vhi, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        r0 = _mm_add_epi32(yr0, t0);
        r1 = _mm_add_epi32(yr1, t1);

        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(ulo, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(g0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(uhi, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(g1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(ulo, 16), _mm_madd_epi16(ulo, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(uhi, 16), _mm_madd_epi16(uhi, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));

        rw = _mm_packs_epi32(r0, r1);
        gw = _mm_packs_epi32(g0, g1);
        bw = _mm_packs_epi32(b0, b1);
        rw = _mm_min_epi16(_mm_max_epi16(rw, zero), c255w);
        gw = _mm_min_epi16(_mm_max_epi16(gw, zero), c255w);
        bw = _mm_min_epi16(_mm_max_epi16(bw, zero), c255w);
        if (ri) { pw = rw; rw = bw; bw = pw; }
        cnt = _mm_cvtsi32_si128(8 - f->rBits);
        rw = _mm_srl_epi16(rw, cnt);
        cnt = _mm_cvtsi32_si128(8 - f->gBits);
        gw = _mm_srl_epi16(gw, cnt);
        cnt = _mm_cvtsi32_si128(8 - f->bBits);
        bw = _mm_srl_epi16(bw, cnt);
        if (gray) gw = _mm_and_si128(gw, cFFFE);
        cnt = _mm_cvtsi32_si128(f->rShift);
        rw = _mm_sll_epi16(rw, cnt);
        cnt = _mm_cvtsi32_si128(f->gShift);
        gw = _mm_sll_epi16(gw, cnt);
        cnt = _mm_cvtsi32_si128(f->bShift);
        bw = _mm_sll_epi16(bw, cnt);
        pw = _mm_or_si128(_mm_or_si128(rw, gw), bw);
        _mm_storeu_si128((__m128i*)(dstLine + col), pw);
    }
    if (col < outW)
        blit_row_16_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, gray, f);
}

/* ---- AVX2 fast path for 16bpp aBits==0 formats (runtime-dispatched; SSE2
   stays the fallback). Same verified integer math as blit_row_16_sse2, 16 px
   per iteration. Lane caveats identical to blit_row_565_avx2: d0/d1 are
   lane-shuffled ([y0..y3, y8..y11] / [y4..y7, y12..y15]), the chroma dup
   pairs are built to match, packs() reassembles the clamped words in pixel
   order. grayAdj 229 quirk: md0 = unpacklo_epi16(mw, mw) lines up with d0.
   The runtime BLIT16FMT packing (srl/sll from xmm count, gray g &= ~1, or)
   is applied on the full ymm before the 32B store. */
void blit_row_16_avx2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray, const BLIT16FMT* f) {
    const __m128i zero128 = _mm_setzero_si128();
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c16w = _mm256_set1_epi16(16);
    const __m256i c229w = _mm256_set1_epi16(229);
    const __m256i c255w = _mm256_set1_epi16(255);
    const __m256i cFFFE = _mm256_set1_epi16(-2);   /* gray g &= ~1 field mask */
    const __m256i pm5386 = _mm256_set1_epi16(5386);
    const __m256i pmN13237 = _mm256_set1_epi16(-13237);
    const __m256i pm26639 = _mm256_set1_epi16(26639);
    const __m256i pm12837 = _mm256_set1_epi16(12837);
    const __m256i pm565 = _mm256_set1_epi16(565);
    const __m256i c32767 = _mm256_set1_epi32(32767);
    const __m256i kTrv = _mm256_set1_epi32(-6694272);
    const __m256i kTgv = _mm256_set1_epi32(3409792);
    const __m256i kTgu = _mm256_set1_epi32(1643136);
    const __m256i kTbu = _mm256_set1_epi32(-8460928);
    const __m256i grayAdj = _mm256_set1_epi32(gray ? 1 : 0);
    int col = 0;
    int ri = g_blit_rbinvert;
    const u8* vSrc = ri ? u0 : v0;
    const u8* uSrc = ri ? v0 : u0;

    if (x0 != 0) {
        blit_row_16_tbl(yLine, u0, v0, dstLine, x0, outW, gray, f);
        return;
    }

    for (; col + 16 <= outW; col += 16) {
        __m256i y_w = _mm256_cvtepu8_epi16(
            _mm_loadu_si128((const __m128i*)(yLine + col)));
        __m256i yy_w = _mm256_max_epi16(_mm256_sub_epi16(y_w, c16w), zero);
        __m256i d0 = _mm256_unpacklo_epi16(yy_w, zero);
        __m256i d1 = _mm256_unpackhi_epi16(yy_w, zero);
        __m256i yr0 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d0, 15), _mm256_madd_epi16(d0, pm5386)), 15);
        __m256i yr1 = _mm256_srai_epi32(_mm256_add_epi32(
            _mm256_slli_epi32(d1, 15), _mm256_madd_epi16(d1, pm5386)), 15);
        if (gray) {
            __m256i mw = _mm256_cmpeq_epi16(y_w, c229w);
            __m256i md0 = _mm256_unpacklo_epi16(mw, mw);
            __m256i md1 = _mm256_unpackhi_epi16(mw, mw);
            yr0 = _mm256_sub_epi32(yr0, _mm256_and_si256(md0, grayAdj));
            yr1 = _mm256_sub_epi32(yr1, _mm256_and_si256(md1, grayAdj));
        }

        /* 8 shared chroma samples per channel; lane-shuffled d0/d1 pair
           with vlo/vhi exactly as in blit_row_565_avx2 (ci = 0,0,1,1,4,4,
           5,5 / 2,2,3,3,6,6,7,7). */
        __m256i vd = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(vSrc + (col >> 1))));
        __m256i ud = _mm256_cvtepu8_epi32(
            _mm_loadl_epi64((const __m128i*)(uSrc + (col >> 1))));
        __m256i vlo = _mm256_unpacklo_epi32(vd, vd);
        __m256i vhi = _mm256_unpackhi_epi32(vd, vd);
        __m256i ulo = _mm256_unpacklo_epi32(ud, ud);
        __m256i uhi = _mm256_unpackhi_epi32(ud, ud);

        __m256i n = _mm256_add_epi32(_mm256_slli_epi32(vlo, 16),
            _mm256_madd_epi16(vlo, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        __m256i bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t0 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_add_epi32(_mm256_slli_epi32(vhi, 16),
            _mm256_madd_epi16(vhi, pmN13237));
        n = _mm256_add_epi32(n, kTrv);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i t1 = _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15);
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vlo, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgv, _mm256_madd_epi16(vhi, pm26639));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i g1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        __m256i r0 = _mm256_add_epi32(yr0, t0);
        __m256i r1 = _mm256_add_epi32(yr1, t1);

        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(ulo, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g0 = _mm256_add_epi32(g0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_sub_epi32(kTgu, _mm256_madd_epi16(uhi, pm12837));
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        g1 = _mm256_add_epi32(g1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(ulo, 16),
            _mm256_madd_epi16(ulo, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b0 = _mm256_add_epi32(yr0,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));
        n = _mm256_add_epi32(_mm256_slli_epi32(uhi, 16),
            _mm256_madd_epi16(uhi, pm565));
        n = _mm256_add_epi32(n, kTbu);
        bias = _mm256_and_si256(_mm256_cmpgt_epi32(zero, n), c32767);
        __m256i b1 = _mm256_add_epi32(yr1,
            _mm256_srai_epi32(_mm256_add_epi32(n, bias), 15));

        /* word-domain clamp (channels fit int16 for all y/u/v 0..255) */
        __m256i rw = _mm256_packs_epi32(r0, r1);
        __m256i gw = _mm256_packs_epi32(g0, g1);
        __m256i bw = _mm256_packs_epi32(b0, b1);
        rw = _mm256_min_epi16(_mm256_max_epi16(rw, zero), c255w);
        gw = _mm256_min_epi16(_mm256_max_epi16(gw, zero), c255w);
        bw = _mm256_min_epi16(_mm256_max_epi16(bw, zero), c255w);
        if (ri) { __m256i pw = rw; rw = bw; bw = pw; }
        rw = _mm256_srl_epi16(rw, _mm_cvtsi32_si128(8 - f->rBits));
        gw = _mm256_srl_epi16(gw, _mm_cvtsi32_si128(8 - f->gBits));
        bw = _mm256_srl_epi16(bw, _mm_cvtsi32_si128(8 - f->bBits));
        if (gray) gw = _mm256_and_si256(gw, cFFFE);
        rw = _mm256_sll_epi16(rw, _mm_cvtsi32_si128(f->rShift));
        gw = _mm256_sll_epi16(gw, _mm_cvtsi32_si128(f->gShift));
        bw = _mm256_sll_epi16(bw, _mm_cvtsi32_si128(f->bShift));
        _mm256_storeu_si256((__m256i*)(dstLine + col),
            _mm256_or_si256(_mm256_or_si256(rw, gw), bw));
    }
    if (col < outW)
        blit_row_16_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, gray, f);
}

static BINK_NOINLINE blit16_row_fn blit_get_16_row(const BLIT16FMT* f) {
    blit_init_tables();
    if (g_blit_avx2 < 0) g_blit_avx2 = blit_detect_avx2();
    if (g_blit_avx2 && f->aBits == 0) return blit_row_16_avx2;
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
    return (g_blit_sse2 && f->aBits == 0) ? blit_row_16_sse2 : blit_row_16_tbl;
}

static BINK_NOINLINE void blit_yuv_to_rgb16(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y, const BLIT16FMT* f,
    int rx, int ry, int rw, int rh) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int gray = !!(bink->BinkType & BINKGRAYSCALE);
    const int* yrTab = gray ? g_blit_yr_gray : g_blit_yr;
    int row, col;
    blit16_row_fn rowfn;
    int x1 = rx + rw, y1 = ry + rh;

    blit_init_tables();
    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    if (x1 > srcW) x1 = srcW;
    if (y1 > srcH) y1 = srcH;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    /* SIMD row path for the plain formats (no per-pixel alpha, no 2.7g);
       clipped rows and the alpha/2.7g cases keep the scalar loop below. */
    rowfn = (!g_blit27g && f->aBits == 0) ? blit_get_16_row(f) : NULL;
    if (rowfn && x == 0) {
        for (row = ry; row < y1; row++) {
            int dstRow = y + row;
            int uvRow = blit_uv_row(row);
            const u8* yLine = bink->YPlane + row * yS;
            u16* dstLine;
            if (dstRow < 0 || !yLine) continue;
            dstLine = (u16*)((u8*)dst + (size_t)dstRow * (size_t)pitch);
            rowfn(yLine + rx, bink->UPlane + uvRow * uvS + (rx >> 1),
                bink->VPlane + uvRow * uvS + (rx >> 1),
                dstLine, rx, x1 - rx, gray, f);
        }
        return;
    }
    for (row = ry; row < y1; row++) {
        int dstRow = y + row;
        int uvRow = blit_uv_row(row);
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u16* dstLine;
        int ypar = row & 1;
        if (dstRow < 0 || !yLine) continue;
        dstLine = (u16*)((u8*)dst + (size_t)dstRow * (size_t)pitch);
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        for (col = rx; col < x1; col++) {
            int dstCol = x + col;
            int yr, ci, r, g, b, a = 0;
            if (dstCol < 0) continue;
            ci = col >> 1;
            if (g_blit27g) {
                int sr, sg, sb, p = g_dither2[ypar][col & 1];
                yuv_to_rgb_27g_s(yLine[col], u0[ci], v0[ci], &sr, &sg, &sb);
                r = s27_field(sr, p, f->rBits);
                g = s27_field(sg, p, f->gBits);
                b = s27_field(sb, p, f->bBits);
                if (f->aBits) a = blit_alpha(bink, row, col);
                dstLine[dstCol] = (u16)((r << f->rShift) | (g << f->gShift) | (b << f->bShift)
                    | (f->aBits ? ((a >> (8 - f->aBits)) << f->aShift) : 0));
                continue;
            }
            yr = yrTab[yLine[col]];
            if (g_blit_rbinvert) {
                r = yr + g_blit_tbu[v0[ci]];
                g = yr + g_blit_tgu[v0[ci]] + g_blit_tgv[u0[ci]];
                b = yr + g_blit_trv[u0[ci]];
            } else {
                r = yr + g_blit_trv[v0[ci]];
                g = yr + g_blit_tgv[v0[ci]] + g_blit_tgu[u0[ci]];
                b = yr + g_blit_tbu[u0[ci]];
            }
            if (f->aBits) a = blit_alpha(bink, row, col);
            if (r < 0) r = 0; else if (r > 255) r = 255;
            r = r >> (8 - f->rBits);
            if (g < 0) g = 0; else if (g > 255) g = 255;
            g = g >> (8 - f->gBits);
            if (b < 0) b = 0; else if (b > 255) b = 255;
            b = b >> (8 - f->bBits);
            if (gray) g &= ~1;
            dstLine[dstCol] = (u16)((r << f->rShift) | (g << f->gShift) | (b << f->bShift)
                | (f->aBits ? ((a >> (8 - f->aBits)) << f->aShift) : 0));
        }
    }
}

static BINK_NOINLINE void blit_yuv_to_packed(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y, int uyvy,
    int rx, int ry, int rw, int rh) {
    int srcW = (int)bink_native_w(bink);
    int srcH = (int)bink_native_h(bink);
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row, col;
    int x1 = rx + rw, y1 = ry + rh;

    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    if (x1 > srcW) x1 = srcW;
    if (y1 > srcH) y1 = srcH;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    for (row = ry; row < y1; row++) {
        int dstRow = y + row;
        int uvRow = blit_uv_row(row);
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u8* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = dst + dstRow * pitch;
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        /* rx is always a multiple of 16 (cell grid), so col stays even. */
        for (col = rx; col + 1 < x1; col += 2) {
            int dstCol = x + col;
            int ci = col >> 1;
            int y0 = yLine[col], y1 = yLine[col + 1];
            u8 cu = u0[ci], cv = v0[ci];
            u8* o;
            if (dstCol < 0) continue;
            o = dstLine + dstCol * 2;
            if (uyvy) { o[0] = cu; o[1] = (u8)y0; o[2] = cv; o[3] = (u8)y1; }
            else      { o[0] = (u8)y0; o[1] = cu; o[2] = (u8)y1; o[3] = cv; }
        }
    }
}

// ============================================================================
// Main dispatch
// ============================================================================

static void blit_dispatch(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags, int rx, int ry, int rw, int rh) {
    switch (flags & BINKSURFACEMASK) {
    case BINKSURFACEP8:    break;
    case BINKSURFACE24:    blit_yuv_to_rgb888(bink, (u8*)buffer, pitch, height, x, y, 0, rx, ry, rw, rh); break;
    case BINKSURFACE24R:   blit_yuv_to_rgb888(bink, (u8*)buffer, pitch, height, x, y, 1, rx, ry, rw, rh); break;
    case BINKSURFACE32:    blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y, 0, 0, rx, ry, rw, rh); break;
    case BINKSURFACE32R:   blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y, 1, 0, rx, ry, rw, rh); break;
    case BINKSURFACE32A:   blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y, 0, 1, rx, ry, rw, rh); break;
    case BINKSURFACE32RA:  blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y, 1, 1, rx, ry, rw, rh); break;
    case BINKSURFACE4444:  blit_yuv_to_rgb16(bink, (u8*)buffer, pitch, height, x, y, &g_fmt4444, rx, ry, rw, rh); break;
    case BINKSURFACE5551:  blit_yuv_to_rgb16(bink, (u8*)buffer, pitch, height, x, y, &g_fmt5551, rx, ry, rw, rh); break;
    case BINKSURFACE555:   blit_yuv_to_rgb16(bink, (u8*)buffer, pitch, height, x, y, &g_fmt555, rx, ry, rw, rh); break;
    case BINKSURFACE565:   blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y, rx, ry, rw, rh); break;
    case BINKSURFACE655:   blit_yuv_to_rgb16(bink, (u8*)buffer, pitch, height, x, y, &g_fmt655, rx, ry, rw, rh); break;
    case BINKSURFACE664:   blit_yuv_to_rgb16(bink, (u8*)buffer, pitch, height, x, y, &g_fmt664, rx, ry, rw, rh); break;
    case BINKSURFACEYUY2:  blit_yuv_to_packed(bink, (u8*)buffer, pitch, height, x, y, 0, rx, ry, rw, rh); break;
    case BINKSURFACEUYVY:  blit_yuv_to_packed(bink, (u8*)buffer, pitch, height, x, y, 1, rx, ry, rw, rh); break;
    case BINKSURFACEYV12:  blit_yuv_to_yv12(bink, (u8*)buffer, pitch, height); break;
    default:               blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y, rx, ry, rw, rh); break;
    }
}

static BINK_NOINLINE int blit_surfbpp(int surf) {
    switch (surf) {
    case BINKSURFACEP8: return 1;
    case BINKSURFACE24:
    case BINKSURFACE24R: return 3;
    case BINKSURFACE32:
    case BINKSURFACE32R:
    case BINKSURFACE32A:
    case BINKSURFACE32RA: return 4;
    default: return 2;
    }
}

static void blit_scatter(u8* dst, int pitch, int x, int y, const u8* src,
    int nW, int nH, int bpp, int mode) {
    int sr, i, c;
    int wide = (mode == 3 || mode == 4 || mode == 5);
    int rowBytes = nW * bpp;
#if defined(BINK_BLIT_SSE2)
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
#endif
    for (sr = 0; sr < ((mode == 6) ? (nH & ~1) : nH); sr++) {
        int rows[2];
        int nrows = 0;
        const u8* s;
        if (mode == 6) {
            if (sr & 1) continue;
            rows[nrows++] = sr;
        } else if (mode == 1 || mode == 4) {
            rows[nrows++] = sr * 2;
            rows[nrows++] = sr * 2 + 1;
        } else if (mode == 2 || mode == 5) {
            rows[nrows++] = sr * 2;
        } else {
            rows[nrows++] = sr;
        }
        s = src + (size_t)sr * (size_t)rowBytes;
        if (!wide) {
            for (i = 0; i < nrows; i++) {
                u8* d = dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)x * (size_t)bpp;
                memcpy(d, s, (size_t)rowBytes);
            }
        } else if (bpp == 4) {
            for (i = 0; i < nrows; i++) {
                u8* d = (u8*)(dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)x * (size_t)bpp);
                const u8* p = s;
                int count = nW;
#if defined(BINK_BLIT_SSE2)
                if (g_blit_sse2) {
                    while (count >= 4) {
                        __m128i v = _mm_loadu_si128((const __m128i*)p);
                        _mm_storeu_si128((__m128i*)d, _mm_unpacklo_epi32(v, v));
                        _mm_storeu_si128((__m128i*)(d + 16), _mm_unpackhi_epi32(v, v));
                        p += 16;
                        d += 32;
                        count -= 4;
                    }
                }
#endif
                for (c = 0; c < count; c++) {
                    ((u32*)d)[c * 2] = ((const u32*)p)[c];
                    ((u32*)d)[c * 2 + 1] = ((const u32*)p)[c];
                }
            }
        } else if (bpp == 2) {
            for (i = 0; i < nrows; i++) {
                u8* d = (u8*)(dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)x * (size_t)bpp);
                const u8* p = s;
                int count = nW;
#if defined(BINK_BLIT_SSE2)
                if (g_blit_sse2) {
                    while (count >= 8) {
                        __m128i v = _mm_loadu_si128((const __m128i*)p);
                        _mm_storeu_si128((__m128i*)d, _mm_unpacklo_epi16(v, v));
                        _mm_storeu_si128((__m128i*)(d + 16), _mm_unpackhi_epi16(v, v));
                        p += 16;
                        d += 32;
                        count -= 8;
                    }
                }
#endif
                for (c = 0; c < count; c++) {
                    ((u16*)d)[c * 2] = ((const u16*)p)[c];
                    ((u16*)d)[c * 2 + 1] = ((const u16*)p)[c];
                }
            }
        } else {
            for (c = 0; c < nW; c++) {
                const u8* p = s + (size_t)c * (size_t)bpp;
                int c0 = x + c * 2;
                for (i = 0; i < nrows; i++) {
                    u8* d = dst + (size_t)(y + rows[i]) * (size_t)pitch
                        + (size_t)c0 * (size_t)bpp;
                    memcpy(d, p, (size_t)bpp);
                    memcpy(d + bpp, p, (size_t)bpp);
                }
            }
        }
    }
}

/* Region-limited variant of blit_scatter: only the 16x16 cell rect
   (rx, ry, rw, rh) of the native-size src is written into dst.
   Used by the masked path (orig YUV_blit_*_mask -> sub_10015EB0 :25388)
   where only dirty map cells are scattered. Scalar-only: cells are <=16
   px wide, SIMD here buys nothing and doubles the correctness surface. */
static void blit_scatter_region(u8* dst, int pitch, int x, int y, const u8* src,
    int nW, int nH, int bpp, int mode, int rx, int ry, int rw, int rh) {
    int sr, i, c;
    int wide = (mode == 3 || mode == 4 || mode == 5);
    int rowBytes = nW * bpp;
    int xEnd = rx + rw;
    int srEnd = ry + rh;

    if (xEnd > nW) xEnd = nW;
    if (srEnd > nH) srEnd = nH;
    if (mode == 6 && srEnd > (nH & ~1)) srEnd = nH & ~1;
    for (sr = ry; sr < srEnd; sr++) {
        int rows[2];
        int nrows = 0;
        const u8* s;
        if (mode == 6) {
            if (sr & 1) continue;
            rows[nrows++] = sr;
        } else if (mode == 1 || mode == 4) {
            rows[nrows++] = sr * 2;
            rows[nrows++] = sr * 2 + 1;
        } else if (mode == 2 || mode == 5) {
            rows[nrows++] = sr * 2;
        } else {
            rows[nrows++] = sr;
        }
        s = src + (size_t)sr * (size_t)rowBytes;
        if (!wide) {
            for (i = 0; i < nrows; i++) {
                u8* d = dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)(x + rx) * (size_t)bpp;
                memcpy(d, s + (size_t)rx * (size_t)bpp,
                    (size_t)(xEnd - rx) * (size_t)bpp);
            }
        } else if (bpp == 4) {
            for (i = 0; i < nrows; i++) {
                u8* d = (u8*)(dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)x * (size_t)bpp + (size_t)rx * 8);
                const u8* p = s + (size_t)rx * 4;
                int count = xEnd - rx;
                for (c = 0; c < count; c++) {
                    ((u32*)d)[c * 2] = ((const u32*)p)[c];
                    ((u32*)d)[c * 2 + 1] = ((const u32*)p)[c];
                }
            }
        } else if (bpp == 2) {
            for (i = 0; i < nrows; i++) {
                u8* d = (u8*)(dst + (size_t)(y + rows[i]) * (size_t)pitch
                    + (size_t)(x + rx * 2) * (size_t)bpp);
                const u8* p = s + (size_t)rx * 2;
                int count = xEnd - rx;
                for (c = 0; c < count; c++) {
                    ((u16*)d)[c * 2] = ((const u16*)p)[c];
                    ((u16*)d)[c * 2 + 1] = ((const u16*)p)[c];
                }
            }
        } else {
            for (c = rx; c < xEnd; c++) {
                const u8* p = s + (size_t)c * (size_t)bpp;
                int c0 = x + c * 2;
                for (i = 0; i < nrows; i++) {
                    u8* d = dst + (size_t)(y + rows[i]) * (size_t)pitch
                        + (size_t)c0 * (size_t)bpp;
                    memcpy(d, p, (size_t)bpp);
                    memcpy(d + bpp, p, (size_t)bpp);
                }
            }
        }
    }
}

/* Masked blit driver: orig CopyToBuffer mask-switch (:15206-15426).
   Gate in bink_blit_to_buffer has already verified:
     - flags sign bit clear (v8 >= 0), surf not P8/YV12,
     - the dirty map (u[55], stride u[56], bytes u[57]) contains at least
       one zero byte (clean cell -> strlen(map) < mapSz in orig).
   Only cells whose map byte is nonzero are written; clean cells keep the
   caller's dest bytes byte-for-byte.
   Direct modes (0/7): dispatch each dirty cell rect straight to dest.
   Scale modes: render the native frame ONCE into a scratch buffer (dest
   untouched), then scatter only the dirty cell rects — same output as
   full-scale+scatter because clean cells are never written either way.
   Scratch OOM degrades to the full path (same as the pre-existing full
   path degrade at blitTmp OOM). */
static void bink_blit_masked_cells(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags, u32 mode, int surf,
    const u8* map, int stride, int cellsX, int cellsY) {
    int nW = (int)bink_native_w(bink);
    int nH = (int)bink_native_h(bink);
    int cx, cy;
    int rmx = nW & ~15;

    /* Right partial column: orig's second sub_1000D1D0 call (:25693,
       width = W - (W & ~15)) also drops the map. Proven on allact2.bik
       705x116 frame2: map byte-identical and all-clean, yet orig wrote
       pixel 704 in rows 0..111 (224 B = 112 rows x 2 B) while we left
       the fill. Duplicate writes from the cell loop below are harmless
       (identical src pixels). */
    if (nW & 15) {
        if (mode == 0 || mode == 7) {
            blit_dispatch(bink, buffer, pitch, height, x, y, flags,
                rmx, 0, nW - rmx, nH);
        }
    }

    if (mode == 0 || mode == 7) {
        for (cy = 0; cy < cellsY; cy++) {
            const u8* rowm = map + (size_t)cy * (size_t)stride;
            int ry = cy * 16;
            if (ry + 16 > nH) {
                /* Partial bottom cell row: orig drops the map here — it
                   recurses into generic sub_1000D1D0 (:25674, no map arg)
                   instead of the pair mask loop. Empirically proven on
                   frame228: the dualdiff delta was exactly the 22 clean
                   cells x 8 rows x 16 px x 2 B = 5632 bytes, i.e. orig
                   blitted the whole last row while we skipped clean cells. */
                blit_dispatch(bink, buffer, pitch, height, x, y, flags,
                    0, ry, nW, nH - ry);
                break;
            }
            for (cx = 0; cx < cellsX; cx++) {
                if (!rowm[cx]) continue;
                blit_dispatch(bink, buffer, pitch, height, x, y, flags,
                    cx * 16, ry, 16, 16);
            }
        }
        return;
    }

    {
        int bpp = blit_surfbpp(surf);
        size_t need = (size_t)nW * (size_t)nH * (size_t)bpp;
        static u8* maskTmp = NULL;
        static size_t maskTmpSize = 0;
        if (need > maskTmpSize) {
            free(maskTmp);
            maskTmp = (u8*)malloc(need);
            maskTmpSize = maskTmp ? need : 0;
        }
        if (!maskTmp) {
            blit_dispatch(bink, buffer, pitch, height, x, y, flags, 0, 0, nW, nH);
            return;
        }
        blit_dispatch(bink, maskTmp, nW * bpp, nH, 0, 0, flags, 0, 0, nW, nH);
        if (nW & 15)
            blit_scatter_region((u8*)buffer, pitch, x, y, maskTmp,
                nW, nH, bpp, (int)mode, rmx, 0, nW - rmx, nH);
        /* Partial bottom: map dropped (:25674). orig tail :25691 computes
           the remainder start as v49*(a9&~15)/a9 — mode 6 halves a9 first
           (:25456), so the tail begins at 576 (=600*288/300), not 592:
           pair map rows 36/37 fall into the mapless remainder too.
           Proven on ra2mdre00 f228 cm=6 (rows 576..590 written by orig,
           14 clean cells x 16 px x 2 B x 8 rows). */
        {
            int botY = (mode == 6) ? (nH & ~31) : (nH & ~15);
            if (botY < nH)
                blit_scatter_region((u8*)buffer, pitch, x, y, maskTmp,
                    nW, nH, bpp, (int)mode, 0, botY, nW, nH - botY);
            for (cy = 0; cy * 16 < botY; cy++) {
                const u8* rowm = map + (size_t)cy * (size_t)stride;
                const u8* rowp = NULL;
                if (mode == 6) {
                    /* orig pair loop :25571-25573: at mode 6 v53 = mapStride
                       and the cell flag ORs map[i + stride]. Cell (cx,cy)
                       is dirty if either row of the pair says so. */
                    int py = (cy & 1) ? cy - 1 : cy + 1;
                    if (py >= 0 && py * 16 < botY)
                        rowp = map + (size_t)py * (size_t)stride;
                }
                for (cx = 0; cx < cellsX; cx++) {
                    if (!rowm[cx] && !(rowp && rowp[cx])) continue;
                    blit_scatter_region((u8*)buffer, pitch, x, y, maskTmp,
                        nW, nH, bpp, (int)mode, cx * 16, cy * 16, 16, 16);
                }
            }
        }
    }
}

void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags) {
    u32 mode;
    int surf;

    if (!bink || !buffer) return;
    if (!bink->YPlane || !bink->UPlane || !bink->VPlane) return;

    /* Per-call like orig sub_1000D610 (tables swapped per blit invocation). */
    g_blit_rbinvert = !!(bink->BinkType & BINKRBINVERT);
    g_blit27g = (strcmp(g_binkConfig.blit_mode, "27g") == 0);
    blit_init_tables();

    mode = bink_scale_blit_mode(bink, flags);
    g_blit_uvpair = (mode == 6);
    surf = flags & BINKSURFACEMASK;

    /* Masked fast path — orig CopyToBuffer :15206-15210:
       v8 = (OpenFlags & 0x70030000) | flags; v8 >= 0 (sign bit clear) AND
       the dirty map has a zero byte (strlen(map) < mapSz) -> mask blit;
       else fall through to the full blit. YV12 ignores the mask in orig
       (mask-switch and full-switch share LABEL_78); P8 is a no-op in both.
       Map: u[55] ptr, u[56] stride (== u[51]>>4), u[57] byte count (the
       same bink_dirty_map_bytes() the allocation uses), 1 = dirty, 0 =
       clean. memchr is bounded to mapSz — safer than orig's strlen which
       relies on the sentinel at map[mapSz]. Cell rows come from
       bink_dirty_map_rows_i(), not u[52]>>4: a wrapped map has fewer. */
    if ((s32)flags >= 0 && surf != BINKSURFACEP8 && surf != BINKSURFACEYV12) {
        u32* u = (u32*)bink;
        const u8* map = (const u8*)(uintptr_t)u[55];
        u32 mapSz = u[57];
        if (map && mapSz && memchr(map, 0, (size_t)mapSz)) {
            bink_blit_masked_cells(bink, buffer, pitch, height, x, y, flags,
                mode, surf, map, (int)u[56], (int)u[56],
                bink_dirty_map_rows_i(bink));
            return;
        }
    }

    if (mode == 0 || mode == 7 || surf == BINKSURFACEP8 || surf == BINKSURFACEYV12) {
        blit_dispatch(bink, buffer, pitch, height, x, y, flags,
            0, 0, (int)bink_native_w(bink), (int)bink_native_h(bink));
        return;
    }

    {
        u32 nW = bink_native_w(bink);
        u32 nH = bink_native_h(bink);
        int bpp = blit_surfbpp(surf);
        size_t need = (size_t)nW * (size_t)nH * (size_t)bpp;
        static u8* blitTmp = NULL;
        static size_t blitTmpSize = 0;
        if (need > blitTmpSize) {
            free(blitTmp);
            blitTmp = (u8*)malloc(need);
            blitTmpSize = blitTmp ? need : 0;
        }
        if (!blitTmp) {
            blit_dispatch(bink, buffer, pitch, height, x, y, flags,
                0, 0, (int)nW, (int)nH);
            return;
        }
        blit_dispatch(bink, blitTmp, (int)(nW * (u32)bpp), (int)nH, 0, 0, flags,
            0, 0, (int)nW, (int)nH);
        blit_scatter((u8*)buffer, pitch, x, y, blitTmp, (int)nW, (int)nH, bpp, (int)mode);
    }
}
