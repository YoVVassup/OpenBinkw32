// ============================================================================
// bink_rdft.c — Ooura split-radix real DFT (rdft), float precision
//
// Clean-room C port of Takuya Ooura's public-domain FFT package (rdft module,
// as compiled into orig binkw32 1.0q). Transcribed from the C# float port in
// Helco/bonkdec (MIT), then adjusted so the cos/sin table generation matches
// orig's x87 double-precision trig with rounding at float stores (verified
// against Hex-Rays decompile of orig makewt/makect: atan2(1,1)/n, double
// cos/sin, c[nc] = 0.5*unrounded_cos).
//
// Butterfly bodies are plain float C: compiled Win32 /O2 (x87) they reproduce
// orig's round-at-store compound-expression semantics.
//
// Usage (Ooura convention, n power of 2, n >= 4):
//   ip[0] = 0 on first call (tables built lazily)
//   rdft(n, -1, a, ip, w)  : inverse, a[] packed [R0,Rn/2,R1,I1,...] -> real
//   ip length >= 2 + sqrt(n/2) + pad; w length >= n/2 + 1
// ============================================================================

#include "bink_rdft.h"
#include "bink_config.h"
#include <math.h>

#ifndef BINK_NOINLINE
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif
#endif

#define CDFT_RECURSIVE_N 512

#if defined(_MSC_VER) && defined(_M_IX86)
#define BINK_RDFT_SSE2 1
#include <emmintrin.h>
#include <intrin.h>
#endif

static int g_rdft_sse2 = -1;

static BINK_NOINLINE int rdft_detect_sse2(void)
    {
        int info[4];
        if (!bink_simd_allows(1)) return 0;   /* ini simd= cap */
        __cpuid(info, 1);
        return (info[3] & (1 << 26)) != 0;
    }

static int rdft_sse2(void)
    {
#ifdef BINK_RDFT_SSE2
        if (g_rdft_sse2 < 0) {
            g_rdft_sse2 = rdft_detect_sse2();
        }
        return g_rdft_sse2;
#else
        return 0;
#endif
    }

#ifdef BINK_RDFT_SSE2
#if defined(_MSC_VER)
#define BINK_RDFT_INLINE __forceinline
#else
#define BINK_RDFT_INLINE static inline
#endif

static BINK_RDFT_INLINE __m128 rdft_cmul_ps(__m128 zr, __m128 zi, __m128 wr, __m128 wi)
    {
        __m128 r = _mm_sub_ps(_mm_mul_ps(wr, zr), _mm_mul_ps(wi, zi));
        __m128 i = _mm_add_ps(_mm_mul_ps(wr, zi), _mm_mul_ps(wi, zr));
        return _mm_unpacklo_ps(r, i);
    }

static BINK_RDFT_INLINE __m128 rdft_cmul_conj_ps(__m128 zr, __m128 zi, __m128 wr, __m128 wi)
    {
        __m128 r = _mm_add_ps(_mm_mul_ps(wr, zr), _mm_mul_ps(wi, zi));
        __m128 i = _mm_sub_ps(_mm_mul_ps(wr, zi), _mm_mul_ps(wi, zr));
        return _mm_unpacklo_ps(r, i);
    }

static BINK_RDFT_INLINE __m128 rdft_cswap_mul_ps(__m128 zr, __m128 zi, __m128 wr, __m128 wi)
    {
        __m128 r = _mm_sub_ps(_mm_mul_ps(wi, zr), _mm_mul_ps(wr, zi));
        __m128 i = _mm_add_ps(_mm_mul_ps(wi, zi), _mm_mul_ps(wr, zr));
        return _mm_unpacklo_ps(r, i);
    }

static BINK_RDFT_INLINE __m128 rdft_cswap_conj_mul_ps(__m128 zr, __m128 zi, __m128 wr, __m128 wi)
    {
        __m128 r = _mm_add_ps(_mm_mul_ps(wi, zr), _mm_mul_ps(wr, zi));
        __m128 i = _mm_sub_ps(_mm_mul_ps(wi, zi), _mm_mul_ps(wr, zr));
        return _mm_unpacklo_ps(r, i);
    }

static BINK_RDFT_INLINE __m128 rdft_swap_pairs(__m128 v)
    {
        return _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
    }

static BINK_RDFT_INLINE __m128 rdft_rev_pairs(__m128 v)
    {
        return _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 0, 3, 2));
    }
static BINK_RDFT_INLINE __m128 rdft_mul_i_ps(__m128 z)
    {
        return _mm_xor_ps(_mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 3, 0, 1)),
            _mm_castsi128_ps(_mm_set_epi32(0, 0x80000000, 0, 0x80000000)));
    }

static BINK_RDFT_INLINE __m128 rdft_rot_ps(__m128 z)
    {
        __m128 p = _mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 0, 2, 0));
        __m128 q = _mm_shuffle_ps(z, z, _MM_SHUFFLE(3, 1, 3, 1));
        return _mm_unpacklo_ps(_mm_sub_ps(p, q), _mm_add_ps(p, q));
    }

static BINK_RDFT_INLINE __m128 rdft_rot2_ps(__m128 z)
    {
        __m128 p = _mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 0, 2, 0));
        __m128 q = _mm_shuffle_ps(z, z, _MM_SHUFFLE(3, 1, 3, 1));
        return _mm_unpacklo_ps(_mm_add_ps(p, q), _mm_sub_ps(q, p));
    }

static BINK_RDFT_INLINE __m128 rdft_bc_ps(__m128 x, __m128 y)
    {
        return _mm_shuffle_ps(_mm_add_ps(x, y), _mm_sub_ps(x, y), _MM_SHUFFLE(1, 0, 1, 0));
    }

static BINK_RDFT_INLINE __m128 rdft_cmul_i_ps(__m128 z, __m128 wr, __m128 wi)
    {
        return rdft_cmul_ps(_mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 0, 2, 0)),
            _mm_shuffle_ps(z, z, _MM_SHUFFLE(3, 1, 3, 1)), wr, wi);
    }

static BINK_RDFT_INLINE __m128 rdft_cswap_mul_i_ps(__m128 z, __m128 wr, __m128 wi)
    {
        return rdft_cswap_mul_ps(_mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 0, 2, 0)),
            _mm_shuffle_ps(z, z, _MM_SHUFFLE(3, 1, 3, 1)), wr, wi);
    }

static BINK_RDFT_INLINE __m128 rdft_cmulc_ps(__m128 z, __m128 c)
    {
        __m128 cr, ci, t1, t2;

        cr = _mm_shuffle_ps(c, c, _MM_SHUFFLE(2, 2, 0, 0));
        ci = _mm_shuffle_ps(c, c, _MM_SHUFFLE(3, 3, 1, 1));
        t1 = _mm_mul_ps(z, cr);
        t2 = _mm_mul_ps(_mm_shuffle_ps(z, z, _MM_SHUFFLE(2, 3, 0, 1)), ci);
        return _mm_add_ps(t1, _mm_xor_ps(t2, _mm_set_ps(0.0f, -0.0f, 0.0f, -0.0f)));
    }

static BINK_RDFT_INLINE __m128 rdft_conj_ps(__m128 z)
    {
        return _mm_xor_ps(z, _mm_set_ps(-0.0f, 0.0f, -0.0f, 0.0f));
    }



#endif

static void makewt(int nw, int* ip, float* w);
static void makect(int nc, int* ip, float* c, int cP);
static void cftfsub(int n, float* a, int* ip, int ipP, int nw, float* w);
static void cftbsub(int n, float* a, int* ip, int ipP, int nw, float* w);
static void bitrv2(int n, int* ip, int ipP, float* a);
static void bitrv2conj(int n, int* ip, int ipP, float* a);
static void bitrv216(float* a);
static void bitrv216neg(float* a);
static void bitrv208(float* a);
static void bitrv208neg(float* a);
static void cftf1st(int n, float* a, float* w, int wP);
static void cftb1st(int n, float* a, float* w, int wP);
static void cftrec1(int n, float* a, int aP, int nw, float* w);
static void cftrec2(int n, float* a, int aP, int nw, float* w);
static void cftexp1(int n, float* a, int aP, int nw, float* w);
static void cftexp2(int n, float* a, int aP, int nw, float* w);
static void cftmdl1(int n, float* a, int aP, float* w, int wP);
static void cftmdl2(int n, float* a, int aP, float* w, int wP);
static void cftfx41(int n, float* a, int aP, int nw, float* w);
static void cftfx42(int n, float* a, int aP, int nw, float* w);
static void cftf161(float* a, int aP, float* w, int wP);
static void cftf162(float* a, int aP, float* w, int wP);
static void cftf081(float* a, int aP, float* w, int wP);
static void cftf082(float* a, int aP, float* w, int wP);
static void cftf040(float* a);
static void cftb040(float* a);
static void cftx020(float* a);
static void rftfsub(int n, float* a, int nc, float* c, int cP);
static void rftbsub(int n, float* a, int nc, float* c, int cP);

    static void cftfsub(int n, float* a, int* ip, int ipP, int nw, float* w)
    {
        int m;

        if (n > 32)
        {
            m = n >> 2;
            cftf1st(n, a, w, nw - m);
            if (n > CDFT_RECURSIVE_N)
            {
                cftrec1(m, a, 0, nw, w);
                cftrec2(m, a, m, nw, w);
                cftrec1(m, a, 2 * m, nw, w);
                cftrec1(m, a, 3 * m, nw, w);
            }
            else if (m > 32)
            {
                cftexp1(n, a, 0, nw, w);
            }
            else
            {
                cftfx41(n, a, 0, nw, w);
            }
            bitrv2(n, ip, ipP, a);
        }
        else if (n > 8)
        {
            if (n == 32)
            {
                cftf161(a, 0, w, nw - 8);
                bitrv216(a);
            }
            else
            {
                cftf081(a, 0, w, 0);
                bitrv208(a);
            }
        }
        else if (n == 8)
        {
            cftf040(a);
        }
        else if (n == 4)
        {
            cftx020(a);
        }
    }

        static void cftbsub(int n, float* a, int* ip, int ipP, int nw, float* w)
    {
        int m;

        if (n > 32)
        {
            m = n >> 2;
            cftb1st(n, a, w, nw - m);
            if (n > CDFT_RECURSIVE_N)
            {
                cftrec1(m, a, 0, nw, w);
                cftrec2(m, a, m, nw, w);
                cftrec1(m, a, 2 * m, nw, w);
                cftrec1(m, a, 3 * m, nw, w);
            }
            else if (m > 32)
            {
                cftexp1(n, a, 0, nw, w);
            }
            else
            {
                cftfx41(n, a, 0, nw, w);
            }
            bitrv2conj(n, ip, ipP, a);
        }
        else if (n > 8)
        {
            if (n == 32)
            {
                cftf161(a, 0, w, nw - 8);
                bitrv216neg(a);
            }
            else
            {
                cftf081(a, 0, w, 0);
                bitrv208neg(a);
            }
        }
        else if (n == 8)
        {
            cftb040(a);
        }
        else if (n == 4)
        {
            cftx020(a);
        }
    }

static void bitrv2_sse2(int n, int* ip, int ipP, float* a)
    {
        static int g_n = -1, g_m, g_l;
        static int* g_p;
        int j, j1, k, k1, l, m, m2;
        __m128 X, Y;

        X = _mm_setzero_ps();
        Y = _mm_setzero_ps();
        if (g_n != n || g_p != ip)
        {
            ip[ipP + 0] = 0;
            l = n;
            m = 1;
            while ((m << 3) < l)
            {
                l >>= 1;
                for (j = 0; j < m; j++)
                {
                    ip[ipP + m + j] = ip[ipP + j] + l;
                }
                m <<= 1;
            }
            g_n = n;
            g_p = ip;
            g_m = m;
            g_l = l;
        }
        else
        {
            m = g_m;
            l = g_l;
        }
        m2 = 2 * m;
        if ((m << 3) == l)
        {
            for (k = 0; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), Y);
                    _mm_storel_pi((__m64*)(a + k1), X);
                    j1 += m2;
                    k1 += 2 * m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), Y);
                    _mm_storel_pi((__m64*)(a + k1), X);
                    j1 += m2;
                    k1 -= m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), Y);
                    _mm_storel_pi((__m64*)(a + k1), X);
                    j1 += m2;
                    k1 += 2 * m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), Y);
                    _mm_storel_pi((__m64*)(a + k1), X);
                }
                j1 = 2 * k + m2 + ip[ipP + k];
                k1 = j1 + m2;
                X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                _mm_storel_pi((__m64*)(a + j1), Y);
                _mm_storel_pi((__m64*)(a + k1), X);
            }
        }
        else
        {
            for (k = 1; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), Y);
                    _mm_storel_pi((__m64*)(a + k1), X);
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1 + m2));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1 + m2));
                    _mm_storel_pi((__m64*)(a + j1 + m2), Y);
                    _mm_storel_pi((__m64*)(a + k1 + m2), X);
                }
            }
        }
    }

        static void bitrv2(int n, int* ip, int ipP, float* a)
    {
        int j, j1, k, k1, l, m, m2;
        float xr, xi, yr, yi;

        if (rdft_sse2()) {
            bitrv2_sse2(n, ip, ipP, a);
            return;
        }
        ip[ipP + 0] = 0;
        l = n;
        m = 1;
        while ((m << 3) < l)
        {
            l >>= 1;
            for (j = 0; j < m; j++)
            {
                ip[ipP + m + j] = ip[ipP + j] + l;
            }
            m <<= 1;
        }
        m2 = 2 * m;
        if ((m << 3) == l)
        {
            for (k = 0; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += 2 * m2;
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 -= m2;
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += 2 * m2;
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                }
                j1 = 2 * k + m2 + ip[ipP + k];
                k1 = j1 + m2;
                xr = a[j1];
                xi = a[j1 + 1];
                yr = a[k1];
                yi = a[k1 + 1];
                a[j1] = yr;
                a[j1 + 1] = yi;
                a[k1] = xr;
                a[k1 + 1] = xi;
            }
        }
        else
        {
            for (k = 1; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += m2;
                    xr = a[j1];
                    xi = a[j1 + 1];
                    yr = a[k1];
                    yi = a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                }
            }
        }
    }

static void bitrv2conj_sse2(int n, int* ip, int ipP, float* a)
    {
        static int g_n = -1, g_m, g_l;
        static int* g_p;
        int j, j1, k, k1, l, m, m2;
        __m128 X, Y, CONJ;

        X = _mm_setzero_ps();
        Y = _mm_setzero_ps();
        CONJ = _mm_setr_ps(0.0f, -0.0f, 0.0f, -0.0f);
        if (g_n != n || g_p != ip)
        {
            ip[ipP + 0] = 0;
            l = n;
            m = 1;
            while ((m << 3) < l)
            {
                l >>= 1;
                for (j = 0; j < m; j++)
                {
                    ip[ipP + m + j] = ip[ipP + j] + l;
                }
                m <<= 1;
            }
            g_n = n;
            g_p = ip;
            g_m = m;
            g_l = l;
        }
        else
        {
            m = g_m;
            l = g_l;
        }
        m2 = 2 * m;
        if ((m << 3) == l)
        {
            for (k = 0; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                    j1 += m2;
                    k1 += 2 * m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                    j1 += m2;
                    k1 -= m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                    j1 += m2;
                    k1 += 2 * m2;
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                }
                k1 = 2 * k + ip[ipP + k];
                X = _mm_loadl_pi(X, (__m64 const*)(a + k1));
                _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                j1 = k1 + m2;
                k1 = j1 + m2;
                X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                k1 += m2;
                X = _mm_loadl_pi(X, (__m64 const*)(a + k1));
                _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
            }
        }
        else
        {
            X = _mm_loadl_pi(X, (__m64 const*)(a + 0));
            _mm_storel_pi((__m64*)(a + 0), _mm_xor_ps(X, CONJ));
            X = _mm_loadl_pi(X, (__m64 const*)(a + m2));
            _mm_storel_pi((__m64*)(a + m2), _mm_xor_ps(X, CONJ));
            for (k = 1; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1));
                    _mm_storel_pi((__m64*)(a + j1), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                    X = _mm_loadl_pi(X, (__m64 const*)(a + j1 + m2));
                    Y = _mm_loadl_pi(Y, (__m64 const*)(a + k1 + m2));
                    _mm_storel_pi((__m64*)(a + j1 + m2), _mm_xor_ps(Y, CONJ));
                    _mm_storel_pi((__m64*)(a + k1 + m2), _mm_xor_ps(X, CONJ));
                }
                k1 = 2 * k + ip[ipP + k];
                X = _mm_loadl_pi(X, (__m64 const*)(a + k1));
                _mm_storel_pi((__m64*)(a + k1), _mm_xor_ps(X, CONJ));
                X = _mm_loadl_pi(X, (__m64 const*)(a + k1 + m2));
                _mm_storel_pi((__m64*)(a + k1 + m2), _mm_xor_ps(X, CONJ));
            }
        }
    }

        static void bitrv2conj(int n, int* ip, int ipP, float* a)
    {
        int j, j1, k, k1, l, m, m2;
        float xr, xi, yr, yi;

        if (rdft_sse2()) {
            bitrv2conj_sse2(n, ip, ipP, a);
            return;
        }
        ip[ipP + 0] = 0;
        l = n;
        m = 1;
        while ((m << 3) < l)
        {
            l >>= 1;
            for (j = 0; j < m; j++)
            {
                ip[ipP + m + j] = ip[ipP + j] + l;
            }
            m <<= 1;
        }
        m2 = 2 * m;
        if ((m << 3) == l)
        {
            for (k = 0; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += 2 * m2;
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 -= m2;
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += 2 * m2;
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                }
                k1 = 2 * k + ip[ipP + k];
                a[k1 + 1] = -a[k1 + 1];
                j1 = k1 + m2;
                k1 = j1 + m2;
                xr = a[j1];
                xi = -a[j1 + 1];
                yr = a[k1];
                yi = -a[k1 + 1];
                a[j1] = yr;
                a[j1 + 1] = yi;
                a[k1] = xr;
                a[k1 + 1] = xi;
                k1 += m2;
                a[k1 + 1] = -a[k1 + 1];
            }
        }
        else
        {
            a[1] = -a[1];
            a[m2 + 1] = -a[m2 + 1];
            for (k = 1; k < m; k++)
            {
                for (j = 0; j < k; j++)
                {
                    j1 = 2 * j + ip[ipP + k];
                    k1 = 2 * k + ip[ipP + j];
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                    j1 += m2;
                    k1 += m2;
                    xr = a[j1];
                    xi = -a[j1 + 1];
                    yr = a[k1];
                    yi = -a[k1 + 1];
                    a[j1] = yr;
                    a[j1 + 1] = yi;
                    a[k1] = xr;
                    a[k1 + 1] = xi;
                }
                k1 = 2 * k + ip[ipP + k];
                a[k1 + 1] = -a[k1 + 1];
                a[k1 + m2 + 1] = -a[k1 + m2 + 1];
            }
        }
    }

