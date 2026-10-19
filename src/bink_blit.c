// ============================================================================
// bink_blit.c — YUV to RGB blitting with conditional scaling
// ============================================================================

#include "binkw32.h"
#include <string.h>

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
static int g_blit_yr[256];        /* yr indexed by raw Y (NO upper clamp, as yuv_to_rgb) */
static int g_blit_yr_gray[256];   /* grayscale blit yr; the Y=229 entry is 247, not 248 */
static int g_blit_trv[256], g_blit_tgv[256], g_blit_tgu[256], g_blit_tbu[256];
static int g_blit_ready = 0;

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
    /* BINKGRAYSCALE parity: orig's grayscale blit reads 247 for Y=229 while its
       color blit reads the natural 248. Proven on the same content twice —
       bik_1.0m (color, 42 px at Y=229) matches only with 248, bik_gray_flag
       (grayscale, 34 px at Y=229, neutral chroma) matches only with 247; every
       other luma level agrees on both paths, so this is a single-entry delta. */
    g_blit_yr_gray[229] = 247;
    g_blit_ready = 1;
}

typedef void (*blit565_row_fn)(const u8*, const u8*, const u8*, u16*, int, int, int);
void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray);

/* Exact table-driven RGB565 row; no per-pixel div/mul. */
static BINK_NOINLINE blit565_row_fn blit_get_565_row(void);

