// ============================================================================
// test_rdft.cpp — Tests for Ooura split-radix real DFT (bink_rdft.c)
//
// bink_rdft(n, isgn, a, ip, w):
//   isgn >= 0 : forward  (real -> packed spectral, a[1] = R[n/2])
//   isgn <  0 : inverse  (packed spectral -> real, unscaled by 1/2)
//   ip[0] = 0 on first call (tables built lazily)
//   ip length >= 2 + sqrt(n/2) + pad (use 48)
//   w  length >= n/2 + 1
// ============================================================================

#include <gtest/gtest.h>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>
#include "../include/bink_rdft.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

struct RdftBuf {
    std::vector<float> a;
    std::vector<int>   ip;
    std::vector<float> w;
    // ip must hold 2 + sqrt(n/2) + pad (Ooura bit-reverse table) — grows past
    // n=4096, so size it from n instead of a fixed 48.
    explicit RdftBuf(int n)
        : a(n, 0.f),
          ip(2 + (int)std::ceil(std::sqrt(n / 2.0)) + 8, 0),
          w(n / 2 + 8, 0.f) {}
    // bink_rdft's bit-reverse builder (Ooura bitrv2) caches its table state in
    // statics keyed by (n, ip pointer): if a freed ip chunk comes back at the
    // same address with the same n, the rebuild is skipped and a fresh zeroed
    // buffer gets a garbage permutation. Real Bink keeps ip alive for the whole
    // session, so pin every test buffer until process exit to mirror that.
    ~RdftBuf() {
        static std::vector<std::unique_ptr<std::vector<int>>> pinned;
        pinned.push_back(std::make_unique<std::vector<int>>(std::move(ip)));
    }
};

// Forward a real signal packed as a[0]=x[0], a[1]=x[1], ... then call
// bink_rdft(n, +1, ...). On return a is in Ooura packed spectral form.
void forward(int n, RdftBuf& b) { bink_rdft(n, 1, b.a.data(), b.ip.data(), b.w.data()); }
void inverse(int n, RdftBuf& b) { bink_rdft(n, -1, b.a.data(), b.ip.data(), b.w.data()); }

}  // namespace

// ---------------------------------------------------------------------------
// Basic shape / sanity
// ---------------------------------------------------------------------------

TEST(Rdft, BuildsTablesOnFirstCall) {
    RdftBuf b(64);
    EXPECT_EQ(b.ip[0], 0);  // not yet built
    forward(64, b);
    EXPECT_NE(b.ip[0], 0);  // now built
}

TEST(Rdft, ReuseTablesWithoutRebuild) {
    RdftBuf b(64);
    forward(64, b);
    int nw1 = b.ip[0];
    forward(64, b);
    EXPECT_EQ(b.ip[0], nw1);  // same table, no rebuild
}

TEST(Rdft, ResizeRebuildsTable) {
    // Fresh 64-pt: builds tables for n=64 (nw = 64>>2 = 16).
    RdftBuf b2(256);  // buffer sized for the largest n used below
    forward(64, b2);
    EXPECT_NE(b2.ip[0], 0);
    int nwSmall = b2.ip[0];
    // Grow: n=256 > (nwSmall << 2) => rebuild with nw = 256>>2 = 64.
    forward(256, b2);
    EXPECT_GT(b2.ip[0], nwSmall);
}

// Round-trip: forward then inverse.
// This Ooura rdft pair is NOT normalized to identity: forward is an unscaled
// DFT, inverse applies its 0.5 DC/Nyquist factors but has no 1/n, so
// inverse(forward(x)) == (n/2) * x.  (Measured: n=4->2x, n=8->4x,
// n=64 impulse->32x.  Only at n=4 does n/2 coincidentally equal 2.)
// The audio decode path uses the inverse alone, so this scaling is expected.
// ---------------------------------------------------------------------------

static float roundTripScale(int n) { return 0.5f * (float)n; }

TEST(Rdft, RoundTripConstantSignal) {
    for (int n : {4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096}) {
        RdftBuf b(n);
        for (int i = 0; i < n; i++) b.a[i] = 100.f;
        std::vector<float> orig(b.a);

        forward(n, b);
        inverse(n, b);

        float s = roundTripScale(n);
        for (int i = 0; i < n; i++) {
            float expect = s * orig[i];
            EXPECT_NEAR(b.a[i], expect, 0.01f * (1 + std::fabs(expect)))
                << "n=" << n << " i=" << i;
        }
    }
}