static BINK_NOINLINE void bitrv216(float* a)
    {
        float x1r, x1i, x2r, x2i, x3r, x3i, x4r, x4i, x5r, x5i, x7r, x7i, x8r, x8i, x10r, x10i, x11r, x11i, x12r, x12i, x13r, x13i, x14r, x14i;

        x1r = a[2];
        x1i = a[3];
        x2r = a[4];
        x2i = a[5];
        x3r = a[6];
        x3i = a[7];
        x4r = a[8];
        x4i = a[9];
        x5r = a[10];
        x5i = a[11];
        x7r = a[14];
        x7i = a[15];
        x8r = a[16];
        x8i = a[17];
        x10r = a[20];
        x10i = a[21];
        x11r = a[22];
        x11i = a[23];
        x12r = a[24];
        x12i = a[25];
        x13r = a[26];
        x13i = a[27];
        x14r = a[28];
        x14i = a[29];
        a[2] = x8r;
        a[3] = x8i;
        a[4] = x4r;
        a[5] = x4i;
        a[6] = x12r;
        a[7] = x12i;
        a[8] = x2r;
        a[9] = x2i;
        a[10] = x10r;
        a[11] = x10i;
        a[14] = x14r;
        a[15] = x14i;
        a[16] = x1r;
        a[17] = x1i;
        a[20] = x5r;
        a[21] = x5i;
        a[22] = x13r;
        a[23] = x13i;
        a[24] = x3r;
        a[25] = x3i;
        a[26] = x11r;
        a[27] = x11i;
        a[28] = x7r;
        a[29] = x7i;
    }

static BINK_NOINLINE void bitrv216neg(float* a)
    {
        float x1r, x1i, x2r, x2i, x3r, x3i, x4r, x4i, x5r, x5i, x6r, x6i, x7r, x7i, x8r, x8i, x9r, x9i, x10r, x10i, x11r, x11i, x12r, x12i, x13r, x13i, x14r, x14i, x15r, x15i;

        x1r = a[2];
        x1i = a[3];
        x2r = a[4];
        x2i = a[5];
        x3r = a[6];
        x3i = a[7];
        x4r = a[8];
        x4i = a[9];
        x5r = a[10];
        x5i = a[11];
        x6r = a[12];
        x6i = a[13];
        x7r = a[14];
        x7i = a[15];
        x8r = a[16];
        x8i = a[17];
        x9r = a[18];
        x9i = a[19];
        x10r = a[20];
        x10i = a[21];
        x11r = a[22];
        x11i = a[23];
        x12r = a[24];
        x12i = a[25];
        x13r = a[26];
        x13i = a[27];
        x14r = a[28];
        x14i = a[29];
        x15r = a[30];
        x15i = a[31];
        a[2] = x15r;
        a[3] = x15i;
        a[4] = x7r;
        a[5] = x7i;
        a[6] = x11r;
        a[7] = x11i;
        a[8] = x3r;
        a[9] = x3i;
        a[10] = x13r;
        a[11] = x13i;
        a[12] = x5r;
        a[13] = x5i;
        a[14] = x9r;
        a[15] = x9i;
        a[16] = x1r;
        a[17] = x1i;
        a[18] = x14r;
        a[19] = x14i;
        a[20] = x6r;
        a[21] = x6i;
        a[22] = x10r;
        a[23] = x10i;
        a[24] = x2r;
        a[25] = x2i;
        a[26] = x12r;
        a[27] = x12i;
        a[28] = x4r;
        a[29] = x4i;
        a[30] = x8r;
        a[31] = x8i;
    }

static BINK_NOINLINE void bitrv208(float* a)
    {
        float x1r, x1i, x3r, x3i, x4r, x4i, x6r, x6i;

        x1r = a[2];
        x1i = a[3];
        x3r = a[6];
        x3i = a[7];
        x4r = a[8];
        x4i = a[9];
        x6r = a[12];
        x6i = a[13];
        a[2] = x4r;
        a[3] = x4i;
        a[6] = x6r;
        a[7] = x6i;
        a[8] = x1r;
        a[9] = x1i;
        a[12] = x3r;
        a[13] = x3i;
    }

static BINK_NOINLINE void bitrv208neg(float* a)
    {
        float x1r, x1i, x2r, x2i, x3r, x3i, x4r, x4i, x5r, x5i, x6r, x6i, x7r, x7i;

        x1r = a[2];
        x1i = a[3];
        x2r = a[4];
        x2i = a[5];
        x3r = a[6];
        x3i = a[7];
        x4r = a[8];
        x4i = a[9];
        x5r = a[10];
        x5i = a[11];
        x6r = a[12];
        x6i = a[13];
        x7r = a[14];
        x7i = a[15];
        a[2] = x7r;
        a[3] = x7i;
        a[4] = x3r;
        a[5] = x3i;
        a[6] = x5r;
        a[7] = x5i;
        a[8] = x1r;
        a[9] = x1i;
        a[10] = x6r;
        a[11] = x6i;
        a[12] = x2r;
        a[13] = x2i;
        a[14] = x4r;
        a[15] = x4i;
    }

static void cftf1st_sse2(int n, float* a, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, csc1, csc3, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;
        __m128 M0, M1, M2, M3, R0, R1, R2, R3, U, V, W, Z, D;

        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[0] + a[j2];
        x0i = a[1] + a[j2 + 1];
        x1r = a[0] - a[j2];
        x1i = a[1] - a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[0] = x0r + x2r;
        a[1] = x0i + x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i - x2i;
        a[j2] = x1r - x3i;
        a[j2 + 1] = x1i + x3r;
        a[j3] = x1r + x3i;
        a[j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        csc1 = w[wP + 2];
        csc3 = w[wP + 3];
        wd1r = 1;
        wd1i = 0;
        wd3r = 1;
        wd3i = 0;
        k = 0;
        for (j = 2; j < mh - 2; j += 4)
        {
            k += 4;
            wk1r = csc1 * (wd1r + w[wP + k]);
            wk1i = csc1 * (wd1i + w[wP + k + 1]);
            wk3r = csc3 * (wd3r + w[wP + k + 2]);
            wk3i = csc3 * (wd3i - w[wP + k + 3]);
            wd1r = w[wP + k];
            wd1i = w[wP + k + 1];
            wd3r = w[wP + k + 2];
            wd3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            M0 = _mm_loadu_ps(a + j);
            M1 = _mm_loadu_ps(a + j1);
            M2 = _mm_loadu_ps(a + j2);
            M3 = _mm_loadu_ps(a + j3);
            U = _mm_add_ps(M0, M2);
            V = _mm_add_ps(M1, M3);
            W = _mm_sub_ps(M0, M2);
            Z = _mm_sub_ps(M1, M3);
            _mm_storeu_ps(a + j, _mm_add_ps(U, V));
            _mm_storeu_ps(a + j1, _mm_sub_ps(U, V));
            D = _mm_add_ps(W, rdft_mul_i_ps(Z));
            _mm_storeu_ps(a + j2, rdft_cmulc_ps(D, _mm_setr_ps(wk1r, wk1i, wd1r, wd1i)));
            D = _mm_sub_ps(W, rdft_mul_i_ps(Z));
            _mm_storeu_ps(a + j3, rdft_cmulc_ps(D, _mm_setr_ps(wk3r, -wk3i, wd3r, -wd3i)));
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            R0 = _mm_loadu_ps(a + j0 - 2);
            R1 = _mm_loadu_ps(a + j1 - 2);
            R2 = _mm_loadu_ps(a + j2 - 2);
            R3 = _mm_loadu_ps(a + j3 - 2);
            U = _mm_add_ps(R0, R2);
            V = _mm_add_ps(R1, R3);
            W = _mm_sub_ps(R0, R2);
            Z = _mm_sub_ps(R1, R3);
            _mm_storeu_ps(a + j0 - 2, _mm_add_ps(U, V));
            _mm_storeu_ps(a + j1 - 2, _mm_sub_ps(U, V));
            D = _mm_add_ps(W, rdft_mul_i_ps(Z));
            _mm_storeu_ps(a + j2 - 2, rdft_cmulc_ps(D, _mm_setr_ps(wd1i, wd1r, wk1i, wk1r)));
            D = _mm_sub_ps(W, rdft_mul_i_ps(Z));
            _mm_storeu_ps(a + j3 - 2, rdft_cmulc_ps(D, _mm_setr_ps(wd3i, -wd3r, wk3i, -wk3r)));
        }
        wk1r = csc1 * (wd1r + wn4r);
        wk1i = csc1 * (wd1i + wn4r);
        wk3r = csc3 * (wd3r - wn4r);
        wk3i = csc3 * (wd3i - wn4r);
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[j0 - 2] + a[j2 - 2];
        x0i = a[j0 - 1] + a[j2 - 1];
        x1r = a[j0 - 2] - a[j2 - 2];
        x1i = a[j0 - 1] - a[j2 - 1];
        x2r = a[j1 - 2] + a[j3 - 2];
        x2i = a[j1 - 1] + a[j3 - 1];
        x3r = a[j1 - 2] - a[j3 - 2];
        x3i = a[j1 - 1] - a[j3 - 1];
        a[j0 - 2] = x0r + x2r;
        a[j0 - 1] = x0i + x2i;
        a[j1 - 2] = x0r - x2r;
        a[j1 - 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2 - 2] = wk1r * x0r - wk1i * x0i;
        a[j2 - 1] = wk1r * x0i + wk1i * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3 - 2] = wk3r * x0r + wk3i * x0i;
        a[j3 - 1] = wk3r * x0i - wk3i * x0r;
        x0r = a[j0] + a[j2];
        x0i = a[j0 + 1] + a[j2 + 1];
        x1r = a[j0] - a[j2];
        x1i = a[j0 + 1] - a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[j0] = x0r + x2r;
        a[j0 + 1] = x0i + x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2] = wn4r * (x0r - x0i);
        a[j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3] = -wn4r * (x0r + x0i);
        a[j3 + 1] = -wn4r * (x0i - x0r);
        x0r = a[j0 + 2] + a[j2 + 2];
        x0i = a[j0 + 3] + a[j2 + 3];
        x1r = a[j0 + 2] - a[j2 + 2];
        x1i = a[j0 + 3] - a[j2 + 3];
        x2r = a[j1 + 2] + a[j3 + 2];
        x2i = a[j1 + 3] + a[j3 + 3];
        x3r = a[j1 + 2] - a[j3 + 2];
        x3i = a[j1 + 3] - a[j3 + 3];
        a[j0 + 2] = x0r + x2r;
        a[j0 + 3] = x0i + x2i;
        a[j1 + 2] = x0r - x2r;
        a[j1 + 3] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2 + 2] = wk1i * x0r - wk1r * x0i;
        a[j2 + 3] = wk1i * x0i + wk1r * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3 + 2] = wk3i * x0r + wk3r * x0i;
        a[j3 + 3] = wk3i * x0i - wk3r * x0r;
    }

        static void cftf1st(int n, float* a, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, csc1, csc3, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i;

        if (rdft_sse2()) {
            cftf1st_sse2(n, a, w, wP);
            return;
        }
        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[0] + a[j2];
        x0i = a[1] + a[j2 + 1];
        x1r = a[0] - a[j2];
        x1i = a[1] - a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[0] = x0r + x2r;
        a[1] = x0i + x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i - x2i;
        a[j2] = x1r - x3i;
        a[j2 + 1] = x1i + x3r;
        a[j3] = x1r + x3i;
        a[j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        csc1 = w[wP + 2];
        csc3 = w[wP + 3];
        wd1r = 1;
        wd1i = 0;
        wd3r = 1;
        wd3i = 0;
        k = 0;
        for (j = 2; j < mh - 2; j += 4)
        {
            k += 4;
            wk1r = csc1 * (wd1r + w[wP + k]);
            wk1i = csc1 * (wd1i + w[wP + k + 1]);
            wk3r = csc3 * (wd3r + w[wP + k + 2]);
            wk3i = csc3 * (wd3i - w[wP + k + 3]);
            wd1r = w[wP + k];
            wd1i = w[wP + k + 1];
            wd3r = w[wP + k + 2];
            wd3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[j] + a[j2];
            x0i = a[j + 1] + a[j2 + 1];
            x1r = a[j] - a[j2];
            x1i = a[j + 1] - a[j2 + 1];
            y0r = a[j + 2] + a[j2 + 2];
            y0i = a[j + 3] + a[j2 + 3];
            y1r = a[j + 2] - a[j2 + 2];
            y1i = a[j + 3] - a[j2 + 3];
            x2r = a[j1] + a[j3];
            x2i = a[j1 + 1] + a[j3 + 1];
            x3r = a[j1] - a[j3];
            x3i = a[j1 + 1] - a[j3 + 1];
            y2r = a[j1 + 2] + a[j3 + 2];
            y2i = a[j1 + 3] + a[j3 + 3];
            y3r = a[j1 + 2] - a[j3 + 2];
            y3i = a[j1 + 3] - a[j3 + 3];
            a[j] = x0r + x2r;
            a[j + 1] = x0i + x2i;
            a[j + 2] = y0r + y2r;
            a[j + 3] = y0i + y2i;
            a[j1] = x0r - x2r;
            a[j1 + 1] = x0i - x2i;
            a[j1 + 2] = y0r - y2r;
            a[j1 + 3] = y0i - y2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[j2] = wk1r * x0r - wk1i * x0i;
            a[j2 + 1] = wk1r * x0i + wk1i * x0r;
            x0r = y1r - y3i;
            x0i = y1i + y3r;
            a[j2 + 2] = wd1r * x0r - wd1i * x0i;
            a[j2 + 3] = wd1r * x0i + wd1i * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[j3] = wk3r * x0r + wk3i * x0i;
            a[j3 + 1] = wk3r * x0i - wk3i * x0r;
            x0r = y1r + y3i;
            x0i = y1i - y3r;
            a[j3 + 2] = wd3r * x0r + wd3i * x0i;
            a[j3 + 3] = wd3r * x0i - wd3i * x0r;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[j0] + a[j2];
            x0i = a[j0 + 1] + a[j2 + 1];
            x1r = a[j0] - a[j2];
            x1i = a[j0 + 1] - a[j2 + 1];
            y0r = a[j0 - 2] + a[j2 - 2];
            y0i = a[j0 - 1] + a[j2 - 1];
            y1r = a[j0 - 2] - a[j2 - 2];
            y1i = a[j0 - 1] - a[j2 - 1];
            x2r = a[j1] + a[j3];
            x2i = a[j1 + 1] + a[j3 + 1];
            x3r = a[j1] - a[j3];
            x3i = a[j1 + 1] - a[j3 + 1];
            y2r = a[j1 - 2] + a[j3 - 2];
            y2i = a[j1 - 1] + a[j3 - 1];
            y3r = a[j1 - 2] - a[j3 - 2];
            y3i = a[j1 - 1] - a[j3 - 1];
            a[j0] = x0r + x2r;
            a[j0 + 1] = x0i + x2i;
            a[j0 - 2] = y0r + y2r;
            a[j0 - 1] = y0i + y2i;
            a[j1] = x0r - x2r;
            a[j1 + 1] = x0i - x2i;
            a[j1 - 2] = y0r - y2r;
            a[j1 - 1] = y0i - y2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[j2] = wk1i * x0r - wk1r * x0i;
            a[j2 + 1] = wk1i * x0i + wk1r * x0r;
            x0r = y1r - y3i;
            x0i = y1i + y3r;
            a[j2 - 2] = wd1i * x0r - wd1r * x0i;
            a[j2 - 1] = wd1i * x0i + wd1r * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[j3] = wk3i * x0r + wk3r * x0i;
            a[j3 + 1] = wk3i * x0i - wk3r * x0r;
            x0r = y1r + y3i;
            x0i = y1i - y3r;
            a[j3 - 2] = wd3i * x0r + wd3r * x0i;
            a[j3 - 1] = wd3i * x0i - wd3r * x0r;
        }
        wk1r = csc1 * (wd1r + wn4r);
        wk1i = csc1 * (wd1i + wn4r);
        wk3r = csc3 * (wd3r - wn4r);
        wk3i = csc3 * (wd3i - wn4r);
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[j0 - 2] + a[j2 - 2];
        x0i = a[j0 - 1] + a[j2 - 1];
        x1r = a[j0 - 2] - a[j2 - 2];
        x1i = a[j0 - 1] - a[j2 - 1];
        x2r = a[j1 - 2] + a[j3 - 2];
        x2i = a[j1 - 1] + a[j3 - 1];
        x3r = a[j1 - 2] - a[j3 - 2];
        x3i = a[j1 - 1] - a[j3 - 1];
        a[j0 - 2] = x0r + x2r;
        a[j0 - 1] = x0i + x2i;
        a[j1 - 2] = x0r - x2r;
        a[j1 - 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2 - 2] = wk1r * x0r - wk1i * x0i;
        a[j2 - 1] = wk1r * x0i + wk1i * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3 - 2] = wk3r * x0r + wk3i * x0i;
        a[j3 - 1] = wk3r * x0i - wk3i * x0r;
        x0r = a[j0] + a[j2];
        x0i = a[j0 + 1] + a[j2 + 1];
        x1r = a[j0] - a[j2];
        x1i = a[j0 + 1] - a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[j0] = x0r + x2r;
        a[j0 + 1] = x0i + x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2] = wn4r * (x0r - x0i);
        a[j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3] = -wn4r * (x0r + x0i);
        a[j3 + 1] = -wn4r * (x0i - x0r);
        x0r = a[j0 + 2] + a[j2 + 2];
        x0i = a[j0 + 3] + a[j2 + 3];
        x1r = a[j0 + 2] - a[j2 + 2];
        x1i = a[j0 + 3] - a[j2 + 3];
        x2r = a[j1 + 2] + a[j3 + 2];
        x2i = a[j1 + 3] + a[j3 + 3];
        x3r = a[j1 + 2] - a[j3 + 2];
        x3i = a[j1 + 3] - a[j3 + 3];
        a[j0 + 2] = x0r + x2r;
        a[j0 + 3] = x0i + x2i;
        a[j1 + 2] = x0r - x2r;
        a[j1 + 3] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[j2 + 2] = wk1i * x0r - wk1r * x0i;
        a[j2 + 3] = wk1i * x0i + wk1r * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[j3 + 2] = wk3i * x0r + wk3r * x0i;
        a[j3 + 3] = wk3i * x0i - wk3r * x0r;
    }

