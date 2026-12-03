#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <string>

#include "audio_walk.h"

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR "tests/fixtures"
#endif

namespace {
std::string Fixture(const char* name) {
    return std::string(BINK_TEST_FIXTURE_DIR) + "/" + name;
}
} // namespace

TEST(AudioWalk, ValidFixtureDecodes) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_dct_dc.bik").c_str(), 0, -1, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 0);
    EXPECT_GT(res.samples, 0u);
    EXPECT_EQ(res.numTracks, 1);
}

TEST(AudioWalk, TruncatedReturnsFailure) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_malformed_truncated.bik").c_str(), 0, -1, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 1);
}

TEST(AudioWalk, ZeroFramesReturnsFailure) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_malformed_zero_frames.bik").c_str(), 0, -1, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 1);
}

TEST(AudioWalk, BadTrackCountReturnsFailure) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_malformed_huge_tracks.bik").c_str(), 0, -1, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 1);
}

TEST(AudioWalk, OversizedLargestFrameDoesNotCrash) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_malformed_huge_largest.bik").c_str(), 0, -1, NULL, NULL, NULL, &res);
    // Either outcome is acceptable; the point is no crash/UB.
    EXPECT_TRUE(rc == 0 || rc == 1);
}

TEST(AudioWalk, UnknownTrackReturnsTwo) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_dct_dc.bik").c_str(), 0, 99, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 2);
}

TEST(AudioWalk, MaxFramesLimitsWalk) {
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(Fixture("bik_dct_dc.bik").c_str(), 1, -1, NULL, NULL, NULL, &res);
    EXPECT_EQ(rc, 0);
    EXPECT_LE(res.framesWalked, 1u);
}