// Large power-of-two sizes: the recursive cftrec/cftmdl levels and the deep
// table builds only kick in past the sizes Bink audio itself produces
// (frameLen <= 4096), but the kernel must transform them exactly too.
TEST(Rdft, RoundTripLargePowerOfTwoSizes) {
    for (int n : {8192, 16384}) {
        RdftBuf b(n);
        for (int i = 0; i < n; i++) b.a[i] = 100.f;
        std::vector<float> orig(b.a);

        forward(n, b);
        inverse(n, b);

        float s = roundTripScale(n);
        for (int i = 0; i < n; i++) {
            float expect = s * orig[i];
            EXPECT_NEAR(b.a[i], expect, 0.01f * (1 + std::fabs(expect)))
                << "n=" << n << " i=" << i;
        }
    }
}

TEST(Rdft, RoundTripLinearSignal) {
    for (int n : {4, 8, 16, 32, 64, 128, 256, 512, 1024}) {
        RdftBuf b(n);
        for (int i = 0; i < n; i++) b.a[i] = (float)(i * 7 - 100);
        std::vector<float> orig(b.a);

        forward(n, b);
        inverse(n, b);

        float s = roundTripScale(n);
        for (int i = 0; i < n; i++) {
            float expect = s * orig[i];
            EXPECT_NEAR(b.a[i], expect, 0.01f * (1 + std::fabs(expect)))
                << "n=" << n << " i=" << i;
        }
    }
}

TEST(Rdft, RoundTripRandomSignal) {
    srand(42);
    for (int n : {4, 8, 16, 32, 64, 128, 256, 512}) {
        RdftBuf b(n);
        for (int i = 0; i < n; i++) b.a[i] = (float)(rand() % 2000 - 1000);
        std::vector<float> orig(b.a);

        forward(n, b);
        inverse(n, b);

        float s = roundTripScale(n);
        for (int i = 0; i < n; i++) {
            float expect = s * orig[i];
            EXPECT_NEAR(b.a[i], expect, 0.01f * (1 + std::fabs(expect)))
                << "n=" << n << " i=" << i;
        }
    }
}

TEST(Rdft, RoundTripImpulse) {
    int n = 64;
    RdftBuf b(n);
    b.a[0] = 1.f;  // impulse at t=0
    for (int i = 1; i < n; i++) b.a[i] = 0.f;

    forward(n, b);
    // Spectral of an impulse is flat: all bins real = 1 (a[0] = DC = 1)
    EXPECT_NEAR(b.a[0], 1.f, 1e-4f);

    inverse(n, b);
    EXPECT_NEAR(b.a[0], roundTripScale(n) * 1.f, 1e-3f);  // (n/2)*impulse
    for (int i = 1; i < n; i++) {
        EXPECT_NEAR(b.a[i], 0.f, 1e-3f) << "i=" << i;
    }
}

// ---------------------------------------------------------------------------
// Known-value tests
// ---------------------------------------------------------------------------

TEST(Rdft, DCOnlySignal) {
    int n = 16;
    RdftBuf b(n);
    for (int i = 0; i < n; i++) b.a[i] = 8.f;

    forward(n, b);
    // DC bin: R[0] = sum(x) = n * 8 = 128 (but Ooura forward may scale by
    // some factor — verify against math). Ooura forward rdft does NOT scale.
    // Actually Ooura forward: standard DFT without 1/N, so R[0] = sum = 128.
    EXPECT_NEAR(b.a[0], 128.f, 0.01f);
    // All AC bins should be ~0 for constant signal.
    for (int k = 1; k < n / 2; k++) {
        EXPECT_NEAR(b.a[2 * k], 0.f, 0.01f) << "R[" << k << "]";
        EXPECT_NEAR(b.a[2 * k + 1], 0.f, 0.01f) << "I[" << k << "]";
    }
}

TEST(Rdft, SingleFrequencyCosine) {
    int n = 64;
    RdftBuf b(n);
    // Pure cosine at frequency k=4 (bin 4):
    // x[t] = cos(2*pi*4*t/n)
    for (int t = 0; t < n; t++)
        b.a[t] = (float)std::cos(2.0 * M_PI * 4.0 * t / n);

    forward(n, b);
    // Energy concentrated at bin 4: R[4] = n/2, I[4] = 0
    EXPECT_NEAR(b.a[2 * 4], n / 2.f, 0.1f);      // R[4] = 32
    EXPECT_NEAR(b.a[2 * 4 + 1], 0.f, 0.1f);       // I[4]
    // R[0] ~ 0 (zero-mean cosine)
    EXPECT_NEAR(b.a[0], 0.f, 0.1f);
}