static void cftb1st_sse2(int n, float* a, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, csc1, csc3, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;
        __m128 M0, M1, M2, M3, R0, R1, R2, R3, U, V, W, Z, D;

        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[0] + a[j2];
        x0i = -a[1] - a[j2 + 1];
        x1r = a[0] - a[j2];
        x1i = -a[1] + a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[0] = x0r + x2r;
        a[1] = x0i - x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i + x2i;
        a[j2] = x1r + x3i;
        a[j2 + 1] = x1i + x3r;
        a[j3] = x1r - x3i;
        a[j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        csc1 = w[wP + 2];
        csc3 = w[wP + 3];
        wd1r = 1;
        wd1i = 0;
        wd3r = 1;
        wd3i = 0;
        k = 0;
        for (j = 2; j < mh - 2; j += 4)
        {
            k += 4;
            wk1r = csc1 * (wd1r + w[wP + k]);
            wk1i = csc1 * (wd1i + w[wP + k + 1]);
            wk3r = csc3 * (wd3r + w[wP + k + 2]);
            wk3i = csc3 * (wd3i - w[wP + k + 3]);
            wd1r = w[wP + k];
            wd1i = w[wP + k + 1];
            wd3r = w[wP + k + 2];
            wd3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            M0 = _mm_loadu_ps(a + j);
            M1 = _mm_loadu_ps(a + j1);
            M2 = _mm_loadu_ps(a + j2);
            M3 = _mm_loadu_ps(a + j3);
            U = _mm_add_ps(M0, M2);
            V = _mm_add_ps(M1, M3);
            W = _mm_sub_ps(M0, M2);
            Z = _mm_sub_ps(M1, M3);
            _mm_storeu_ps(a + j, rdft_conj_ps(_mm_add_ps(U, V)));
            _mm_storeu_ps(a + j1, rdft_conj_ps(_mm_sub_ps(U, V)));
            D = rdft_conj_ps(_mm_sub_ps(W, rdft_mul_i_ps(Z)));
            _mm_storeu_ps(a + j2, rdft_cmulc_ps(D, _mm_setr_ps(wk1r, wk1i, wd1r, wd1i)));
            D = rdft_conj_ps(_mm_add_ps(W, rdft_mul_i_ps(Z)));
            _mm_storeu_ps(a + j3, rdft_cmulc_ps(D, _mm_setr_ps(wk3r, -wk3i, wd3r, -wd3i)));
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            R0 = _mm_loadu_ps(a + j0 - 2);
            R1 = _mm_loadu_ps(a + j1 - 2);
            R2 = _mm_loadu_ps(a + j2 - 2);
            R3 = _mm_loadu_ps(a + j3 - 2);
            U = _mm_add_ps(R0, R2);
            V = _mm_add_ps(R1, R3);
            W = _mm_sub_ps(R0, R2);
            Z = _mm_sub_ps(R1, R3);
            _mm_storeu_ps(a + j0 - 2, rdft_conj_ps(_mm_add_ps(U, V)));
            _mm_storeu_ps(a + j1 - 2, rdft_conj_ps(_mm_sub_ps(U, V)));
            D = rdft_conj_ps(_mm_sub_ps(W, rdft_mul_i_ps(Z)));
            _mm_storeu_ps(a + j2 - 2, rdft_cmulc_ps(D, _mm_setr_ps(wd1i, wd1r, wk1i, wk1r)));
            D = rdft_conj_ps(_mm_add_ps(W, rdft_mul_i_ps(Z)));
            _mm_storeu_ps(a + j3 - 2, rdft_cmulc_ps(D, _mm_setr_ps(wd3i, -wd3r, wk3i, -wk3r)));
        }
        wk1r = csc1 * (wd1r + wn4r);
        wk1i = csc1 * (wd1i + wn4r);
        wk3r = csc3 * (wd3r - wn4r);
        wk3i = csc3 * (wd3i - wn4r);
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[j0 - 2] + a[j2 - 2];
        x0i = -a[j0 - 1] - a[j2 - 1];
        x1r = a[j0 - 2] - a[j2 - 2];
        x1i = -a[j0 - 1] + a[j2 - 1];
        x2r = a[j1 - 2] + a[j3 - 2];
        x2i = a[j1 - 1] + a[j3 - 1];
        x3r = a[j1 - 2] - a[j3 - 2];
        x3i = a[j1 - 1] - a[j3 - 1];
        a[j0 - 2] = x0r + x2r;
        a[j0 - 1] = x0i - x2i;
        a[j1 - 2] = x0r - x2r;
        a[j1 - 1] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2 - 2] = wk1r * x0r - wk1i * x0i;
        a[j2 - 1] = wk1r * x0i + wk1i * x0r;
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3 - 2] = wk3r * x0r + wk3i * x0i;
        a[j3 - 1] = wk3r * x0i - wk3i * x0r;
        x0r = a[j0] + a[j2];
        x0i = -a[j0 + 1] - a[j2 + 1];
        x1r = a[j0] - a[j2];
        x1i = -a[j0 + 1] + a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[j0] = x0r + x2r;
        a[j0 + 1] = x0i - x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2] = wn4r * (x0r - x0i);
        a[j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3] = -wn4r * (x0r + x0i);
        a[j3 + 1] = -wn4r * (x0i - x0r);
        x0r = a[j0 + 2] + a[j2 + 2];
        x0i = -a[j0 + 3] - a[j2 + 3];
        x1r = a[j0 + 2] - a[j2 + 2];
        x1i = -a[j0 + 3] + a[j2 + 3];
        x2r = a[j1 + 2] + a[j3 + 2];
        x2i = a[j1 + 3] + a[j3 + 3];
        x3r = a[j1 + 2] - a[j3 + 2];
        x3i = a[j1 + 3] - a[j3 + 3];
        a[j0 + 2] = x0r + x2r;
        a[j0 + 3] = x0i - x2i;
        a[j1 + 2] = x0r - x2r;
        a[j1 + 3] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2 + 2] = wk1i * x0r - wk1r * x0i;
        a[j2 + 3] = wk1i * x0i + wk1r * x0r;
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3 + 2] = wk3i * x0r + wk3r * x0i;
        a[j3 + 3] = wk3i * x0i - wk3r * x0r;
    }

        static void cftb1st(int n, float* a, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, csc1, csc3, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i;

        if (rdft_sse2()) {
            cftb1st_sse2(n, a, w, wP);
            return;
        }
        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[0] + a[j2];
        x0i = -a[1] - a[j2 + 1];
        x1r = a[0] - a[j2];
        x1i = -a[1] + a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[0] = x0r + x2r;
        a[1] = x0i - x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i + x2i;
        a[j2] = x1r + x3i;
        a[j2 + 1] = x1i + x3r;
        a[j3] = x1r - x3i;
        a[j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        csc1 = w[wP + 2];
        csc3 = w[wP + 3];
        wd1r = 1;
        wd1i = 0;
        wd3r = 1;
        wd3i = 0;
        k = 0;
        for (j = 2; j < mh - 2; j += 4)
        {
            k += 4;
            wk1r = csc1 * (wd1r + w[wP + k]);
            wk1i = csc1 * (wd1i + w[wP + k + 1]);
            wk3r = csc3 * (wd3r + w[wP + k + 2]);
            wk3i = csc3 * (wd3i - w[wP + k + 3]);
            wd1r = w[wP + k];
            wd1i = w[wP + k + 1];
            wd3r = w[wP + k + 2];
            wd3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[j] + a[j2];
            x0i = -a[j + 1] - a[j2 + 1];
            x1r = a[j] - a[j2];
            x1i = -a[j + 1] + a[j2 + 1];
            y0r = a[j + 2] + a[j2 + 2];
            y0i = -a[j + 3] - a[j2 + 3];
            y1r = a[j + 2] - a[j2 + 2];
            y1i = -a[j + 3] + a[j2 + 3];
            x2r = a[j1] + a[j3];
            x2i = a[j1 + 1] + a[j3 + 1];
            x3r = a[j1] - a[j3];
            x3i = a[j1 + 1] - a[j3 + 1];
            y2r = a[j1 + 2] + a[j3 + 2];
            y2i = a[j1 + 3] + a[j3 + 3];
            y3r = a[j1 + 2] - a[j3 + 2];
            y3i = a[j1 + 3] - a[j3 + 3];
            a[j] = x0r + x2r;
            a[j + 1] = x0i - x2i;
            a[j + 2] = y0r + y2r;
            a[j + 3] = y0i - y2i;
            a[j1] = x0r - x2r;
            a[j1 + 1] = x0i + x2i;
            a[j1 + 2] = y0r - y2r;
            a[j1 + 3] = y0i + y2i;
            x0r = x1r + x3i;
            x0i = x1i + x3r;
            a[j2] = wk1r * x0r - wk1i * x0i;
            a[j2 + 1] = wk1r * x0i + wk1i * x0r;
            x0r = y1r + y3i;
            x0i = y1i + y3r;
            a[j2 + 2] = wd1r * x0r - wd1i * x0i;
            a[j2 + 3] = wd1r * x0i + wd1i * x0r;
            x0r = x1r - x3i;
            x0i = x1i - x3r;
            a[j3] = wk3r * x0r + wk3i * x0i;
            a[j3 + 1] = wk3r * x0i - wk3i * x0r;
            x0r = y1r - y3i;
            x0i = y1i - y3r;
            a[j3 + 2] = wd3r * x0r + wd3i * x0i;
            a[j3 + 3] = wd3r * x0i - wd3i * x0r;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[j0] + a[j2];
            x0i = -a[j0 + 1] - a[j2 + 1];
            x1r = a[j0] - a[j2];
            x1i = -a[j0 + 1] + a[j2 + 1];
            y0r = a[j0 - 2] + a[j2 - 2];
            y0i = -a[j0 - 1] - a[j2 - 1];
            y1r = a[j0 - 2] - a[j2 - 2];
            y1i = -a[j0 - 1] + a[j2 - 1];
            x2r = a[j1] + a[j3];
            x2i = a[j1 + 1] + a[j3 + 1];
            x3r = a[j1] - a[j3];
            x3i = a[j1 + 1] - a[j3 + 1];
            y2r = a[j1 - 2] + a[j3 - 2];
            y2i = a[j1 - 1] + a[j3 - 1];
            y3r = a[j1 - 2] - a[j3 - 2];
            y3i = a[j1 - 1] - a[j3 - 1];
            a[j0] = x0r + x2r;
            a[j0 + 1] = x0i - x2i;
            a[j0 - 2] = y0r + y2r;
            a[j0 - 1] = y0i - y2i;
            a[j1] = x0r - x2r;
            a[j1 + 1] = x0i + x2i;
            a[j1 - 2] = y0r - y2r;
            a[j1 - 1] = y0i + y2i;
            x0r = x1r + x3i;
            x0i = x1i + x3r;
            a[j2] = wk1i * x0r - wk1r * x0i;
            a[j2 + 1] = wk1i * x0i + wk1r * x0r;
            x0r = y1r + y3i;
            x0i = y1i + y3r;
            a[j2 - 2] = wd1i * x0r - wd1r * x0i;
            a[j2 - 1] = wd1i * x0i + wd1r * x0r;
            x0r = x1r - x3i;
            x0i = x1i - x3r;
            a[j3] = wk3i * x0r + wk3r * x0i;
            a[j3 + 1] = wk3i * x0i - wk3r * x0r;
            x0r = y1r - y3i;
            x0i = y1i - y3r;
            a[j3 - 2] = wd3i * x0r + wd3r * x0i;
            a[j3 - 1] = wd3i * x0i - wd3r * x0r;
        }
        wk1r = csc1 * (wd1r + wn4r);
        wk1i = csc1 * (wd1i + wn4r);
        wk3r = csc3 * (wd3r - wn4r);
        wk3i = csc3 * (wd3i - wn4r);
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[j0 - 2] + a[j2 - 2];
        x0i = -a[j0 - 1] - a[j2 - 1];
        x1r = a[j0 - 2] - a[j2 - 2];
        x1i = -a[j0 - 1] + a[j2 - 1];
        x2r = a[j1 - 2] + a[j3 - 2];
        x2i = a[j1 - 1] + a[j3 - 1];
        x3r = a[j1 - 2] - a[j3 - 2];
        x3i = a[j1 - 1] - a[j3 - 1];
        a[j0 - 2] = x0r + x2r;
        a[j0 - 1] = x0i - x2i;
        a[j1 - 2] = x0r - x2r;
        a[j1 - 1] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2 - 2] = wk1r * x0r - wk1i * x0i;
        a[j2 - 1] = wk1r * x0i + wk1i * x0r;
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3 - 2] = wk3r * x0r + wk3i * x0i;
        a[j3 - 1] = wk3r * x0i - wk3i * x0r;
        x0r = a[j0] + a[j2];
        x0i = -a[j0 + 1] - a[j2 + 1];
        x1r = a[j0] - a[j2];
        x1i = -a[j0 + 1] + a[j2 + 1];
        x2r = a[j1] + a[j3];
        x2i = a[j1 + 1] + a[j3 + 1];
        x3r = a[j1] - a[j3];
        x3i = a[j1 + 1] - a[j3 + 1];
        a[j0] = x0r + x2r;
        a[j0 + 1] = x0i - x2i;
        a[j1] = x0r - x2r;
        a[j1 + 1] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2] = wn4r * (x0r - x0i);
        a[j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3] = -wn4r * (x0r + x0i);
        a[j3 + 1] = -wn4r * (x0i - x0r);
        x0r = a[j0 + 2] + a[j2 + 2];
        x0i = -a[j0 + 3] - a[j2 + 3];
        x1r = a[j0 + 2] - a[j2 + 2];
        x1i = -a[j0 + 3] + a[j2 + 3];
        x2r = a[j1 + 2] + a[j3 + 2];
        x2i = a[j1 + 3] + a[j3 + 3];
        x3r = a[j1 + 2] - a[j3 + 2];
        x3i = a[j1 + 3] - a[j3 + 3];
        a[j0 + 2] = x0r + x2r;
        a[j0 + 3] = x0i - x2i;
        a[j1 + 2] = x0r - x2r;
        a[j1 + 3] = x0i + x2i;
        x0r = x1r + x3i;
        x0i = x1i + x3r;
        a[j2 + 2] = wk1i * x0r - wk1r * x0i;
        a[j2 + 3] = wk1i * x0i + wk1r * x0r;
        x0r = x1r - x3i;
        x0i = x1i - x3r;
        a[j3 + 2] = wk3i * x0r + wk3r * x0i;
        a[j3 + 3] = wk3i * x0i - wk3r * x0r;
    }

        static void cftrec1(int n, float* a, int aP, int nw, float* w)
    {
        int m;

        m = n >> 2;
        cftmdl1(n, a, aP, w, nw - 2 * m);
        if (n > CDFT_RECURSIVE_N)
        {
            cftrec1(m, a, aP, nw, w);
            cftrec2(m, a, aP + m, nw, w);
            cftrec1(m, a, aP + 2 * m, nw, w);
            cftrec1(m, a, aP + 3 * m, nw, w);
        }
        else
        {
            cftexp1(n, a, aP, nw, w);
        }
    }

        static void cftrec2(int n, float* a, int aP, int nw, float* w)
    {
        int m;

        m = n >> 2;
        cftmdl2(n, a, aP, w, nw - n);
        if (n > CDFT_RECURSIVE_N)
        {
            cftrec1(m, a, aP, nw, w);
            cftrec2(m, a, aP + m, nw, w);
            cftrec1(m, a, aP + 2 * m, nw, w);
            cftrec2(m, a, aP + 3 * m, nw, w);
        }
        else
        {
            cftexp2(n, a, aP, nw, w);
        }
    }

