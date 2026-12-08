// test_audio_golden.cpp — Golden PCM comparison tests.
//
// Decodes committed fixtures via audio_walk and compares the interleaved
// s16le output byte-for-byte against the committed golden PCM files.
// Runs without the proprietary DLL, so it works in CI.

#include <gtest/gtest.h>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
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

namespace {

std::string Fixture(const char* name) {
    return std::string(BINK_TEST_FIXTURE_DIR) + "/" + name;
}

std::string Golden(const char* name) {
    return std::string(BINK_TEST_GOLDEN_DIR) + "/" + name;
}

struct CollectCtx {
    std::vector<s16> pcm;
    int channels[8] = {1,1,1,1,1,1,1,1};
};

void collect_ready(void* user, const AUDIO_WALK_RESULT* res) {
    CollectCtx* ctx = (CollectCtx*)user;
    if (res) {
        for (int t = 0; t < res->numTracks && t < 8; t++)
            ctx->channels[t] = res->track[t].channels > 0 ? res->track[t].channels : 1;
    }
}

void collect_pcm(void* user, int track, int samples, const s16* pcm) {
    CollectCtx* ctx = (CollectCtx*)user;
    int ch = (track >= 0 && track < 8) ? ctx->channels[track] : 1;
    if (ch < 1) ch = 1;
    ctx->pcm.insert(ctx->pcm.end(), pcm, pcm + (size_t)samples * ch);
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
    int rc = audio_walk(fixture.c_str(), 0, -1, collect_ready, collect_pcm, &ctx, &res);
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
    CompareGolden(Fixture("bik_gray_flag.bik"), Golden("bik_gray_flag_track0.pcm"));
}

TEST(AudioGolden, DctDc) {
    CompareGolden(Fixture("bik_dct_dc.bik"), Golden("bik_dct_dc_track0.pcm"));
}

TEST(AudioGolden, RdftDc) {
    CompareGolden(Fixture("bik_rdft_dc.bik"), Golden("bik_rdft_dc_track0.pcm"));
}