TEST(Rdft, SineGivesImaginaryPart) {
    int n = 64;
    RdftBuf b(n);
    // Pure sine at k=4: x[t] = sin(2*pi*4*t/n)
    for (int t = 0; t < n; t++)
        b.a[t] = (float)std::sin(2.0 * M_PI * 4.0 * t / n);

    forward(n, b);
    // This rdft's forward uses the e^{+i...} convention (conjugate of the
    // textbook DFT), so a positive sine lands at +n/2 in the imaginary bin.
    EXPECT_NEAR(b.a[2 * 4], 0.f, 0.1f);            // R[4]
    EXPECT_NEAR(b.a[2 * 4 + 1], n / 2.f, 0.1f);     // I[4] = +n/2
}

// ---------------------------------------------------------------------------
// Edge cases
// ---------------------------------------------------------------------------

TEST(Rdft, N4Minimum) {
    RdftBuf b(4);
    b.a[0] = 1; b.a[1] = 2; b.a[2] = 3; b.a[3] = 4;
    std::vector<float> orig(b.a);
    forward(4, b);
    inverse(4, b);
    for (int i = 0; i < 4; i++)
        EXPECT_NEAR(b.a[i], 2.f * orig[i], 0.01f);
}

TEST(Rdft, ZerosStayZeros) {
    RdftBuf b(64);
    // all zeros already
    forward(64, b);
    inverse(64, b);
    for (int i = 0; i < 64; i++)
        EXPECT_NEAR(b.a[i], 0.f, 1e-6f);
}

TEST(Rdft, NyquistOnly) {
    int n = 16;
    RdftBuf b(n);
    // x[t] = (-1)^t  (Nyquist frequency)
    for (int t = 0; t < n; t++)
        b.a[t] = (t & 1) ? -1.f : 1.f;

    forward(n, b);
    // Energy at Nyquist: a[1] = R[n/2] = n * 1 = 16 (alternating sum)
    EXPECT_NEAR(b.a[1], (float)n, 0.1f);
    // All other bins ~0
    EXPECT_NEAR(b.a[0], 0.f, 0.1f);
    for (int k = 1; k < n / 2; k++) {
        EXPECT_NEAR(b.a[2 * k], 0.f, 0.1f);
        EXPECT_NEAR(b.a[2 * k + 1], 0.f, 0.1f);
    }
}

TEST(Rdft, LargeRoundTrip4096) {
    int n = 4096;
    RdftBuf b(n);
    srand(1);
    for (int i = 0; i < n; i++)
        b.a[i] = (float)(rand() % 4000 - 2000);
    std::vector<float> orig(b.a);

    forward(n, b);
    inverse(n, b);

    float s = roundTripScale(n);  // 2048
    for (int i = 0; i < n; i++) {
        float expect = s * orig[i];
        EXPECT_NEAR(b.a[i], expect, 0.01f * (1 + std::fabs(expect)))
            << "i=" << i;
    }
}

TEST(Rdft, DoubleForwardIsNotIdempotent) {
    // Two forwards is not the same as one forward (just sanity that state
    // is being modified, not identity).
    int n = 16;
    RdftBuf b1(n), b2(n);
    srand(7);
    for (int i = 0; i < n; i++) {
        float v = (float)(rand() % 100);
        b1.a[i] = v;
        b2.a[i] = v;
    }
    forward(n, b1);
    forward(n, b2);
    forward(n, b2);  // second forward on b2

    // b1 and b2 should differ (two forwards != one forward)
    bool same = true;
    for (int i = 0; i < n; i++) {
        if (std::fabs(b1.a[i] - b2.a[i]) > 1e-3f) { same = false; break; }
    }
    EXPECT_FALSE(same);
}

TEST(Rdft, InverseOfForwardOnNyquist) {
    int n = 32;
    RdftBuf b(n);
    for (int t = 0; t < n; t++)
        b.a[t] = (t & 1) ? -5.f : 5.f;
    std::vector<float> orig(b.a);

    forward(n, b);
    inverse(n, b);
    float s = roundTripScale(n);
    for (int i = 0; i < n; i++)
        EXPECT_NEAR(b.a[i], s * orig[i], 0.01f * (1 + std::fabs(orig[i])));
}

TEST(Rdft, IsgnZeroBehavesLikeForward) {
    // isgn >= 0 takes the forward path (code: if (isgn >= 0))
    int n = 16;
    RdftBuf b1(n), b2(n);
    for (int i = 0; i < n; i++) {
        float v = (float)(i * 3 + 1);
        b1.a[i] = v;
        b2.a[i] = v;
    }
    bink_rdft(n, 1, b1.a.data(), b1.ip.data(), b1.w.data());
    bink_rdft(n, 0, b2.a.data(), b2.ip.data(), b2.w.data());  // isgn=0 -> forward
    for (int i = 0; i < n; i++)
        EXPECT_NEAR(b1.a[i], b2.a[i], 1e-5f) << "i=" << i;
}