static BINK_NOINLINE void cftexp1(int n, float* a, int aP, int nw, float* w)
    {
        int j, k, l;

        l = n >> 2;
        while (l > 128)
        {
            for (k = l; k < n; k <<= 2)
            {
                for (j = k - l; j < n; j += 4 * k)
                {
                    cftmdl1(l, a, aP + j, w, nw - (l >> 1));
                    cftmdl2(l, a, aP + k + j, w, nw - l);
                    cftmdl1(l, a, aP + 2 * k + j, w, nw - (l >> 1));
                }
            }
            cftmdl1(l, a, aP + n - l, w, nw - (l >> 1));
            l >>= 2;
        }
        for (k = l; k < n; k <<= 2)
        {
            for (j = k - l; j < n; j += 4 * k)
            {
                cftmdl1(l, a, aP + j, w, nw - (l >> 1));
                cftfx41(l, a, aP + j, nw, w);
                cftmdl2(l, a, aP + k + j, w, nw - l);
                cftfx42(l, a, aP + k + j, nw, w);
                cftmdl1(l, a, aP + 2 * k + j, w, nw - (l >> 1));
                cftfx41(l, a, aP + 2 * k + j, nw, w);
            }
        }
        cftmdl1(l, a, aP + n - l, w, nw - (l >> 1));
        cftfx41(l, a, aP + n - l, nw, w);
    }

static BINK_NOINLINE void cftexp2(int n, float* a, int aP, int nw, float* w)
    {
        int j, k, l, m;

        m = n >> 1;
        l = n >> 2;
        while (l > 128)
        {
            for (k = l; k < m; k <<= 2)
            {
                for (j = k - l; j < m; j += 2 * k)
                {
                    cftmdl1(l, a, aP + j, w, nw - (l >> 1));
                    cftmdl1(l, a, aP + m + j, w, nw - (l >> 1));
                }
                for (j = 2 * k - l; j < m; j += 4 * k)
                {
                    cftmdl2(l, a, aP + j, w, nw - l);
                    cftmdl2(l, a, aP + m + j, w, nw - l);
                }
            }
            l >>= 2;
        }
        for (k = l; k < m; k <<= 2)
        {
            for (j = k - l; j < m; j += 2 * k)
            {
                cftmdl1(l, a, aP + j, w, nw - (l >> 1));
                cftfx41(l, a, aP + j, nw, w);
                cftmdl1(l, a, aP + m + j, w, nw - (l >> 1));
                cftfx41(l, a, aP + m + j, nw, w);
            }
            for (j = 2 * k - l; j < m; j += 4 * k)
            {
                cftmdl2(l, a, aP + j, w, nw - l);
                cftfx42(l, a, aP + j, nw, w);
                cftmdl2(l, a, aP + m + j, w, nw - l);
                cftfx42(l, a, aP + m + j, nw, w);
            }
        }
    }

#ifdef BINK_RDFT_SSE2
static void cftmdl1_sse2(int n, float* a, int aP, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, wk1r, wk1i, wk3r, wk3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;
        const __m128i evenSign = _mm_set_epi32(0, (int)0x80000000u, 0, (int)0x80000000u);

        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + 0] + a[aP + j2];
        x0i = a[aP + 1] + a[aP + j2 + 1];
        x1r = a[aP + 0] - a[aP + j2];
        x1i = a[aP + 1] - a[aP + j2 + 1];
        x2r = a[aP + j1] + a[aP + j3];
        x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
        x3r = a[aP + j1] - a[aP + j3];
        x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
        a[aP + 0] = x0r + x2r;
        a[aP + 1] = x0i + x2i;
        a[aP + j1] = x0r - x2r;
        a[aP + j1 + 1] = x0i - x2i;
        a[aP + j2] = x1r - x3i;
        a[aP + j2 + 1] = x1i + x3r;
        a[aP + j3] = x1r + x3i;
        a[aP + j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        k = 4;
        for (j = 2; j < mh - 2; j += 4)
        {
            __m128 a0, a1, a2, a3, x0, x1, x2, x3, sw3, rot, zA, zB;
            __m128 zr, zi, W0, W1, U1, U3, wr1, wi1, wr3, wi3;
            __m128 b0, b1, b2, b3, y0, y1, y2, y3;

            a0 = _mm_loadu_ps(a + aP + j);
            a1 = _mm_loadu_ps(a + aP + j + j1);
            a2 = _mm_loadu_ps(a + aP + j + j2);
            a3 = _mm_loadu_ps(a + aP + j + j3);
            x0 = _mm_add_ps(a0, a2);
            x1 = _mm_sub_ps(a0, a2);
            x2 = _mm_add_ps(a1, a3);
            x3 = _mm_sub_ps(a1, a3);
            _mm_storeu_ps(a + aP + j, _mm_add_ps(x0, x2));
            _mm_storeu_ps(a + aP + j + j1, _mm_sub_ps(x0, x2));
            sw3 = rdft_swap_pairs(x3);
            rot = _mm_xor_ps(sw3, _mm_castsi128_ps(evenSign));
            zA = _mm_add_ps(x1, rot);
            zB = _mm_sub_ps(x1, rot);
            zr = _mm_shuffle_ps(zA, zA, _MM_SHUFFLE(2, 0, 2, 0));
            zi = _mm_shuffle_ps(zA, zA, _MM_SHUFFLE(3, 1, 3, 1));
            W0 = _mm_xor_ps(_mm_loadu_ps(w + wP + k), _mm_castsi128_ps(_mm_set_epi32((int)0x80000000u, 0, 0, 0)));
            W1 = _mm_xor_ps(_mm_loadu_ps(w + wP + k + 4), _mm_castsi128_ps(_mm_set_epi32((int)0x80000000u, 0, 0, 0)));
            U1 = _mm_unpacklo_ps(W0, W1);
            wr1 = _mm_shuffle_ps(U1, U1, _MM_SHUFFLE(1, 0, 1, 0));
            wi1 = _mm_shuffle_ps(U1, U1, _MM_SHUFFLE(3, 2, 3, 2));
            U3 = _mm_unpackhi_ps(W0, W1);
            wr3 = _mm_shuffle_ps(U3, U3, _MM_SHUFFLE(1, 0, 1, 0));
            wi3 = _mm_shuffle_ps(U3, U3, _MM_SHUFFLE(3, 2, 3, 2));
            _mm_storeu_ps(a + aP + j + j2, rdft_cmul_ps(zr, zi, wr1, wi1));
            zr = _mm_shuffle_ps(zB, zB, _MM_SHUFFLE(2, 0, 2, 0));
            zi = _mm_shuffle_ps(zB, zB, _MM_SHUFFLE(3, 1, 3, 1));
            _mm_storeu_ps(a + aP + j + j3, rdft_cmul_conj_ps(zr, zi, wr3, wi3));

            j0 = m - j - 2;
            b0 = rdft_rev_pairs(_mm_loadu_ps(a + aP + j0));
            b1 = rdft_rev_pairs(_mm_loadu_ps(a + aP + j0 + j1));
            b2 = rdft_rev_pairs(_mm_loadu_ps(a + aP + j0 + j2));
            b3 = rdft_rev_pairs(_mm_loadu_ps(a + aP + j0 + j3));
            y0 = _mm_add_ps(b0, b2);
            y1 = _mm_sub_ps(b0, b2);
            y2 = _mm_add_ps(b1, b3);
            y3 = _mm_sub_ps(b1, b3);
            _mm_storeu_ps(a + aP + j0, rdft_rev_pairs(_mm_add_ps(y0, y2)));
            _mm_storeu_ps(a + aP + j0 + j1, rdft_rev_pairs(_mm_sub_ps(y0, y2)));
            sw3 = rdft_swap_pairs(y3);
            rot = _mm_xor_ps(sw3, _mm_castsi128_ps(evenSign));
            zA = _mm_add_ps(y1, rot);
            zB = _mm_sub_ps(y1, rot);
            zr = _mm_shuffle_ps(zA, zA, _MM_SHUFFLE(2, 0, 2, 0));
            zi = _mm_shuffle_ps(zA, zA, _MM_SHUFFLE(3, 1, 3, 1));
            _mm_storeu_ps(a + aP + j0 + j2, rdft_rev_pairs(rdft_cswap_mul_ps(zr, zi, wr1, wi1)));
            zr = _mm_shuffle_ps(zB, zB, _MM_SHUFFLE(2, 0, 2, 0));
            zi = _mm_shuffle_ps(zB, zB, _MM_SHUFFLE(3, 1, 3, 1));
            _mm_storeu_ps(a + aP + j0 + j3, rdft_rev_pairs(rdft_cswap_conj_mul_ps(zr, zi, wr3, wi3)));
            k += 8;
        }
        for (; j < mh; j += 2)
        {
            wk1r = w[wP + k];
            wk1i = w[wP + k + 1];
            wk3r = w[wP + k + 2];
            wk3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j] + a[aP + j2];
            x0i = a[aP + j + 1] + a[aP + j2 + 1];
            x1r = a[aP + j] - a[aP + j2];
            x1i = a[aP + j + 1] - a[aP + j2 + 1];
            x2r = a[aP + j1] + a[aP + j3];
            x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
            x3r = a[aP + j1] - a[aP + j3];
            x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
            a[aP + j] = x0r + x2r;
            a[aP + j + 1] = x0i + x2i;
            a[aP + j1] = x0r - x2r;
            a[aP + j1 + 1] = x0i - x2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[aP + j2] = wk1r * x0r - wk1i * x0i;
            a[aP + j2 + 1] = wk1r * x0i + wk1i * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[aP + j3] = wk3r * x0r + wk3i * x0i;
            a[aP + j3 + 1] = wk3r * x0i - wk3i * x0r;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j0] + a[aP + j2];
            x0i = a[aP + j0 + 1] + a[aP + j2 + 1];
            x1r = a[aP + j0] - a[aP + j2];
            x1i = a[aP + j0 + 1] - a[aP + j2 + 1];
            x2r = a[aP + j1] + a[aP + j3];
            x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
            x3r = a[aP + j1] - a[aP + j3];
            x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
            a[aP + j0] = x0r + x2r;
            a[aP + j0 + 1] = x0i + x2i;
            a[aP + j1] = x0r - x2r;
            a[aP + j1 + 1] = x0i - x2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[aP + j2] = wk1i * x0r - wk1r * x0i;
            a[aP + j2 + 1] = wk1i * x0i + wk1r * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[aP + j3] = wk3i * x0r + wk3r * x0i;
            a[aP + j3 + 1] = wk3i * x0i - wk3r * x0r;
            k += 4;
        }
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + j0] + a[aP + j2];
        x0i = a[aP + j0 + 1] + a[aP + j2 + 1];
        x1r = a[aP + j0] - a[aP + j2];
        x1i = a[aP + j0 + 1] - a[aP + j2 + 1];
        x2r = a[aP + j1] + a[aP + j3];
        x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
        x3r = a[aP + j1] - a[aP + j3];
        x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
        a[aP + j0] = x0r + x2r;
        a[aP + j0 + 1] = x0i + x2i;
        a[aP + j1] = x0r - x2r;
        a[aP + j1 + 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[aP + j2] = wn4r * (x0r - x0i);
        a[aP + j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[aP + j3] = -wn4r * (x0r + x0i);
        a[aP + j3 + 1] = -wn4r * (x0i - x0r);
    }
#endif

        static void cftmdl1(int n, float* a, int aP, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, m, mh;
        float wn4r, wk1r, wk1i, wk3r, wk3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;

        if (rdft_sse2()) {
            cftmdl1_sse2(n, a, aP, w, wP);
            return;
        }
        mh = n >> 3;
        m = 2 * mh;
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + 0] + a[aP + j2];
        x0i = a[aP + 1] + a[aP + j2 + 1];
        x1r = a[aP + 0] - a[aP + j2];
        x1i = a[aP + 1] - a[aP + j2 + 1];
        x2r = a[aP + j1] + a[aP + j3];
        x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
        x3r = a[aP + j1] - a[aP + j3];
        x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
        a[aP + 0] = x0r + x2r;
        a[aP + 1] = x0i + x2i;
        a[aP + j1] = x0r - x2r;
        a[aP + j1 + 1] = x0i - x2i;
        a[aP + j2] = x1r - x3i;
        a[aP + j2 + 1] = x1i + x3r;
        a[aP + j3] = x1r + x3i;
        a[aP + j3 + 1] = x1i - x3r;
        wn4r = w[wP + 1];
        k = 0;
        for (j = 2; j < mh; j += 2)
        {
            k += 4;
            wk1r = w[wP + k];
            wk1i = w[wP + k + 1];
            wk3r = w[wP + k + 2];
            wk3i = -w[wP + k + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j] + a[aP + j2];
            x0i = a[aP + j + 1] + a[aP + j2 + 1];
            x1r = a[aP + j] - a[aP + j2];
            x1i = a[aP + j + 1] - a[aP + j2 + 1];
            x2r = a[aP + j1] + a[aP + j3];
            x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
            x3r = a[aP + j1] - a[aP + j3];
            x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
            a[aP + j] = x0r + x2r;
            a[aP + j + 1] = x0i + x2i;
            a[aP + j1] = x0r - x2r;
            a[aP + j1 + 1] = x0i - x2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[aP + j2] = wk1r * x0r - wk1i * x0i;
            a[aP + j2 + 1] = wk1r * x0i + wk1i * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[aP + j3] = wk3r * x0r + wk3i * x0i;
            a[aP + j3 + 1] = wk3r * x0i - wk3i * x0r;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j0] + a[aP + j2];
            x0i = a[aP + j0 + 1] + a[aP + j2 + 1];
            x1r = a[aP + j0] - a[aP + j2];
            x1i = a[aP + j0 + 1] - a[aP + j2 + 1];
            x2r = a[aP + j1] + a[aP + j3];
            x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
            x3r = a[aP + j1] - a[aP + j3];
            x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
            a[aP + j0] = x0r + x2r;
            a[aP + j0 + 1] = x0i + x2i;
            a[aP + j1] = x0r - x2r;
            a[aP + j1 + 1] = x0i - x2i;
            x0r = x1r - x3i;
            x0i = x1i + x3r;
            a[aP + j2] = wk1i * x0r - wk1r * x0i;
            a[aP + j2 + 1] = wk1i * x0i + wk1r * x0r;
            x0r = x1r + x3i;
            x0i = x1i - x3r;
            a[aP + j3] = wk3i * x0r + wk3r * x0i;
            a[aP + j3 + 1] = wk3i * x0i - wk3r * x0r;
        }
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + j0] + a[aP + j2];
        x0i = a[aP + j0 + 1] + a[aP + j2 + 1];
        x1r = a[aP + j0] - a[aP + j2];
        x1i = a[aP + j0 + 1] - a[aP + j2 + 1];
        x2r = a[aP + j1] + a[aP + j3];
        x2i = a[aP + j1 + 1] + a[aP + j3 + 1];
        x3r = a[aP + j1] - a[aP + j3];
        x3i = a[aP + j1 + 1] - a[aP + j3 + 1];
        a[aP + j0] = x0r + x2r;
        a[aP + j0 + 1] = x0i + x2i;
        a[aP + j1] = x0r - x2r;
        a[aP + j1 + 1] = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        a[aP + j2] = wn4r * (x0r - x0i);
        a[aP + j2 + 1] = wn4r * (x0i + x0r);
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        a[aP + j3] = -wn4r * (x0r + x0i);
        a[aP + j3 + 1] = -wn4r * (x0i - x0r);
    }

