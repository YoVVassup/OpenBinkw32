// test_audio_golden.cpp — Golden audio comparison tests.
//
// Two kinds of pin:
//  1. Small synthetic fixtures: the interleaved s16le output is compared
//     byte-for-byte with a committed golden PCM file (tests/golden/*.pcm).
//  2. Real content (third-party/*.bik): the decoded PCM is too big to commit
//     (~21 MB for ra2mdre00), so its FNV-1a digest, sample count and stream
//     parameters are pinned instead. A digest covers every sample, so it is
//     still a bit-exact check — no tolerance window.
// Runs without the proprietary DLL, so it works in CI.

#include <gtest/gtest.h>
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "audio_walk.h"

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR "tests/fixtures"
#endif
#ifndef BINK_TEST_GOLDEN_DIR
#define BINK_TEST_GOLDEN_DIR "tests/golden"
#endif
#ifndef BINK_TEST_THIRD_PARTY_DIR
#define BINK_TEST_THIRD_PARTY_DIR "third-party"
#endif

namespace {

std::string Fixture(const char* name) {
    return std::string(BINK_TEST_FIXTURE_DIR) + "/" + name;
}

std::string Golden(const char* name) {
    return std::string(BINK_TEST_GOLDEN_DIR) + "/" + name;
}

std::string ThirdParty(const char* name) {
    return std::string(BINK_TEST_THIRD_PARTY_DIR) + "/" + name;
}

struct CollectCtx {
    std::vector<s16> pcm;
};

// FNV-1a of one track's interleaved s16le bytes. The hash itself is
// audio_walk_fnv1a() so audio_correctness and this test share one definition.
struct DigestCtx {
    unsigned crc = 2166136261u;
    unsigned long long samples = 0;
    int channels = 1;
    int track = 0;
};

void digest_ready(void* user, const AUDIO_WALK_RESULT* res) {
    DigestCtx* ctx = (DigestCtx*)user;
    if (res && ctx->track < res->numTracks &&
        res->track[ctx->track].channels > 0)
        ctx->channels = res->track[ctx->track].channels;
}

void digest_pcm(void* user, int track, int samples, const s16* pcm) {
    DigestCtx* ctx = (DigestCtx*)user;
    if (track != ctx->track) return;
    size_t bytes = (size_t)samples * (size_t)ctx->channels * sizeof(s16);
    ctx->crc = audio_walk_fnv1a(ctx->crc, pcm, bytes);
    ctx->samples += (unsigned long long)samples;
}

void collect_pcm(void* user, int track, int samples, const s16* pcm) {
    (void)track;
    CollectCtx* ctx = (CollectCtx*)user;
    ctx->pcm.insert(ctx->pcm.end(), pcm, pcm + samples);
}

} // namespace

static bool ReadFileBytes(const std::string& path, std::vector<unsigned char>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    size_t size = (size_t)f.tellg();
    f.seekg(0);
    out.resize(size);
    f.read(reinterpret_cast<char*>(out.data()), size);
    return (size_t)f.gcount() == size;
}

static void CompareGolden(const std::string& fixture, const std::string& goldenFile) {
    CollectCtx ctx;
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(fixture.c_str(), 0, -1, nullptr, collect_pcm, &ctx, &res);
    ASSERT_EQ(rc, 0) << "audio_walk failed for " << fixture;

    std::vector<unsigned char> golden;
    ASSERT_TRUE(ReadFileBytes(goldenFile, golden))
        << "Cannot read golden file: " << goldenFile;

    size_t goldenSamples = golden.size() / sizeof(s16);
    ASSERT_EQ(ctx.pcm.size(), goldenSamples)
        << "Sample count mismatch: decoded=" << ctx.pcm.size()
        << " golden=" << goldenSamples;

    for (size_t i = 0; i < ctx.pcm.size(); i++) {
        s16 g = (s16)(golden[i * 2] | (golden[i * 2 + 1] << 8));
        if (ctx.pcm[i] != g) {
            FAIL() << "First mismatch at sample " << i
                   << ": decoded=" << ctx.pcm[i] << " golden=" << g;
            break;
        }
    }
}

TEST(AudioGolden, GrayFlag) {
    std::ifstream probe(Fixture("bik_gray_flag.bik"), std::ios::binary);
    if (!probe) GTEST_SKIP() << "fixture missing: " << Fixture("bik_gray_flag.bik");
    CompareGolden(Fixture("bik_gray_flag.bik"), Golden("bik_gray_flag_track0.pcm"));
}

TEST(AudioGolden, DctDc) {
    CompareGolden(Fixture("bik_dct_dc.bik"), Golden("bik_dct_dc_track0.pcm"));
}

TEST(AudioGolden, RdftDc) {
    CompareGolden(Fixture("bik_rdft_dc.bik"), Golden("bik_rdft_dc_track0.pcm"));
}

// ---------------------------------------------------------------------------
// Real-content digests.
//
// Captured with `audio_correctness --internal third-party/<file>` (the full
// packet walk, including the overlap-add tail) and verified against the
// original 1.0q DLL with `audio_diff`, which walks the public API path:
//   ra2mdre00.bik: 1 track, 3579 frames, 10522260 samples - bit-exact OK
//   s04yr-0.bik:   1 track,  252 frames,  740880 samples - bit-exact OK
// The digest below covers the extra tail samples the API path caps off, so it
// is a strict superset of what audio_diff compared.
//
// A mismatch means the decoder drifted from the reference. Do not edit a
// pinned number to make the test green.
// ---------------------------------------------------------------------------

struct RealGolden {
    const char* file;
    int track;
    int rate;
    int channels;
    int dct;
    unsigned long long samples;
    unsigned crc;
};

static void CheckRealGolden(const RealGolden& g) {
    std::string path = ThirdParty(g.file);
    FILE* probe = fopen(path.c_str(), "rb");
    if (!probe) GTEST_SKIP() << "fixture missing at " << path;
    fclose(probe);

    DigestCtx ctx;
    ctx.track = g.track;
    AUDIO_WALK_RESULT res;
    memset(&res, 0, sizeof(res));
    int rc = audio_walk(path.c_str(), 0, g.track, digest_ready, digest_pcm,
                        &ctx, &res);
    ASSERT_EQ(rc, 0) << "audio_walk failed for " << path;
    ASSERT_GT(res.numTracks, g.track) << "track " << g.track << " not in " << path;

    EXPECT_EQ(res.track[g.track].rate, g.rate) << "sample rate changed";
    EXPECT_EQ(res.track[g.track].channels, g.channels) << "channel count changed";
    EXPECT_EQ(res.track[g.track].dct, g.dct) << "transform kind changed";
    EXPECT_EQ(ctx.samples, g.samples) << "decoded sample count changed";
    EXPECT_EQ(ctx.crc, g.crc)
        << "PCM digest changed: got " << std::hex << ctx.crc
        << ", expected " << g.crc << " (decoder drifted from the reference)";
}

TEST(AudioGoldenRealContent, Ra2mdre00Track0) {
    static const RealGolden g = {
        "ra2mdre00.bik", 0, 22050, 2, 0, 5261760ULL, 0xB9677C24u
    };
    CheckRealGolden(g);
}

TEST(AudioGoldenRealContent, S04yrTrack0) {
    static const RealGolden g = {
        "s04yr-0.bik", 0, 22050, 2, 0, 370560ULL, 0xB64A6EC0u
    };
    CheckRealGolden(g);
}