void blit_row_565_tbl(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray) {
    /* Grayscale (BINKGRAYSCALE) 565 green: the low bit is dropped AFTER the
       >>2, so the 6-bit green is always EVEN and saturates at 62, never 63.
       Verified on all 2304000 px of the grayscale corpus: orig G6 == (our
       unmasked G6 & ~1) on every pixel (our value is orig+1). Masking the
       8-bit green BEFORE the shift is NOT equivalent: it leaves 63 reachable
       and diverges for every clamped green >= 252 (Y >= 233 on neutral
       chroma). R/B come from the chroma tables and already match. */
    const int* yrTab = gray ? g_blit_yr_gray : g_blit_yr;
    int gshift = 2;
    int col;
    int ri = g_blit_rbinvert;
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
#include <emmintrin.h>
#include <intrin.h>

static int g_blit_sse2 = -1;   /* -1 = not probed yet */

static BINK_NOINLINE int blit_detect_sse2(void) {
    int info[4];
    __cpuid(info, 1);
    return (info[3] & (1 << 26)) != 0;   /* EDX bit 26 = SSE2 */
}

void blit_row_565_sse2(const u8* yLine, const u8* u0, const u8* v0,
    u16* dstLine, int x0, int outW, int gray) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i c16w = _mm_set1_epi16(16);
    const __m128i c229w = _mm_set1_epi16(229);
    const __m128i pm5386 = _mm_set_epi16(0, 5386, 0, 5386, 0, 5386, 0, 5386);
    const __m128i pmN13237 = _mm_set_epi16(0, -13237, 0, -13237, 0, -13237, 0, -13237);
    const __m128i pm26639 = _mm_set_epi16(0, 26639, 0, 26639, 0, 26639, 0, 26639);
    const __m128i pm12837 = _mm_set_epi16(0, 12837, 0, 12837, 0, 12837, 0, 12837);
    const __m128i pm565 = _mm_set_epi16(0, 565, 0, 565, 0, 565, 0, 565);
    const __m128i c32767 = _mm_set1_epi32(32767);
    const __m128i c255 = _mm_set1_epi32(255);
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
    __m128i r0, r1, g0, g1, b0, b1, m;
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
        blit_row_565_tbl(yLine, u0, v0, dstLine, x0, outW, gray);
        return;
    }

    for (; col + 8 <= outW; col += 8) {
        /* luma: 8 bytes -> 8 words -> clamp low -> two dword lanes */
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

        /* chroma: 4 shared samples -> 4 dwords -> duplicated dword pairs */
        v_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(vSrc + (col >> 1))), zero);
        u_b = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*(const int*)(uSrc + (col >> 1))), zero);
        vd = _mm_unpacklo_epi16(v_b, zero);
        ud = _mm_unpacklo_epi16(u_b, zero);
        vlo = _mm_unpacklo_epi32(vd, vd);
        vhi = _mm_unpackhi_epi32(vd, vd);
        ulo = _mm_unpacklo_epi32(ud, ud);
        uhi = _mm_unpackhi_epi32(ud, ud);

        /* trv = trunc((-6694272 + (v<<16) - 13237*v) / 32768) */
        n = _mm_add_epi32(_mm_slli_epi32(vlo, 16), _mm_madd_epi16(vlo, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t0 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        n = _mm_add_epi32(_mm_slli_epi32(vhi, 16), _mm_madd_epi16(vhi, pmN13237));
        n = _mm_add_epi32(n, kTrv);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        t1 = _mm_srai_epi32(_mm_add_epi32(n, bias), 15);
        /* g += trunc((3409792 - 26639*v) / 32768) */
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vlo, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgv, _mm_madd_epi16(vhi, pm26639));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        r0 = _mm_add_epi32(yr0, t0);
        r1 = _mm_add_epi32(yr1, t1);

        /* tgu = trunc((1643136 - 12837*u) / 32768) */
        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(ulo, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g0 = _mm_add_epi32(g0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_sub_epi32(kTgu, _mm_madd_epi16(uhi, pm12837));
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        g1 = _mm_add_epi32(g1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        /* b = yr + trunc((-8460928 + (u<<16) + 565*u) / 32768) */
        n = _mm_add_epi32(_mm_slli_epi32(ulo, 16), _mm_madd_epi16(ulo, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b0 = _mm_add_epi32(yr0, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));
        n = _mm_add_epi32(_mm_slli_epi32(uhi, 16), _mm_madd_epi16(uhi, pm565));
        n = _mm_add_epi32(n, kTbu);
        bias = _mm_and_si128(_mm_cmpgt_epi32(zero, n), c32767);
        b1 = _mm_add_epi32(yr1, _mm_srai_epi32(_mm_add_epi32(n, bias), 15));

        /* clamp 0..255 (dwords), pack to words (safe: values <= 255), then
           assemble the 565 word with word-domain shifts — packs_epi32 would
           saturate raw 565 pixels >= 0x8000 to 0x7FFF */
        m = _mm_cmpgt_epi32(zero, r0); r0 = _mm_andnot_si128(m, r0);
        m = _mm_cmpgt_epi32(r0, c255); r0 = _mm_or_si128(_mm_andnot_si128(m, r0), _mm_and_si128(m, c255));
        m = _mm_cmpgt_epi32(zero, r1); r1 = _mm_andnot_si128(m, r1);
        m = _mm_cmpgt_epi32(r1, c255); r1 = _mm_or_si128(_mm_andnot_si128(m, r1), _mm_and_si128(m, c255));
        m = _mm_cmpgt_epi32(zero, g0); g0 = _mm_andnot_si128(m, g0);
        m = _mm_cmpgt_epi32(g0, c255); g0 = _mm_or_si128(_mm_andnot_si128(m, g0), _mm_and_si128(m, c255));
        m = _mm_cmpgt_epi32(zero, g1); g1 = _mm_andnot_si128(m, g1);
        m = _mm_cmpgt_epi32(g1, c255); g1 = _mm_or_si128(_mm_andnot_si128(m, g1), _mm_and_si128(m, c255));
        m = _mm_cmpgt_epi32(zero, b0); b0 = _mm_andnot_si128(m, b0);
        m = _mm_cmpgt_epi32(b0, c255); b0 = _mm_or_si128(_mm_andnot_si128(m, b0), _mm_and_si128(m, c255));
        m = _mm_cmpgt_epi32(zero, b1); b1 = _mm_andnot_si128(m, b1);
        m = _mm_cmpgt_epi32(b1, c255); b1 = _mm_or_si128(_mm_andnot_si128(m, b1), _mm_and_si128(m, c255));

        rw = _mm_packs_epi32(r0, r1);
        gw = _mm_packs_epi32(g0, g1);
        bw = _mm_packs_epi32(b0, b1);
        if (ri) {          /* swapped tables: bw holds tbu[v] = final R */
            r50 = _mm_slli_epi16(_mm_srli_epi16(bw, 3), 11);
            b50 = _mm_srli_epi16(rw, 3);
        } else {
            r50 = _mm_slli_epi16(_mm_srli_epi16(rw, 3), 11);
            b50 = _mm_srli_epi16(bw, 3);
        }
        g60 = _mm_slli_epi16(_mm_srli_epi16(gw, 2), 5);
        if (gray) g60 = _mm_and_si128(g60, grayMaskW);
        pw = _mm_or_si128(_mm_or_si128(r50, g60), b50);
        _mm_storeu_si128((__m128i*)(dstLine + col), pw);
    }
    if (col < outW)
        blit_row_565_tbl(yLine + col, u0 + (col >> 1), v0 + (col >> 1),
            dstLine + col, 0, outW - col, gray);
}

static BINK_NOINLINE blit565_row_fn blit_get_565_row(void) {
    blit_init_tables();
    if (g_blit_sse2 < 0) g_blit_sse2 = blit_detect_sse2();
    return g_blit_sse2 ? blit_row_565_sse2 : blit_row_565_tbl;
}
#else
static BINK_NOINLINE blit565_row_fn blit_get_565_row(void) {
    blit_init_tables();
    return blit_row_565_tbl;
}
#endif

// ============================================================================
// RGB565
// ============================================================================

static void blit_yuv_to_rgb565(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row;
    int gray = !!(bink->BinkType & BINKGRAYSCALE);
    blit565_row_fn rowfn = blit_get_565_row();

    (void)height;  /* orig blits srcW x srcH 1:1; destheight only flips a
                      negative pitch (binkread.c:2833-2837, 2866-2869). */
    for (row = 0; row < srcH; row++) {
        int dstRow = y + row;
        int uvRow = row / 2;
        const u8* yLine = bink->YPlane + row * yS;
        u16* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = (u16*)(dst + dstRow * pitch);
        rowfn(yLine, bink->UPlane + uvRow * uvS, bink->VPlane + uvRow * uvS,
            dstLine, x, srcW, gray);
    }
}

// ============================================================================
// RGB888
// ============================================================================

static BINK_NOINLINE void blit_yuv_to_rgb888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row, col;

    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    for (row = 0; row < srcH; row++) {
        int dstRow = y + row;
        int uvRow = row / 2;
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u8* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = dst + dstRow * pitch;
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        for (col = 0; col < srcW; col++) {
            int dstCol = x + col;
            int r, g, b, off;
            if (dstCol < 0) continue;
            yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
            off = dstCol * 3;
            dstLine[off] = (u8)b; dstLine[off + 1] = (u8)g; dstLine[off + 2] = (u8)r;
        }
    }
}

// ============================================================================
// RGB8888
// ============================================================================

static BINK_NOINLINE void blit_yuv_to_rgb8888(BINKSTRUCT* bink, u8* dst, int pitch,
    int height, int x, int y) {
    int srcW = bink->Width;
    int srcH = bink->Height;
    int yS = bink->yStride;
    int uvS = bink->uvStride;
    int row, col;

    (void)height;  /* 1:1, see blit_yuv_to_rgb565 */
    for (row = 0; row < srcH; row++) {
        int dstRow = y + row;
        int uvRow = row / 2;
        const u8* yLine = bink->YPlane + row * yS;
        const u8* u0, *v0;
        u32* dstLine;
        if (dstRow < 0 || !yLine) continue;
        dstLine = (u32*)(dst + dstRow * pitch);
        u0 = bink->UPlane + uvRow * uvS;
        v0 = bink->VPlane + uvRow * uvS;
        for (col = 0; col < srcW; col++) {
            int dstCol = x + col;
            int r, g, b;
            if (dstCol < 0) continue;
            yuv_to_rgb(yLine[col], u0[col / 2], v0[col / 2], &r, &g, &b);
            dstLine[dstCol] = (u32)((r << 16) | (g << 8) | b);
        }
    }
}

// ============================================================================
// YV12 passthrough
// ============================================================================

static BINK_NOINLINE void blit_yuv_to_yv12(BINKSTRUCT* bink, u8* dst, int pitch, int height) {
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

    /* Per-call like orig sub_1000D610 (tables swapped per blit invocation). */
    g_blit_rbinvert = !!(bink->BinkType & BINKRBINVERT);

    switch (flags & BINKSURFACEMASK) {
    case BINKSURFACE565:  blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACE24:   blit_yuv_to_rgb888(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACE32:   blit_yuv_to_rgb8888(bink, (u8*)buffer, pitch, height, x, y); break;
    case BINKSURFACEYV12: blit_yuv_to_yv12(bink, (u8*)buffer, pitch, height); break;
    default:              blit_yuv_to_rgb565(bink, (u8*)buffer, pitch, height, x, y); break;
    }
}