static void cftmdl2_sse2(int n, float* a, int aP, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, kr, m, mh;
        float wn4r, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y2r, y2i;
        const __m128i negLane3 = _mm_set_epi32((int)0x80000000u, 0, 0, 0);

        mh = n >> 3;
        m = 2 * mh;
        wn4r = w[wP + 1];
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + 0] - a[aP + j2 + 1];
        x0i = a[aP + 1] + a[aP + j2];
        x1r = a[aP + 0] + a[aP + j2 + 1];
        x1i = a[aP + 1] - a[aP + j2];
        x2r = a[aP + j1] - a[aP + j3 + 1];
        x2i = a[aP + j1 + 1] + a[aP + j3];
        x3r = a[aP + j1] + a[aP + j3 + 1];
        x3i = a[aP + j1 + 1] - a[aP + j3];
        y0r = wn4r * (x2r - x2i);
        y0i = wn4r * (x2i + x2r);
        a[aP + 0] = x0r + y0r;
        a[aP + 1] = x0i + y0i;
        a[aP + j1] = x0r - y0r;
        a[aP + j1 + 1] = x0i - y0i;
        y0r = wn4r * (x3r - x3i);
        y0i = wn4r * (x3i + x3r);
        a[aP + j2] = x1r - y0i;
        a[aP + j2 + 1] = x1i + y0r;
        a[aP + j3] = x1r + y0i;
        a[aP + j3 + 1] = x1i - y0r;
        k = 4;
        kr = 2 * m - 4;
        for (j = 2; j < mh - 2; j += 4)
        {
            __m128 A, B, C, D, P, Q, R, S;
            __m128 xr0, xi0, xr1, xi1, xr2, xi2, xr3, xi3;
            __m128 W0, W1, U1, U3, w1r, w1i, w3r, w3i;
            __m128 D0, D1, V1, V3, d1r, d1i, d3r, d3i;
            __m128 t0, t2, u0, u2;

            A = _mm_loadu_ps(a + aP + j);
            B = _mm_loadu_ps(a + aP + j + j2);
            C = _mm_loadu_ps(a + aP + j + j1);
            D = _mm_loadu_ps(a + aP + j + j3);
            P = _mm_sub_ps(A, rdft_swap_pairs(B));
            Q = _mm_add_ps(A, rdft_swap_pairs(B));
            R = _mm_sub_ps(C, rdft_swap_pairs(D));
            S = _mm_add_ps(C, rdft_swap_pairs(D));
            xr0 = _mm_shuffle_ps(P, P, _MM_SHUFFLE(2, 0, 2, 0));
            xi1 = _mm_shuffle_ps(P, P, _MM_SHUFFLE(3, 1, 3, 1));
            xi0 = _mm_shuffle_ps(Q, Q, _MM_SHUFFLE(3, 1, 3, 1));
            xr1 = _mm_shuffle_ps(Q, Q, _MM_SHUFFLE(2, 0, 2, 0));
            xr2 = _mm_shuffle_ps(R, R, _MM_SHUFFLE(2, 0, 2, 0));
            xi3 = _mm_shuffle_ps(R, R, _MM_SHUFFLE(3, 1, 3, 1));
            xi2 = _mm_shuffle_ps(S, S, _MM_SHUFFLE(3, 1, 3, 1));
            xr3 = _mm_shuffle_ps(S, S, _MM_SHUFFLE(2, 0, 2, 0));
            W0 = _mm_xor_ps(_mm_loadu_ps(w + wP + k), _mm_castsi128_ps(negLane3));
            W1 = _mm_xor_ps(_mm_loadu_ps(w + wP + k + 4), _mm_castsi128_ps(negLane3));
            U1 = _mm_unpacklo_ps(W0, W1);
            U3 = _mm_unpackhi_ps(W0, W1);
            w1r = _mm_shuffle_ps(U1, U1, _MM_SHUFFLE(1, 0, 1, 0));
            w1i = _mm_shuffle_ps(U1, U1, _MM_SHUFFLE(3, 2, 3, 2));
            w3r = _mm_shuffle_ps(U3, U3, _MM_SHUFFLE(1, 0, 1, 0));
            w3i = _mm_shuffle_ps(U3, U3, _MM_SHUFFLE(3, 2, 3, 2));
            D0 = _mm_xor_ps(_mm_loadu_ps(w + wP + kr), _mm_castsi128_ps(negLane3));
            D1 = _mm_xor_ps(_mm_loadu_ps(w + wP + kr - 4), _mm_castsi128_ps(negLane3));
            V1 = _mm_unpacklo_ps(D0, D1);
            V3 = _mm_unpackhi_ps(D0, D1);
            d1r = _mm_shuffle_ps(V1, V1, _MM_SHUFFLE(3, 2, 3, 2));
            d1i = _mm_shuffle_ps(V1, V1, _MM_SHUFFLE(1, 0, 1, 0));
            d3r = _mm_shuffle_ps(V3, V3, _MM_SHUFFLE(3, 2, 3, 2));
            d3i = _mm_shuffle_ps(V3, V3, _MM_SHUFFLE(1, 0, 1, 0));
            t0 = rdft_cmul_ps(xr0, xi0, w1r, w1i);
            t2 = rdft_cmul_ps(xr2, xi2, d1r, d1i);
            _mm_storeu_ps(a + aP + j, _mm_add_ps(t0, t2));
            _mm_storeu_ps(a + aP + j + j1, _mm_sub_ps(t0, t2));
            u0 = rdft_cmul_conj_ps(xr1, xi1, w3r, w3i);
            u2 = rdft_cmul_conj_ps(xr3, xi3, d3r, d3i);
            _mm_storeu_ps(a + aP + j + j2, _mm_add_ps(u0, u2));
            _mm_storeu_ps(a + aP + j + j3, _mm_sub_ps(u0, u2));

            j0 = m - j - 2;
            A = _mm_loadu_ps(a + aP + j0);
            B = _mm_loadu_ps(a + aP + j0 + j2);
            C = _mm_loadu_ps(a + aP + j0 + j1);
            D = _mm_loadu_ps(a + aP + j0 + j3);
            A = rdft_rev_pairs(A);
            B = rdft_rev_pairs(B);
            C = rdft_rev_pairs(C);
            D = rdft_rev_pairs(D);
            P = _mm_sub_ps(A, rdft_swap_pairs(B));
            Q = _mm_add_ps(A, rdft_swap_pairs(B));
            R = _mm_sub_ps(C, rdft_swap_pairs(D));
            S = _mm_add_ps(C, rdft_swap_pairs(D));
            xr0 = _mm_shuffle_ps(P, P, _MM_SHUFFLE(2, 0, 2, 0));
            xi1 = _mm_shuffle_ps(P, P, _MM_SHUFFLE(3, 1, 3, 1));
            xi0 = _mm_shuffle_ps(Q, Q, _MM_SHUFFLE(3, 1, 3, 1));
            xr1 = _mm_shuffle_ps(Q, Q, _MM_SHUFFLE(2, 0, 2, 0));
            xr2 = _mm_shuffle_ps(R, R, _MM_SHUFFLE(2, 0, 2, 0));
            xi3 = _mm_shuffle_ps(R, R, _MM_SHUFFLE(3, 1, 3, 1));
            xi2 = _mm_shuffle_ps(S, S, _MM_SHUFFLE(3, 1, 3, 1));
            xr3 = _mm_shuffle_ps(S, S, _MM_SHUFFLE(2, 0, 2, 0));
            t0 = rdft_cswap_mul_ps(xr0, xi0, d1r, d1i);
            t2 = rdft_cswap_mul_ps(xr2, xi2, w1r, w1i);
            _mm_storeu_ps(a + aP + j0, rdft_rev_pairs(_mm_add_ps(t0, t2)));
            _mm_storeu_ps(a + aP + j0 + j1, rdft_rev_pairs(_mm_sub_ps(t0, t2)));
            u0 = rdft_cswap_conj_mul_ps(xr1, xi1, d3r, d3i);
            u2 = rdft_cswap_conj_mul_ps(xr3, xi3, w3r, w3i);
            _mm_storeu_ps(a + aP + j0 + j2, rdft_rev_pairs(_mm_add_ps(u0, u2)));
            _mm_storeu_ps(a + aP + j0 + j3, rdft_rev_pairs(_mm_sub_ps(u0, u2)));
            k += 8;
            kr -= 8;
        }
        for (; j < mh; j += 2)
        {
            wk1r = w[wP + k];
            wk1i = w[wP + k + 1];
            wk3r = w[wP + k + 2];
            wk3i = -w[wP + k + 3];
            wd1i = w[wP + kr];
            wd1r = w[wP + kr + 1];
            wd3i = w[wP + kr + 2];
            wd3r = -w[wP + kr + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j] - a[aP + j2 + 1];
            x0i = a[aP + j + 1] + a[aP + j2];
            x1r = a[aP + j] + a[aP + j2 + 1];
            x1i = a[aP + j + 1] - a[aP + j2];
            x2r = a[aP + j1] - a[aP + j3 + 1];
            x2i = a[aP + j1 + 1] + a[aP + j3];
            x3r = a[aP + j1] + a[aP + j3 + 1];
            x3i = a[aP + j1 + 1] - a[aP + j3];
            y0r = wk1r * x0r - wk1i * x0i;
            y0i = wk1r * x0i + wk1i * x0r;
            y2r = wd1r * x2r - wd1i * x2i;
            y2i = wd1r * x2i + wd1i * x2r;
            a[aP + j] = y0r + y2r;
            a[aP + j + 1] = y0i + y2i;
            a[aP + j1] = y0r - y2r;
            a[aP + j1 + 1] = y0i - y2i;
            y0r = wk3r * x1r + wk3i * x1i;
            y0i = wk3r * x1i - wk3i * x1r;
            y2r = wd3r * x3r + wd3i * x3i;
            y2i = wd3r * x3i - wd3i * x3r;
            a[aP + j2] = y0r + y2r;
            a[aP + j2 + 1] = y0i + y2i;
            a[aP + j3] = y0r - y2r;
            a[aP + j3 + 1] = y0i - y2i;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j0] - a[aP + j2 + 1];
            x0i = a[aP + j0 + 1] + a[aP + j2];
            x1r = a[aP + j0] + a[aP + j2 + 1];
            x1i = a[aP + j0 + 1] - a[aP + j2];
            x2r = a[aP + j1] - a[aP + j3 + 1];
            x2i = a[aP + j1 + 1] + a[aP + j3];
            x3r = a[aP + j1] + a[aP + j3 + 1];
            x3i = a[aP + j1 + 1] - a[aP + j3];
            y0r = wd1i * x0r - wd1r * x0i;
            y0i = wd1i * x0i + wd1r * x0r;
            y2r = wk1i * x2r - wk1r * x2i;
            y2i = wk1i * x2i + wk1r * x2r;
            a[aP + j0] = y0r + y2r;
            a[aP + j0 + 1] = y0i + y2i;
            a[aP + j1] = y0r - y2r;
            a[aP + j1 + 1] = y0i - y2i;
            y0r = wd3i * x1r + wd3r * x1i;
            y0i = wd3i * x1i - wd3r * x1r;
            y2r = wk3i * x3r + wk3r * x3i;
            y2i = wk3i * x3i - wk3r * x3r;
            a[aP + j2] = y0r + y2r;
            a[aP + j2 + 1] = y0i + y2i;
            a[aP + j3] = y0r - y2r;
            a[aP + j3 + 1] = y0i - y2i;
            k += 4;
            kr -= 4;
        }
        wk1r = w[wP + m];
        wk1i = w[wP + m + 1];
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + j0] - a[aP + j2 + 1];
        x0i = a[aP + j0 + 1] + a[aP + j2];
        x1r = a[aP + j0] + a[aP + j2 + 1];
        x1i = a[aP + j0 + 1] - a[aP + j2];
        x2r = a[aP + j1] - a[aP + j3 + 1];
        x2i = a[aP + j1 + 1] + a[aP + j3];
        x3r = a[aP + j1] + a[aP + j3 + 1];
        x3i = a[aP + j1 + 1] - a[aP + j3];
        y0r = wk1r * x0r - wk1i * x0i;
        y0i = wk1r * x0i + wk1i * x0r;
        y2r = wk1i * x2r - wk1r * x2i;
        y2i = wk1i * x2i + wk1r * x2r;
        a[aP + j0] = y0r + y2r;
        a[aP + j0 + 1] = y0i + y2i;
        a[aP + j1] = y0r - y2r;
        a[aP + j1 + 1] = y0i - y2i;
        y0r = wk1i * x1r - wk1r * x1i;
        y0i = wk1i * x1i + wk1r * x1r;
        y2r = wk1r * x3r - wk1i * x3i;
        y2i = wk1r * x3i + wk1i * x3r;
        a[aP + j2] = y0r - y2r;
        a[aP + j2 + 1] = y0i - y2i;
        a[aP + j3] = y0r + y2r;
        a[aP + j3 + 1] = y0i + y2i;
    }

        static void cftmdl2(int n, float* a, int aP, float* w, int wP)
    {
        int j, j0, j1, j2, j3, k, kr, m, mh;
        float wn4r, wk1r, wk1i, wk3r, wk3i, wd1r, wd1i, wd3r, wd3i;
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y2r, y2i;

        if (rdft_sse2()) {
            cftmdl2_sse2(n, a, aP, w, wP);
            return;
        }

        mh = n >> 3;
        m = 2 * mh;
        wn4r = w[wP + 1];
        j1 = m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + 0] - a[aP + j2 + 1];
        x0i = a[aP + 1] + a[aP + j2];
        x1r = a[aP + 0] + a[aP + j2 + 1];
        x1i = a[aP + 1] - a[aP + j2];
        x2r = a[aP + j1] - a[aP + j3 + 1];
        x2i = a[aP + j1 + 1] + a[aP + j3];
        x3r = a[aP + j1] + a[aP + j3 + 1];
        x3i = a[aP + j1 + 1] - a[aP + j3];
        y0r = wn4r * (x2r - x2i);
        y0i = wn4r * (x2i + x2r);
        a[aP + 0] = x0r + y0r;
        a[aP + 1] = x0i + y0i;
        a[aP + j1] = x0r - y0r;
        a[aP + j1 + 1] = x0i - y0i;
        y0r = wn4r * (x3r - x3i);
        y0i = wn4r * (x3i + x3r);
        a[aP + j2] = x1r - y0i;
        a[aP + j2 + 1] = x1i + y0r;
        a[aP + j3] = x1r + y0i;
        a[aP + j3 + 1] = x1i - y0r;
        k = 0;
        kr = 2 * m;
        for (j = 2; j < mh; j += 2)
        {
            k += 4;
            wk1r = w[wP + k];
            wk1i = w[wP + k + 1];
            wk3r = w[wP + k + 2];
            wk3i = -w[wP + k + 3];
            kr -= 4;
            wd1i = w[wP + kr];
            wd1r = w[wP + kr + 1];
            wd3i = w[wP + kr + 2];
            wd3r = -w[wP + kr + 3];
            j1 = j + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j] - a[aP + j2 + 1];
            x0i = a[aP + j + 1] + a[aP + j2];
            x1r = a[aP + j] + a[aP + j2 + 1];
            x1i = a[aP + j + 1] - a[aP + j2];
            x2r = a[aP + j1] - a[aP + j3 + 1];
            x2i = a[aP + j1 + 1] + a[aP + j3];
            x3r = a[aP + j1] + a[aP + j3 + 1];
            x3i = a[aP + j1 + 1] - a[aP + j3];
            y0r = wk1r * x0r - wk1i * x0i;
            y0i = wk1r * x0i + wk1i * x0r;
            y2r = wd1r * x2r - wd1i * x2i;
            y2i = wd1r * x2i + wd1i * x2r;
            a[aP + j] = y0r + y2r;
            a[aP + j + 1] = y0i + y2i;
            a[aP + j1] = y0r - y2r;
            a[aP + j1 + 1] = y0i - y2i;
            y0r = wk3r * x1r + wk3i * x1i;
            y0i = wk3r * x1i - wk3i * x1r;
            y2r = wd3r * x3r + wd3i * x3i;
            y2i = wd3r * x3i - wd3i * x3r;
            a[aP + j2] = y0r + y2r;
            a[aP + j2 + 1] = y0i + y2i;
            a[aP + j3] = y0r - y2r;
            a[aP + j3 + 1] = y0i - y2i;
            j0 = m - j;
            j1 = j0 + m;
            j2 = j1 + m;
            j3 = j2 + m;
            x0r = a[aP + j0] - a[aP + j2 + 1];
            x0i = a[aP + j0 + 1] + a[aP + j2];
            x1r = a[aP + j0] + a[aP + j2 + 1];
            x1i = a[aP + j0 + 1] - a[aP + j2];
            x2r = a[aP + j1] - a[aP + j3 + 1];
            x2i = a[aP + j1 + 1] + a[aP + j3];
            x3r = a[aP + j1] + a[aP + j3 + 1];
            x3i = a[aP + j1 + 1] - a[aP + j3];
            y0r = wd1i * x0r - wd1r * x0i;
            y0i = wd1i * x0i + wd1r * x0r;
            y2r = wk1i * x2r - wk1r * x2i;
            y2i = wk1i * x2i + wk1r * x2r;
            a[aP + j0] = y0r + y2r;
            a[aP + j0 + 1] = y0i + y2i;
            a[aP + j1] = y0r - y2r;
            a[aP + j1 + 1] = y0i - y2i;
            y0r = wd3i * x1r + wd3r * x1i;
            y0i = wd3i * x1i - wd3r * x1r;
            y2r = wk3i * x3r + wk3r * x3i;
            y2i = wk3i * x3i - wk3r * x3r;
            a[aP + j2] = y0r + y2r;
            a[aP + j2 + 1] = y0i + y2i;
            a[aP + j3] = y0r - y2r;
            a[aP + j3 + 1] = y0i - y2i;
        }
        wk1r = w[wP + m];
        wk1i = w[wP + m + 1];
        j0 = mh;
        j1 = j0 + m;
        j2 = j1 + m;
        j3 = j2 + m;
        x0r = a[aP + j0] - a[aP + j2 + 1];
        x0i = a[aP + j0 + 1] + a[aP + j2];
        x1r = a[aP + j0] + a[aP + j2 + 1];
        x1i = a[aP + j0 + 1] - a[aP + j2];
        x2r = a[aP + j1] - a[aP + j3 + 1];
        x2i = a[aP + j1 + 1] + a[aP + j3];
        x3r = a[aP + j1] + a[aP + j3 + 1];
        x3i = a[aP + j1 + 1] - a[aP + j3];
        y0r = wk1r * x0r - wk1i * x0i;
        y0i = wk1r * x0i + wk1i * x0r;
        y2r = wk1i * x2r - wk1r * x2i;
        y2i = wk1i * x2i + wk1r * x2r;
        a[aP + j0] = y0r + y2r;
        a[aP + j0 + 1] = y0i + y2i;
        a[aP + j1] = y0r - y2r;
        a[aP + j1 + 1] = y0i - y2i;
        y0r = wk1i * x1r - wk1r * x1i;
        y0i = wk1i * x1i + wk1r * x1r;
        y2r = wk1r * x3r - wk1i * x3i;
        y2i = wk1r * x3i + wk1i * x3r;
        a[aP + j2] = y0r - y2r;
        a[aP + j2 + 1] = y0i - y2i;
        a[aP + j3] = y0r + y2r;
        a[aP + j3 + 1] = y0i + y2i;
    }

        static void cftfx41(int n, float* a, int aP, int nw, float* w)
    {
        if (n == 128)
        {
            cftf161(a, aP, w, nw - 8);
            cftf162(a, aP + 32, w, nw - 32);
            cftf161(a, aP + 64, w, nw - 8);
            cftf161(a, aP + 96, w, nw - 8);
        }
        else
        {
            cftf081(a, aP, w, nw - 16);
            cftf082(a, aP + 16, w, nw - 16);
            cftf081(a, aP + 32, w, nw - 16);
            cftf081(a, aP + 48, w, nw - 16);
        }
    }

        static void cftfx42(int n, float* a, int aP, int nw, float* w)
    {
        if (n == 128)
        {
            cftf161(a, aP, w, nw - 8);
            cftf162(a, aP + 32, w, nw - 32);
            cftf161(a, aP + 64, w, nw - 8);
            cftf162(a, aP + 96, w, nw - 32);
        }
        else
        {
            cftf081(a, aP, w, nw - 16);
            cftf082(a, aP + 16, w, nw - 16);
            cftf081(a, aP + 32, w, nw - 16);
            cftf082(a, aP + 48, w, nw - 16);
        }
    }

static void cftf161_sse2(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i;
        __m128 L0, L2, L4, L6, L8, L10, L12, L14;
        __m128 S0, D0, S2, D2, S4, D4, S6, D6;
        __m128 YA, YB, YC, YD, JE, KE, J2, K2;
        __m128 YE, YF, YG, YH, wn, wr, wi, t0, t1, t2;

        wn4r = w[wP + 1];
        wk1i = wn4r * w[wP + 2];
        wk1r = wk1i + w[wP + 2];
        wn = _mm_set1_ps(wn4r);
        wr = _mm_set1_ps(wk1r);
        wi = _mm_set1_ps(wk1i);
        L0 = _mm_loadu_ps(a + aP + 0);
        L8 = _mm_loadu_ps(a + aP + 16);
        L4 = _mm_loadu_ps(a + aP + 8);
        L12 = _mm_loadu_ps(a + aP + 24);
        L2 = _mm_loadu_ps(a + aP + 4);
        L10 = _mm_loadu_ps(a + aP + 20);
        L6 = _mm_loadu_ps(a + aP + 12);
        L14 = _mm_loadu_ps(a + aP + 28);
        S0 = _mm_add_ps(L0, L8);
        D0 = _mm_sub_ps(L0, L8);
        S4 = _mm_add_ps(L4, L12);
        D4 = _mm_sub_ps(L4, L12);
        S2 = _mm_add_ps(L2, L10);
        D2 = _mm_sub_ps(L2, L10);
        S6 = _mm_add_ps(L6, L14);
        D6 = _mm_sub_ps(L6, L14);
        YA = _mm_add_ps(S0, S4);
        YB = _mm_sub_ps(S0, S4);
        YC = _mm_add_ps(S2, S6);
        YD = _mm_sub_ps(S2, S6);
        t0 = rdft_mul_i_ps(D4);
        JE = _mm_add_ps(D0, t0);
        KE = _mm_sub_ps(D0, t0);
        t0 = rdft_mul_i_ps(D6);
        J2 = _mm_add_ps(D2, t0);
        K2 = _mm_sub_ps(D2, t0);
        YE = _mm_shuffle_ps(JE, rdft_cmul_i_ps(rdft_rev_pairs(JE), wr, wi), _MM_SHUFFLE(1, 0, 1, 0));
        YG = _mm_shuffle_ps(KE, rdft_cswap_mul_i_ps(rdft_rev_pairs(KE), wr, wi), _MM_SHUFFLE(1, 0, 1, 0));
        t0 = rdft_cswap_mul_i_ps(rdft_rev_pairs(J2), wr, wi);
        YF = _mm_shuffle_ps(_mm_mul_ps(wn, rdft_rot_ps(J2)), t0, _MM_SHUFFLE(1, 0, 1, 0));
        t0 = rdft_cmul_i_ps(rdft_rev_pairs(K2), wr, wi);
        YH = _mm_shuffle_ps(_mm_mul_ps(wn, rdft_rot2_ps(K2)), t0, _MM_SHUFFLE(1, 0, 1, 0));
        t0 = _mm_add_ps(YA, YC);
        t1 = _mm_sub_ps(YA, YC);
        _mm_storeu_ps(a + aP + 0, rdft_bc_ps(t0, rdft_rev_pairs(t0)));
        t2 = rdft_mul_i_ps(rdft_rev_pairs(t1));
        _mm_storeu_ps(a + aP + 4, rdft_bc_ps(t1, t2));
        t2 = rdft_mul_i_ps(YD);
        t0 = _mm_add_ps(YB, t2);
        t1 = _mm_mul_ps(wn, rdft_rot_ps(_mm_add_ps(rdft_rev_pairs(YB), rdft_mul_i_ps(rdft_rev_pairs(YD)))));
        _mm_storeu_ps(a + aP + 8, rdft_bc_ps(t0, t1));
        t0 = _mm_sub_ps(YB, t2);
        t1 = _mm_mul_ps(wn, rdft_rot_ps(_mm_sub_ps(rdft_rev_pairs(YB), rdft_mul_i_ps(rdft_rev_pairs(YD)))));
        _mm_storeu_ps(a + aP + 12, rdft_bc_ps(t0, rdft_mul_i_ps(t1)));
        t0 = _mm_add_ps(YE, YF);
        t1 = _mm_sub_ps(YE, YF);
        _mm_storeu_ps(a + aP + 16, rdft_bc_ps(t0, rdft_rev_pairs(t0)));
        t2 = rdft_mul_i_ps(rdft_rev_pairs(t1));
        _mm_storeu_ps(a + aP + 20, rdft_bc_ps(t1, t2));
        t0 = _mm_sub_ps(YG, YH);
        t1 = _mm_add_ps(YG, YH);
        _mm_storeu_ps(a + aP + 24, rdft_bc_ps(t0, rdft_rev_pairs(t0)));
        t2 = rdft_mul_i_ps(rdft_rev_pairs(t1));
        _mm_storeu_ps(a + aP + 28, rdft_bc_ps(t1, t2));
    }

        static void cftf161(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i, x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i, y4r, y4i, y5r, y5i, y6r, y6i, y7r, y7i, y8r, y8i, y9r, y9i, y10r, y10i, y11r, y11i, y12r, y12i, y13r, y13i, y14r, y14i, y15r, y15i;

        if (rdft_sse2()) {
            cftf161_sse2(a, aP, w, wP);
            return;
        }

        wn4r = w[wP + 1];
        wk1i = wn4r * w[wP + 2];
        wk1r = wk1i + w[wP + 2];
        x0r = a[aP + 0] + a[aP + 16];
        x0i = a[aP + 1] + a[aP + 17];
        x1r = a[aP + 0] - a[aP + 16];
        x1i = a[aP + 1] - a[aP + 17];
        x2r = a[aP + 8] + a[aP + 24];
        x2i = a[aP + 9] + a[aP + 25];
        x3r = a[aP + 8] - a[aP + 24];
        x3i = a[aP + 9] - a[aP + 25];
        y0r = x0r + x2r;
        y0i = x0i + x2i;
        y4r = x0r - x2r;
        y4i = x0i - x2i;
        y8r = x1r - x3i;
        y8i = x1i + x3r;
        y12r = x1r + x3i;
        y12i = x1i - x3r;
        x0r = a[aP + 2] + a[aP + 18];
        x0i = a[aP + 3] + a[aP + 19];
        x1r = a[aP + 2] - a[aP + 18];
        x1i = a[aP + 3] - a[aP + 19];
        x2r = a[aP + 10] + a[aP + 26];
        x2i = a[aP + 11] + a[aP + 27];
        x3r = a[aP + 10] - a[aP + 26];
        x3i = a[aP + 11] - a[aP + 27];
        y1r = x0r + x2r;
        y1i = x0i + x2i;
        y5r = x0r - x2r;
        y5i = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        y9r = wk1r * x0r - wk1i * x0i;
        y9i = wk1r * x0i + wk1i * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        y13r = wk1i * x0r - wk1r * x0i;
        y13i = wk1i * x0i + wk1r * x0r;
        x0r = a[aP + 4] + a[aP + 20];
        x0i = a[aP + 5] + a[aP + 21];
        x1r = a[aP + 4] - a[aP + 20];
        x1i = a[aP + 5] - a[aP + 21];
        x2r = a[aP + 12] + a[aP + 28];
        x2i = a[aP + 13] + a[aP + 29];
        x3r = a[aP + 12] - a[aP + 28];
        x3i = a[aP + 13] - a[aP + 29];
        y2r = x0r + x2r;
        y2i = x0i + x2i;
        y6r = x0r - x2r;
        y6i = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        y10r = wn4r * (x0r - x0i);
        y10i = wn4r * (x0i + x0r);
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        y14r = wn4r * (x0r + x0i);
        y14i = wn4r * (x0i - x0r);
        x0r = a[aP + 6] + a[aP + 22];
        x0i = a[aP + 7] + a[aP + 23];
        x1r = a[aP + 6] - a[aP + 22];
        x1i = a[aP + 7] - a[aP + 23];
        x2r = a[aP + 14] + a[aP + 30];
        x2i = a[aP + 15] + a[aP + 31];
        x3r = a[aP + 14] - a[aP + 30];
        x3i = a[aP + 15] - a[aP + 31];
        y3r = x0r + x2r;
        y3i = x0i + x2i;
        y7r = x0r - x2r;
        y7i = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        y11r = wk1i * x0r - wk1r * x0i;
        y11i = wk1i * x0i + wk1r * x0r;
        x0r = x1r + x3i;
        x0i = x1i - x3r;
        y15r = wk1r * x0r - wk1i * x0i;
        y15i = wk1r * x0i + wk1i * x0r;
        x0r = y12r - y14r;
        x0i = y12i - y14i;
        x1r = y12r + y14r;
        x1i = y12i + y14i;
        x2r = y13r - y15r;
        x2i = y13i - y15i;
        x3r = y13r + y15r;
        x3i = y13i + y15i;
        a[aP + 24] = x0r + x2r;
        a[aP + 25] = x0i + x2i;
        a[aP + 26] = x0r - x2r;
        a[aP + 27] = x0i - x2i;
        a[aP + 28] = x1r - x3i;
        a[aP + 29] = x1i + x3r;
        a[aP + 30] = x1r + x3i;
        a[aP + 31] = x1i - x3r;
        x0r = y8r + y10r;
        x0i = y8i + y10i;
        x1r = y8r - y10r;
        x1i = y8i - y10i;
        x2r = y9r + y11r;
        x2i = y9i + y11i;
        x3r = y9r - y11r;
        x3i = y9i - y11i;
        a[aP + 16] = x0r + x2r;
        a[aP + 17] = x0i + x2i;
        a[aP + 18] = x0r - x2r;
        a[aP + 19] = x0i - x2i;
        a[aP + 20] = x1r - x3i;
        a[aP + 21] = x1i + x3r;
        a[aP + 22] = x1r + x3i;
        a[aP + 23] = x1i - x3r;
        x0r = y5r - y7i;
        x0i = y5i + y7r;
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        x0r = y5r + y7i;
        x0i = y5i - y7r;
        x3r = wn4r * (x0r - x0i);
        x3i = wn4r * (x0i + x0r);
        x0r = y4r - y6i;
        x0i = y4i + y6r;
        x1r = y4r + y6i;
        x1i = y4i - y6r;
        a[aP + 8] = x0r + x2r;
        a[aP + 9] = x0i + x2i;
        a[aP + 10] = x0r - x2r;
        a[aP + 11] = x0i - x2i;
        a[aP + 12] = x1r - x3i;
        a[aP + 13] = x1i + x3r;
        a[aP + 14] = x1r + x3i;
        a[aP + 15] = x1i - x3r;
        x0r = y0r + y2r;
        x0i = y0i + y2i;
        x1r = y0r - y2r;
        x1i = y0i - y2i;
        x2r = y1r + y3r;
        x2i = y1i + y3i;
        x3r = y1r - y3r;
        x3i = y1i - y3i;
        a[aP + 0] = x0r + x2r;
        a[aP + 1] = x0i + x2i;
        a[aP + 2] = x0r - x2r;
        a[aP + 3] = x0i - x2i;
        a[aP + 4] = x1r - x3i;
        a[aP + 5] = x1i + x3r;
        a[aP + 6] = x1r + x3i;
        a[aP + 7] = x1i - x3r;
    }

static void cftf162_sse2(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i, wk2r, wk2i, wk3r, wk3i;
        __m128 W0, W2, W4, W6, W8, WA, WC, WE;
        __m128 A, Am, B, Bm, c1, c2, x1, x2, t, t2, wn;
        __m128 P, Q, R, S, T, U, G, H;

        wn4r = w[wP + 1];
        wk1r = w[wP + 4];
        wk1i = w[wP + 5];
        wk3r = w[wP + 6];
        wk3i = w[wP + 7];
        wk2r = w[wP + 8];
        wk2i = w[wP + 9];
        wn = _mm_set1_ps(wn4r);
        W0 = _mm_loadu_ps(a + aP + 0);
        W2 = _mm_loadu_ps(a + aP + 4);
        W4 = _mm_loadu_ps(a + aP + 8);
        W6 = _mm_loadu_ps(a + aP + 12);
        W8 = _mm_loadu_ps(a + aP + 16);
        WA = _mm_loadu_ps(a + aP + 20);
        WC = _mm_loadu_ps(a + aP + 24);
        WE = _mm_loadu_ps(a + aP + 28);
        t = rdft_mul_i_ps(W8);
        A = _mm_add_ps(W0, t);
        Am = _mm_sub_ps(W0, t);
        t = rdft_mul_i_ps(WC);
        B = _mm_add_ps(W4, t);
        Bm = _mm_sub_ps(W4, t);
        c1 = _mm_setr_ps(1.0f, 0.0f, wk1r, wk1i);
        c2 = _mm_setr_ps(wn4r, wn4r, wk3i, wk3r);
        x1 = rdft_cmulc_ps(A, c1);
        x2 = rdft_cmulc_ps(B, c2);
        P = _mm_add_ps(x1, x2);
        R = _mm_sub_ps(x1, x2);
        c1 = _mm_setr_ps(1.0f, 0.0f, wk3r, wk3i);
        c2 = _mm_setr_ps(wn4r, -wn4r, wk1r, -wk1i);
        x1 = rdft_cmulc_ps(Am, c1);
        x2 = rdft_cmulc_ps(Bm, c2);
        T = _mm_sub_ps(x1, x2);
        G = _mm_add_ps(x1, x2);
        t = rdft_mul_i_ps(WA);
        A = _mm_add_ps(W2, t);
        Am = _mm_sub_ps(W2, t);
        t = rdft_mul_i_ps(WE);
        B = _mm_add_ps(W6, t);
        Bm = _mm_sub_ps(W6, t);
        c1 = _mm_setr_ps(wk2r, wk2i, wk3r, wk3i);
        c2 = _mm_setr_ps(wk2i, wk2r, wk1i, wk1r);
        x1 = rdft_cmulc_ps(A, c1);
        x2 = rdft_cmulc_ps(B, c2);
        Q = _mm_add_ps(x1, x2);
        S = _mm_sub_ps(x1, x2);
        c1 = _mm_setr_ps(wk2i, wk2r, wk1i, -wk1r);
        c2 = _mm_setr_ps(wk2r, wk2i, -wk3i, -wk3r);
        x1 = rdft_cmulc_ps(Am, c1);
        x2 = rdft_cmulc_ps(Bm, c2);
        U = _mm_sub_ps(x1, x2);
        H = _mm_add_ps(x1, x2);
        t = _mm_add_ps(P, Q);
        _mm_storeu_ps(a + aP + 0, rdft_bc_ps(t, rdft_rev_pairs(t)));
        t = _mm_sub_ps(P, Q);
        _mm_storeu_ps(a + aP + 4, rdft_bc_ps(t, rdft_mul_i_ps(rdft_rev_pairs(t))));
        t = _mm_add_ps(R, rdft_mul_i_ps(S));
        _mm_storeu_ps(a + aP + 8, rdft_bc_ps(t, _mm_mul_ps(wn, rdft_rot_ps(_mm_add_ps(rdft_rev_pairs(R), rdft_mul_i_ps(rdft_rev_pairs(S)))))));
        t = _mm_sub_ps(R, rdft_mul_i_ps(S));
        _mm_storeu_ps(a + aP + 12, rdft_bc_ps(t, rdft_mul_i_ps(_mm_mul_ps(wn, rdft_rot_ps(_mm_sub_ps(rdft_rev_pairs(R), rdft_mul_i_ps(rdft_rev_pairs(S))))))));
        t2 = _mm_add_ps(T, U);
        x1 = _mm_sub_ps(T, U);
        _mm_storeu_ps(a + aP + 16, rdft_bc_ps(t2, rdft_rev_pairs(x1)));
        _mm_storeu_ps(a + aP + 20, rdft_bc_ps(x1, rdft_mul_i_ps(rdft_rev_pairs(t2))));
        t = _mm_add_ps(G, rdft_mul_i_ps(H));
        _mm_storeu_ps(a + aP + 24, rdft_bc_ps(t, _mm_mul_ps(wn, rdft_rot_ps(_mm_sub_ps(rdft_rev_pairs(G), rdft_mul_i_ps(rdft_rev_pairs(H)))))));
        t = _mm_sub_ps(G, rdft_mul_i_ps(H));
        _mm_storeu_ps(a + aP + 28, rdft_bc_ps(t, rdft_mul_i_ps(_mm_mul_ps(wn, rdft_rot_ps(_mm_add_ps(rdft_rev_pairs(G), rdft_mul_i_ps(rdft_rev_pairs(H))))))));
    }

static void cftf162(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i, wk2r, wk2i, wk3r, wk3i, x0r, x0i, x1r, x1i, x2r, x2i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i, y4r, y4i, y5r, y5i, y6r, y6i, y7r, y7i, y8r, y8i, y9r, y9i, y10r, y10i, y11r, y11i, y12r, y12i, y13r, y13i, y14r, y14i, y15r, y15i;

        if (rdft_sse2()) {
            cftf162_sse2(a, aP, w, wP);
            return;
        }

        wn4r = w[wP + 1];
        wk1r = w[wP + 4];
        wk1i = w[wP + 5];
        wk3r = w[wP + 6];
        wk3i = w[wP + 7];
        wk2r = w[wP + 8];
        wk2i = w[wP + 9];
        x1r = a[aP + 0] - a[aP + 17];
        x1i = a[aP + 1] + a[aP + 16];
        x0r = a[aP + 8] - a[aP + 25];
        x0i = a[aP + 9] + a[aP + 24];
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        y0r = x1r + x2r;
        y0i = x1i + x2i;
        y4r = x1r - x2r;
        y4i = x1i - x2i;
        x1r = a[aP + 0] + a[aP + 17];
        x1i = a[aP + 1] - a[aP + 16];
        x0r = a[aP + 8] + a[aP + 25];
        x0i = a[aP + 9] - a[aP + 24];
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        y8r = x1r - x2i;
        y8i = x1i + x2r;
        y12r = x1r + x2i;
        y12i = x1i - x2r;
        x0r = a[aP + 2] - a[aP + 19];
        x0i = a[aP + 3] + a[aP + 18];
        x1r = wk1r * x0r - wk1i * x0i;
        x1i = wk1r * x0i + wk1i * x0r;
        x0r = a[aP + 10] - a[aP + 27];
        x0i = a[aP + 11] + a[aP + 26];
        x2r = wk3i * x0r - wk3r * x0i;
        x2i = wk3i * x0i + wk3r * x0r;
        y1r = x1r + x2r;
        y1i = x1i + x2i;
        y5r = x1r - x2r;
        y5i = x1i - x2i;
        x0r = a[aP + 2] + a[aP + 19];
        x0i = a[aP + 3] - a[aP + 18];
        x1r = wk3r * x0r - wk3i * x0i;
        x1i = wk3r * x0i + wk3i * x0r;
        x0r = a[aP + 10] + a[aP + 27];
        x0i = a[aP + 11] - a[aP + 26];
        x2r = wk1r * x0r + wk1i * x0i;
        x2i = wk1r * x0i - wk1i * x0r;
        y9r = x1r - x2r;
        y9i = x1i - x2i;
        y13r = x1r + x2r;
        y13i = x1i + x2i;
        x0r = a[aP + 4] - a[aP + 21];
        x0i = a[aP + 5] + a[aP + 20];
        x1r = wk2r * x0r - wk2i * x0i;
        x1i = wk2r * x0i + wk2i * x0r;
        x0r = a[aP + 12] - a[aP + 29];
        x0i = a[aP + 13] + a[aP + 28];
        x2r = wk2i * x0r - wk2r * x0i;
        x2i = wk2i * x0i + wk2r * x0r;
        y2r = x1r + x2r;
        y2i = x1i + x2i;
        y6r = x1r - x2r;
        y6i = x1i - x2i;
        x0r = a[aP + 4] + a[aP + 21];
        x0i = a[aP + 5] - a[aP + 20];
        x1r = wk2i * x0r - wk2r * x0i;
        x1i = wk2i * x0i + wk2r * x0r;
        x0r = a[aP + 12] + a[aP + 29];
        x0i = a[aP + 13] - a[aP + 28];
        x2r = wk2r * x0r - wk2i * x0i;
        x2i = wk2r * x0i + wk2i * x0r;
        y10r = x1r - x2r;
        y10i = x1i - x2i;
        y14r = x1r + x2r;
        y14i = x1i + x2i;
        x0r = a[aP + 6] - a[aP + 23];
        x0i = a[aP + 7] + a[aP + 22];
        x1r = wk3r * x0r - wk3i * x0i;
        x1i = wk3r * x0i + wk3i * x0r;
        x0r = a[aP + 14] - a[aP + 31];
        x0i = a[aP + 15] + a[aP + 30];
        x2r = wk1i * x0r - wk1r * x0i;
        x2i = wk1i * x0i + wk1r * x0r;
        y3r = x1r + x2r;
        y3i = x1i + x2i;
        y7r = x1r - x2r;
        y7i = x1i - x2i;
        x0r = a[aP + 6] + a[aP + 23];
        x0i = a[aP + 7] - a[aP + 22];
        x1r = wk1i * x0r + wk1r * x0i;
        x1i = wk1i * x0i - wk1r * x0r;
        x0r = a[aP + 14] + a[aP + 31];
        x0i = a[aP + 15] - a[aP + 30];
        x2r = wk3i * x0r - wk3r * x0i;
        x2i = wk3i * x0i + wk3r * x0r;
        y11r = x1r + x2r;
        y11i = x1i + x2i;
        y15r = x1r - x2r;
        y15i = x1i - x2i;
        x1r = y0r + y2r;
        x1i = y0i + y2i;
        x2r = y1r + y3r;
        x2i = y1i + y3i;
        a[aP + 0] = x1r + x2r;
        a[aP + 1] = x1i + x2i;
        a[aP + 2] = x1r - x2r;
        a[aP + 3] = x1i - x2i;
        x1r = y0r - y2r;
        x1i = y0i - y2i;
        x2r = y1r - y3r;
        x2i = y1i - y3i;
        a[aP + 4] = x1r - x2i;
        a[aP + 5] = x1i + x2r;
        a[aP + 6] = x1r + x2i;
        a[aP + 7] = x1i - x2r;
        x1r = y4r - y6i;
        x1i = y4i + y6r;
        x0r = y5r - y7i;
        x0i = y5i + y7r;
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        a[aP + 8] = x1r + x2r;
        a[aP + 9] = x1i + x2i;
        a[aP + 10] = x1r - x2r;
        a[aP + 11] = x1i - x2i;
        x1r = y4r + y6i;
        x1i = y4i - y6r;
        x0r = y5r + y7i;
        x0i = y5i - y7r;
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        a[aP + 12] = x1r - x2i;
        a[aP + 13] = x1i + x2r;
        a[aP + 14] = x1r + x2i;
        a[aP + 15] = x1i - x2r;
        x1r = y8r + y10r;
        x1i = y8i + y10i;
        x2r = y9r - y11r;
        x2i = y9i - y11i;
        a[aP + 16] = x1r + x2r;
        a[aP + 17] = x1i + x2i;
        a[aP + 18] = x1r - x2r;
        a[aP + 19] = x1i - x2i;
        x1r = y8r - y10r;
        x1i = y8i - y10i;
        x2r = y9r + y11r;
        x2i = y9i + y11i;
        a[aP + 20] = x1r - x2i;
        a[aP + 21] = x1i + x2r;
        a[aP + 22] = x1r + x2i;
        a[aP + 23] = x1i - x2r;
        x1r = y12r - y14i;
        x1i = y12i + y14r;
        x0r = y13r + y15i;
        x0i = y13i - y15r;
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        a[aP + 24] = x1r + x2r;
        a[aP + 25] = x1i + x2i;
        a[aP + 26] = x1r - x2r;
        a[aP + 27] = x1i - x2i;
        x1r = y12r + y14i;
        x1i = y12i - y14r;
        x0r = y13r - y15i;
        x0i = y13i + y15r;
        x2r = wn4r * (x0r - x0i);
        x2i = wn4r * (x0i + x0r);
        a[aP + 28] = x1r - x2i;
        a[aP + 29] = x1i + x2r;
        a[aP + 30] = x1r + x2i;
        a[aP + 31] = x1i - x2r;
    }

static void cftf081_sse2(float* a, int aP, float* w, int wP)
    {
        float wn4r;
        __m128 V0, V1, V2, V3, S04, D04, S26, D26, U04, U26, iq, J, K, wn, t;

        wn4r = w[wP + 1];
        wn = _mm_set1_ps(wn4r);
        V0 = _mm_loadu_ps(a + aP + 0);
        V1 = _mm_loadu_ps(a + aP + 8);
        V2 = _mm_loadu_ps(a + aP + 4);
        V3 = _mm_loadu_ps(a + aP + 12);
        S04 = _mm_add_ps(V0, V1);
        D04 = _mm_sub_ps(V0, V1);
        S26 = _mm_add_ps(V2, V3);
        D26 = _mm_sub_ps(V2, V3);
        U04 = _mm_add_ps(S04, S26);
        U26 = _mm_sub_ps(S04, S26);
        iq = rdft_mul_i_ps(D26);
        J = _mm_add_ps(D04, iq);
        K = _mm_sub_ps(D04, iq);
        t = rdft_rev_pairs(U04);
        _mm_storeu_ps(a + aP + 0, rdft_bc_ps(U04, t));
        t = rdft_mul_i_ps(rdft_rev_pairs(U26));
        _mm_storeu_ps(a + aP + 4, rdft_bc_ps(U26, t));
        t = _mm_mul_ps(wn, rdft_rot_ps(rdft_rev_pairs(J)));
        _mm_storeu_ps(a + aP + 8, rdft_bc_ps(J, t));
        t = rdft_mul_i_ps(_mm_mul_ps(wn, rdft_rot_ps(rdft_rev_pairs(K))));
        _mm_storeu_ps(a + aP + 12, rdft_bc_ps(K, t));
    }

        static void cftf081(float* a, int aP, float* w, int wP)
    {
        float wn4r, x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i, y4r, y4i, y5r, y5i, y6r, y6i, y7r, y7i;

        if (rdft_sse2()) {
            cftf081_sse2(a, aP, w, wP);
            return;
        }

        wn4r = w[wP + 1];
        x0r = a[aP + 0] + a[aP + 8];
        x0i = a[aP + 1] + a[aP + 9];
        x1r = a[aP + 0] - a[aP + 8];
        x1i = a[aP + 1] - a[aP + 9];
        x2r = a[aP + 4] + a[aP + 12];
        x2i = a[aP + 5] + a[aP + 13];
        x3r = a[aP + 4] - a[aP + 12];
        x3i = a[aP + 5] - a[aP + 13];
        y0r = x0r + x2r;
        y0i = x0i + x2i;
        y2r = x0r - x2r;
        y2i = x0i - x2i;
        y1r = x1r - x3i;
        y1i = x1i + x3r;
        y3r = x1r + x3i;
        y3i = x1i - x3r;
        x0r = a[aP + 2] + a[aP + 10];
        x0i = a[aP + 3] + a[aP + 11];
        x1r = a[aP + 2] - a[aP + 10];
        x1i = a[aP + 3] - a[aP + 11];
        x2r = a[aP + 6] + a[aP + 14];
        x2i = a[aP + 7] + a[aP + 15];
        x3r = a[aP + 6] - a[aP + 14];
        x3i = a[aP + 7] - a[aP + 15];
        y4r = x0r + x2r;
        y4i = x0i + x2i;
        y6r = x0r - x2r;
        y6i = x0i - x2i;
        x0r = x1r - x3i;
        x0i = x1i + x3r;
        x2r = x1r + x3i;
        x2i = x1i - x3r;
        y5r = wn4r * (x0r - x0i);
        y5i = wn4r * (x0r + x0i);
        y7r = wn4r * (x2r - x2i);
        y7i = wn4r * (x2r + x2i);
        a[aP + 8] = y1r + y5r;
        a[aP + 9] = y1i + y5i;
        a[aP + 10] = y1r - y5r;
        a[aP + 11] = y1i - y5i;
        a[aP + 12] = y3r - y7i;
        a[aP + 13] = y3i + y7r;
        a[aP + 14] = y3r + y7i;
        a[aP + 15] = y3i - y7r;
        a[aP + 0] = y0r + y4r;
        a[aP + 1] = y0i + y4i;
        a[aP + 2] = y0r - y4r;
        a[aP + 3] = y0i - y4i;
        a[aP + 4] = y2r - y6i;
        a[aP + 5] = y2i + y6r;
        a[aP + 6] = y2r + y6i;
        a[aP + 7] = y2i - y6r;
    }

static void cftf082_sse2(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i;
        __m128 V0, V1, V2, V3, d0, d1, d2, d3, d4, d5, d6, d7;
        __m128 y0, y1, y2, y3, y4, y5, y6, y7, wn, wr, wi, t;

        wn4r = w[wP + 1];
        wk1r = w[wP + 4];
        wk1i = w[wP + 5];
        wn = _mm_set1_ps(wn4r);
        wr = _mm_set1_ps(wk1r);
        wi = _mm_set1_ps(wk1i);
        V0 = _mm_loadu_ps(a + aP + 0);
        V1 = _mm_loadu_ps(a + aP + 8);
        V2 = _mm_loadu_ps(a + aP + 4);
        V3 = _mm_loadu_ps(a + aP + 12);
        d0 = _mm_shuffle_ps(V0, V0, _MM_SHUFFLE(1, 0, 1, 0));
        d1 = _mm_shuffle_ps(V0, V0, _MM_SHUFFLE(3, 2, 3, 2));
        d2 = _mm_shuffle_ps(V2, V2, _MM_SHUFFLE(1, 0, 1, 0));
        d3 = _mm_shuffle_ps(V2, V2, _MM_SHUFFLE(3, 2, 3, 2));
        d4 = _mm_shuffle_ps(V1, V1, _MM_SHUFFLE(1, 0, 1, 0));
        d5 = _mm_shuffle_ps(V1, V1, _MM_SHUFFLE(3, 2, 3, 2));
        d6 = _mm_shuffle_ps(V3, V3, _MM_SHUFFLE(1, 0, 1, 0));
        d7 = _mm_shuffle_ps(V3, V3, _MM_SHUFFLE(3, 2, 3, 2));
        y0 = _mm_add_ps(d0, rdft_mul_i_ps(d4));
        y1 = _mm_sub_ps(d0, rdft_mul_i_ps(d4));
        t = _mm_add_ps(d2, rdft_mul_i_ps(d6));
        y2 = _mm_mul_ps(wn, rdft_rot_ps(t));
        t = _mm_sub_ps(d2, rdft_mul_i_ps(d6));
        y3 = _mm_mul_ps(wn, rdft_rot_ps(t));
        t = _mm_add_ps(d1, rdft_mul_i_ps(d5));
        y4 = rdft_cmul_i_ps(t, wr, wi);
        t = _mm_sub_ps(d1, rdft_mul_i_ps(d5));
        y5 = rdft_cswap_mul_i_ps(t, wr, wi);
        t = _mm_add_ps(d3, rdft_mul_i_ps(d7));
        y6 = rdft_cswap_mul_i_ps(t, wr, wi);
        t = _mm_sub_ps(d3, rdft_mul_i_ps(d7));
        y7 = rdft_cmul_i_ps(t, wr, wi);
        t = _mm_add_ps(y0, y2);
        _mm_storeu_ps(a + aP + 0, rdft_bc_ps(t, _mm_add_ps(y4, y6)));
        t = _mm_sub_ps(y0, y2);
        _mm_storeu_ps(a + aP + 4, rdft_bc_ps(t, rdft_mul_i_ps(_mm_sub_ps(y4, y6))));
        t = rdft_mul_i_ps(y3);
        _mm_storeu_ps(a + aP + 8, rdft_bc_ps(_mm_add_ps(y1, t), _mm_sub_ps(y5, y7)));
        t = rdft_mul_i_ps(_mm_add_ps(y5, y7));
        _mm_storeu_ps(a + aP + 12, rdft_bc_ps(_mm_sub_ps(y1, rdft_mul_i_ps(y3)), t));
    }

        static void cftf082(float* a, int aP, float* w, int wP)
    {
        float wn4r, wk1r, wk1i, x0r, x0i, x1r, x1i, y0r, y0i, y1r, y1i, y2r, y2i, y3r, y3i, y4r, y4i, y5r, y5i, y6r, y6i, y7r, y7i;

        if (rdft_sse2()) {
            cftf082_sse2(a, aP, w, wP);
            return;
        }

        wn4r = w[wP + 1];
        wk1r = w[wP + 4];
        wk1i = w[wP + 5];
        y0r = a[aP + 0] - a[aP + 9];
        y0i = a[aP + 1] + a[aP + 8];
        y1r = a[aP + 0] + a[aP + 9];
        y1i = a[aP + 1] - a[aP + 8];
        x0r = a[aP + 4] - a[aP + 13];
        x0i = a[aP + 5] + a[aP + 12];
        y2r = wn4r * (x0r - x0i);
        y2i = wn4r * (x0i + x0r);
        x0r = a[aP + 4] + a[aP + 13];
        x0i = a[aP + 5] - a[aP + 12];
        y3r = wn4r * (x0r - x0i);
        y3i = wn4r * (x0i + x0r);
        x0r = a[aP + 2] - a[aP + 11];
        x0i = a[aP + 3] + a[aP + 10];
        y4r = wk1r * x0r - wk1i * x0i;
        y4i = wk1r * x0i + wk1i * x0r;
        x0r = a[aP + 2] + a[aP + 11];
        x0i = a[aP + 3] - a[aP + 10];
        y5r = wk1i * x0r - wk1r * x0i;
        y5i = wk1i * x0i + wk1r * x0r;
        x0r = a[aP + 6] - a[aP + 15];
        x0i = a[aP + 7] + a[aP + 14];
        y6r = wk1i * x0r - wk1r * x0i;
        y6i = wk1i * x0i + wk1r * x0r;
        x0r = a[aP + 6] + a[aP + 15];
        x0i = a[aP + 7] - a[aP + 14];
        y7r = wk1r * x0r - wk1i * x0i;
        y7i = wk1r * x0i + wk1i * x0r;
        x0r = y0r + y2r;
        x0i = y0i + y2i;
        x1r = y4r + y6r;
        x1i = y4i + y6i;
        a[aP + 0] = x0r + x1r;
        a[aP + 1] = x0i + x1i;
        a[aP + 2] = x0r - x1r;
        a[aP + 3] = x0i - x1i;
        x0r = y0r - y2r;
        x0i = y0i - y2i;
        x1r = y4r - y6r;
        x1i = y4i - y6i;
        a[aP + 4] = x0r - x1i;
        a[aP + 5] = x0i + x1r;
        a[aP + 6] = x0r + x1i;
        a[aP + 7] = x0i - x1r;
        x0r = y1r - y3i;
        x0i = y1i + y3r;
        x1r = y5r - y7r;
        x1i = y5i - y7i;
        a[aP + 8] = x0r + x1r;
        a[aP + 9] = x0i + x1i;
        a[aP + 10] = x0r - x1r;
        a[aP + 11] = x0i - x1i;
        x0r = y1r + y3i;
        x0i = y1i - y3r;
        x1r = y5r + y7r;
        x1i = y5i + y7i;
        a[aP + 12] = x0r - x1i;
        a[aP + 13] = x0i + x1r;
        a[aP + 14] = x0r + x1i;
        a[aP + 15] = x0i - x1r;
    }

static BINK_NOINLINE void cftf040(float* a)
    {
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;

        x0r = a[0] + a[4];
        x0i = a[1] + a[5];
        x1r = a[0] - a[4];
        x1i = a[1] - a[5];
        x2r = a[2] + a[6];
        x2i = a[3] + a[7];
        x3r = a[2] - a[6];
        x3i = a[3] - a[7];
        a[0] = x0r + x2r;
        a[1] = x0i + x2i;
        a[4] = x0r - x2r;
        a[5] = x0i - x2i;
        a[2] = x1r - x3i;
        a[3] = x1i + x3r;
        a[6] = x1r + x3i;
        a[7] = x1i - x3r;
    }

static BINK_NOINLINE void cftb040(float* a)
    {
        float x0r, x0i, x1r, x1i, x2r, x2i, x3r, x3i;

        x0r = a[0] + a[4];
        x0i = a[1] + a[5];
        x1r = a[0] - a[4];
        x1i = a[1] - a[5];
        x2r = a[2] + a[6];
        x2i = a[3] + a[7];
        x3r = a[2] - a[6];
        x3i = a[3] - a[7];
        a[0] = x0r + x2r;
        a[1] = x0i + x2i;
        a[4] = x0r - x2r;
        a[5] = x0i - x2i;
        a[2] = x1r + x3i;
        a[3] = x1i - x3r;
        a[6] = x1r - x3i;
        a[7] = x1i + x3r;
    }

        static void cftx020(float* a)
    {
        float x0r, x0i;

        x0r = a[0] - a[2];
        x0i = a[1] - a[3];
        a[0] += a[2];
        a[1] += a[3];
        a[2] = x0r;
        a[3] = x0i;
    }

#ifdef BINK_RDFT_SSE2
static void rftfsub_sse2(int n, float* a, int nc, float* c, int cP)
    {
        int j, k, kk, m;
        const __m128 half = _mm_set1_ps(0.5f);
        const __m128i oddSign = _mm_set_epi32((int)0x80000000u, 0, (int)0x80000000u, 0);
        float wkr, wki, xr, xi, yr, yi;

        m = n >> 1;
        kk = 1;
        for (j = 2; j < m - 2; j += 4)
        {
            __m128 zj, zraw, zk, kc, kz, d, dxr, dxi, kr, ki, pr, pi, res, t;

            zj = _mm_loadu_ps(a + j);
            zraw = _mm_loadu_ps(a + n - j - 2);
            zk = _mm_shuffle_ps(zraw, zraw, _MM_SHUFFLE(1, 0, 3, 2));
            zk = _mm_xor_ps(zk, _mm_castsi128_ps(oddSign));
            d = _mm_sub_ps(zj, zk);
            dxr = _mm_shuffle_ps(d, d, _MM_SHUFFLE(2, 0, 2, 0));
            dxi = _mm_shuffle_ps(d, d, _MM_SHUFFLE(3, 1, 3, 1));
            kc = _mm_loadu_ps(c + cP + nc - kk - 1);
            kr = _mm_sub_ps(half, _mm_shuffle_ps(kc, kc, _MM_SHUFFLE(2, 3, 0, 1)));
            kz = _mm_loadu_ps(c + cP + kk);
            ki = _mm_shuffle_ps(kz, kz, _MM_SHUFFLE(1, 0, 1, 0));
            pr = _mm_sub_ps(_mm_mul_ps(kr, dxr), _mm_mul_ps(ki, dxi));
            pi = _mm_add_ps(_mm_mul_ps(kr, dxi), _mm_mul_ps(ki, dxr));
            res = _mm_unpacklo_ps(pr, pi);
            _mm_storeu_ps(a + j, _mm_sub_ps(zj, res));
            t = _mm_xor_ps(res, _mm_castsi128_ps(oddSign));
            t = _mm_shuffle_ps(t, t, _MM_SHUFFLE(1, 0, 3, 2));
            _mm_storeu_ps(a + n - j - 2, _mm_add_ps(zraw, t));
            kk += 2;
        }
        for (; j < m; j += 2)
        {
            k = n - j;
            wkr = 0.5f - c[cP + nc - kk];
            wki = c[cP + kk];
            xr = a[j] - a[k];
            xi = a[j + 1] + a[k + 1];
            yr = wkr * xr - wki * xi;
            yi = wkr * xi + wki * xr;
            a[j] -= yr;
            a[j + 1] -= yi;
            a[k] += yr;
            a[k + 1] -= yi;
            kk += 1;
        }
    }

static void rftbsub_sse2(int n, float* a, int nc, float* c, int cP)
    {
        int j, k, kk, m;
        const __m128 half = _mm_set1_ps(0.5f);
        const __m128i oddSign = _mm_set_epi32((int)0x80000000u, 0, (int)0x80000000u, 0);
        float wkr, wki, xr, xi, yr, yi;

        m = n >> 1;
        kk = 1;
        for (j = 2; j < m - 2; j += 4)
        {
            __m128 zj, zraw, zk, kc, kz, d, dxr, dxi, kr, ki, pr, pi, res, t;

            zj = _mm_loadu_ps(a + j);
            zraw = _mm_loadu_ps(a + n - j - 2);
            zk = _mm_shuffle_ps(zraw, zraw, _MM_SHUFFLE(1, 0, 3, 2));
            zk = _mm_xor_ps(zk, _mm_castsi128_ps(oddSign));
            d = _mm_sub_ps(zj, zk);
            dxr = _mm_shuffle_ps(d, d, _MM_SHUFFLE(2, 0, 2, 0));
            dxi = _mm_shuffle_ps(d, d, _MM_SHUFFLE(3, 1, 3, 1));
            kc = _mm_loadu_ps(c + cP + nc - kk - 1);
            kr = _mm_sub_ps(half, _mm_shuffle_ps(kc, kc, _MM_SHUFFLE(2, 3, 0, 1)));
            kz = _mm_loadu_ps(c + cP + kk);
            ki = _mm_shuffle_ps(kz, kz, _MM_SHUFFLE(1, 0, 1, 0));
            pr = _mm_add_ps(_mm_mul_ps(kr, dxr), _mm_mul_ps(ki, dxi));
            pi = _mm_sub_ps(_mm_mul_ps(kr, dxi), _mm_mul_ps(ki, dxr));
            res = _mm_unpacklo_ps(pr, pi);
            _mm_storeu_ps(a + j, _mm_sub_ps(zj, res));
            t = _mm_xor_ps(res, _mm_castsi128_ps(oddSign));
            t = _mm_shuffle_ps(t, t, _MM_SHUFFLE(1, 0, 3, 2));
            _mm_storeu_ps(a + n - j - 2, _mm_add_ps(zraw, t));
            kk += 2;
        }
        for (; j < m; j += 2)
        {
            k = n - j;
            wkr = 0.5f - c[cP + nc - kk];
            wki = c[cP + kk];
            xr = a[j] - a[k];
            xi = a[j + 1] + a[k + 1];
            yr = wkr * xr + wki * xi;
            yi = wkr * xi - wki * xr;
            a[j] -= yr;
            a[j + 1] -= yi;
            a[k] += yr;
            a[k + 1] -= yi;
            kk += 1;
        }
    }
#endif

static BINK_NOINLINE void rftfsub(int n, float* a, int nc, float* c, int cP)
    {
        int j, k, kk, ks, m;
        float wkr, wki, xr, xi, yr, yi;

        if (rdft_sse2() && 2 * nc / (n >> 1) == 1) {
            rftfsub_sse2(n, a, nc, c, cP);
            return;
        }
        m = n >> 1;
        ks = 2 * nc / m;
        kk = 0;
        for (j = 2; j < m; j += 2)
        {
            k = n - j;
            kk += ks;
            wkr = 0.5f - c[cP + nc - kk];
            wki = c[cP + kk];
            xr = a[j] - a[k];
            xi = a[j + 1] + a[k + 1];
            yr = wkr * xr - wki * xi;
            yi = wkr * xi + wki * xr;
            a[j] -= yr;
            a[j + 1] -= yi;
            a[k] += yr;
            a[k + 1] -= yi;
        }
    }

static BINK_NOINLINE void rftbsub(int n, float* a, int nc, float* c, int cP)
    {
        int j, k, kk, ks, m;
        float wkr, wki, xr, xi, yr, yi;

        if (rdft_sse2() && 2 * nc / (n >> 1) == 1) {
            rftbsub_sse2(n, a, nc, c, cP);
            return;
        }
        m = n >> 1;
        ks = 2 * nc / m;
        kk = 0;
        for (j = 2; j < m; j += 2)
        {
            k = n - j;
            kk += ks;
            wkr = 0.5f - c[cP + nc - kk];
            wki = c[cP + kk];
            xr = a[j] - a[k];
            xi = a[j + 1] + a[k + 1];
            yr = wkr * xr + wki * xi;
            yi = wkr * xi - wki * xr;
            a[j] -= yr;
            a[j + 1] -= yi;
            a[k] += yr;
            a[k + 1] -= yi;
        }
    }


// ---------------------------------------------------------------------------
// rdft entry + tables (orig-exact double trig, rounding at float stores)
// ---------------------------------------------------------------------------

void bink_rdft(int n, int isgn, float* a, int* ip, float* w)
{
    int nw, nc;
    float xi;

    nw = ip[0];
    if (n > (nw << 2)) {
        nw = n >> 2;
        makewt(nw, ip, w);
    }
    nc = ip[1];
    if (n > (nc << 2)) {
        nc = n >> 2;
        makect(nc, ip, w, nw);
    }
    if (isgn >= 0) {
        if (n > 4) {
            cftfsub(n, a, ip, 2, nw, w);
            rftfsub(n, a, nc, w, nw);
        } else if (n == 4) {
            cftfsub(n, a, ip, 2, nw, w);
        }
        xi = a[0] - a[1];
        a[0] += a[1];
        a[1] = xi;
    } else {
        a[1] = 0.5f * (a[0] - a[1]);
        a[0] -= a[1];
        if (n > 4) {
            rftbsub(n, a, nc, w, nw);
            cftbsub(n, a, ip, 2, nw, w);
        } else if (n == 4) {
            cftbsub(n, a, ip, 2, nw, w);
        }
    }
}

static void makewt(int nw, int* ip, float* w)
{
    int j, nwh, nw0, nw1;
    float delta, wn4r, wk1r, wk1i, wk3r, wk3i;
    double t;

    ip[0] = nw;
    ip[1] = 1;
    if (nw > 2) {
        nwh = nw >> 1;
        delta = (float)(atan2(1.0, 1.0) / (double)nwh);
        wn4r = (float)cos((double)nwh * (double)delta);
        w[0] = 1;
        w[1] = wn4r;
        if (nwh >= 4) {
            w[2] = (float)(0.5 / cos((double)delta + (double)delta));
            w[3] = (float)(0.5 / cos((double)delta * 6.0));
        }
        for (j = 4; j < nwh; j += 4) {
            t = (double)j * (double)delta;
            w[j]     = (float)cos(t);
            w[j + 1] = (float)sin(t);
            t *= 3.0;
            w[j + 2] = (float)cos(t);
            w[j + 3] = (float)sin(t);
        }
        nw0 = 0;
        while (nwh > 2) {
            nw1 = nw0 + nwh;
            nwh >>= 1;
            w[nw1] = 1;
            w[nw1 + 1] = wn4r;
            if (nwh >= 4) {
                wk1r = w[nw0 + 4];
                wk3r = w[nw0 + 6];
                w[nw1 + 2] = (float)(0.5 / (double)wk1r);
                w[nw1 + 3] = (float)(0.5 / (double)wk3r);
            }
            for (j = 4; j < nwh; j += 4) {
                wk1r = w[nw0 + 2 * j];
                wk1i = w[nw0 + 2 * j + 1];
                wk3r = w[nw0 + 2 * j + 2];
                wk3i = w[nw0 + 2 * j + 3];
                w[nw1 + j] = wk1r;
                w[nw1 + j + 1] = wk1i;
                w[nw1 + j + 2] = wk3r;
                w[nw1 + j + 3] = wk3i;
            }
            nw0 = nw1;
        }
    }
}

static BINK_NOINLINE void makect(int nc, int* ip, float* c, int cP)
{
    int j, nch;
    float delta;
    double v6, t;

    ip[1] = nc;
    if (nc > 1) {
        nch = nc >> 1;
        delta = (float)(atan2(1.0, 1.0) / (double)nch);
        v6 = cos((double)nch * (double)delta);
        c[cP + 0] = (float)v6;
        c[cP + nch] = (float)(0.5 * v6);
        if (nch > 1) {
            for (j = 1; j < nch; j++) {
                t = (double)j * (double)delta;
                c[cP + j] = (float)(cos(t) * 0.5);
                c[cP + nc - j] = (float)(sin(t) * 0.5);
            }
        }
    }
}
