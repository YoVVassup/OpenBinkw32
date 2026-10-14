// ============================================================================
// test_bink_container.cpp — Tests for Bink container format parser
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../include/binkw32.h"

// ============================================================================
// Helper: Create a minimal valid .bik file
// ============================================================================

static void CreateMinimalBik(const char* path, u32 width, u32 height, u32 numFrames) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    // Marker: BIK + codec revision 'i' (0x69)
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    // BINKHDR (40 bytes)
    // fileSize = total file size - 8 (excludes marker + fileSize field)
    u32 fileSize = 40 + (numFrames + 1) * 4; // BINKHDR + frame index
    u32 largestFrame = 1024;
    u32 frameRate = 30;
    u32 frameRateDiv = 1;

    fwrite(&fileSize, 4, 1, f);         // Size
    fwrite(&numFrames, 4, 1, f);        // NumFrames
    fwrite(&largestFrame, 4, 1, f);     // LargestFrame
    fwrite(&numFrames, 4, 1, f);        // NumFrames2
    fwrite(&width, 4, 1, f);           // Width
    fwrite(&height, 4, 1, f);          // Height
    fwrite(&frameRate, 4, 1, f);       // FrameRate
    fwrite(&frameRateDiv, 4, 1, f);    // FrameRateDiv
    u32 flags = 0;
    fwrite(&flags, 4, 1, f);           // Flags
    u32 numTracks = 0;
    fwrite(&numTracks, 4, 1, f);       // NumTracks

    // Frame index table (numFrames + 1 entries)
    for (u32 i = 0; i <= numFrames; i++) {
        u32 offset = 0;
        fwrite(&offset, 4, 1, f);
    }

    fclose(f);
}

// ============================================================================
// Tests
// ============================================================================

TEST(BinkContainer, OpenValidBik) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_open.bik");
    CreateMinimalBik(path, 320, 240, 10);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);

    BINKSUMMARY summary;
    BinkGetSummary(bink, &summary);
    EXPECT_EQ(summary.Width, 320);
    EXPECT_EQ(summary.Height, 240);
    EXPECT_EQ(summary.TotalFrames, 10);
    EXPECT_EQ(summary.FrameRate, 30);
    EXPECT_EQ(summary.FrameRateDiv, 1);
    EXPECT_EQ(summary.FileFrameRate, 30);
    EXPECT_EQ(summary.FileFrameRateDiv, 1);

    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkContainer, OpenInvalidFile) {
    HBINK bink = BinkOpen("C:\\nonexistent\\file.bik", 0);
    EXPECT_EQ(bink, (HBINK)NULL);
}

TEST(BinkContainer, OpenNonBikFile) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_notbik.bik");

    FILE* f = fopen(path, "wb");
    u8 garbage[100] = {0};
    fwrite(garbage, 1, sizeof(garbage), f);
    fclose(f);

    HBINK bink = BinkOpen(path, 0);
    EXPECT_EQ(bink, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkContainer, CloseNull) {
    BinkClose(NULL); // Should not crash
}

TEST(BinkContainer, GetSummaryNull) {
    BINKSUMMARY summary;
    BinkGetSummary(NULL, &summary);
    // Should not crash
}

TEST(BinkContainer, DoFrameNull) {
    s32 result = BinkDoFrame(NULL);
    EXPECT_EQ(result, 0);
}

TEST(BinkContainer, CopyToBufferNull) {
    u8 buf[100];
    s32 result = BinkCopyToBuffer(NULL, buf, 100, 10, 0, 0, 10);
    EXPECT_EQ(result, 0);
}

TEST(BinkContainer, MultipleOpens) {
    char path1[MAX_PATH], path2[MAX_PATH];
    GetTempPathA(MAX_PATH, path1);
    strcpy_s(path2, path1);
    strcat_s(path1, "test_multi1.bik");
    strcat_s(path2, "test_multi2.bik");

    CreateMinimalBik(path1, 100, 100, 5);
    CreateMinimalBik(path2, 200, 200, 15);

    HBINK bink1 = BinkOpen(path1, 0);
    HBINK bink2 = BinkOpen(path2, 0);

    ASSERT_NE(bink1, (HBINK)NULL);
    ASSERT_NE(bink2, (HBINK)NULL);
    EXPECT_NE(bink1, bink2);

    BINKSUMMARY s1, s2;
    BinkGetSummary(bink1, &s1);
    BinkGetSummary(bink2, &s2);
    EXPECT_EQ(s1.Width, 100);
    EXPECT_EQ(s2.Width, 200);

    BinkClose(bink1);
    BinkClose(bink2);
    DeleteFileA(path1);
    DeleteFileA(path2);
}

// ============================================================================
// Helper: minimal .bik carrying exactly one audio track record
// ============================================================================

static void CreateBikWithTrack(const char* path, u32 width, u32 height,
                               u32 numFrames, u16 trackFlags) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 fileSize = 40 + 12 + (numFrames + 1) * 4;
    u32 largestFrame = 1024;
    u32 frameRate = 30, frameRateDiv = 1, flags = 0, numTracks = 1;

    fwrite(&fileSize, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&largestFrame, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&width, 4, 1, f);
    fwrite(&height, 4, 1, f);
    fwrite(&frameRate, 4, 1, f);
    fwrite(&frameRateDiv, 4, 1, f);
    fwrite(&flags, 4, 1, f);
    fwrite(&numTracks, 4, 1, f);

    // 12-byte track record: [0-3] max_decoded_size, [4-5] sample_rate,
    // [6-7] flags, [8-11] track_id. BinkContainer packs it into TrackSizes
    // as (sampleRate << 16 | flags), so bit 15 lands on TrackSizes & 0x8000.
    u32 maxDecoded = 69120, trackId = 0;
    u16 sampleRate = 22050;
    fwrite(&maxDecoded, 4, 1, f);
    fwrite(&sampleRate, 2, 1, f);
    fwrite(&trackFlags, 2, 1, f);
    fwrite(&trackId, 4, 1, f);

    for (u32 i = 0; i <= numFrames; i++) {
        u32 offset = 0;
        fwrite(&offset, 4, 1, f);
    }
    fclose(f);
}

// Non-null stand-in so g_soundOpenFunc becomes set: BinkSetSoundSystem only
// stores the pointer and BinkOpen only tests it for nullity.
static int s_dummySoundSystem = 0;

// ============================================================================
// Helper: minimal .bik carrying NumTracks>1 audio-track info. The block is
// COLUMN-major (3 arrays of NumTracks u32), the layout orig_x.dll and every
// real multi-track BIK we scanned (93 of them) use.
// ============================================================================

static void CreateBikWithTracks(const char* path, u32 width, u32 height,
                                u32 numFrames, u32 numTracks,
                                const u32* maxDecoded,
                                const u32* sampleRates,
                                const u16* trackFlags,
                                const u32* trackIds) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 fileSize = 40 + numTracks * 12 + (numFrames + 1) * 4;
    u32 largestFrame = 1024;
    u32 frameRate = 30, frameRateDiv = 1, flags = 0;

    fwrite(&fileSize, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&largestFrame, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&width, 4, 1, f);
    fwrite(&height, 4, 1, f);
    fwrite(&frameRate, 4, 1, f);
    fwrite(&frameRateDiv, 4, 1, f);
    fwrite(&flags, 4, 1, f);
    fwrite(&numTracks, 4, 1, f);

    // Column-major: maxDecodedSize[NT], then sampleRate|flags[NT], then id[NT].
    // Writing interleaved 12-byte records instead must NOT be parsed as tracks.
    for (u32 i = 0; i < numTracks; i++) fwrite(&maxDecoded[i], 4, 1, f);
    for (u32 i = 0; i < numTracks; i++) {
        u32 rateAndFlags = sampleRates[i] | ((u32)trackFlags[i] << 16);
        fwrite(&rateAndFlags, 4, 1, f);
    }
    for (u32 i = 0; i < numTracks; i++) fwrite(&trackIds[i], 4, 1, f);

    for (u32 i = 0; i <= numFrames; i++) {
        u32 offset = 0;
        fwrite(&offset, 4, 1, f);
    }
    fclose(f);
}

// ============================================================================
// Regression: track info for NumTracks>1 is column-major. The old reader
// consumed interleaved 12-byte records, which produced garbage TrackIDs and
// TrackSizes for every multi-track file (93 of 93 in our corpus) while
// staying correct for NumTracks==1, where both layouts coincide.
// ============================================================================

TEST(BinkContainer, MultiTrackInfoIsColumnMajor) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_multitrack.bik");

    const u32 maxDecoded[3] = {69120, 3428, 3428};
    const u32 rates[3] = {22050, 44100, 6200};
    // 0x1000 = DCT, 0x2000 = stereo; none of them set the 0x8000 open gate.
    const u16 flags[3] = {0x1000, 0x3000, 0x1000};
    const u32 ids[3] = {0, 1, 2};
    CreateBikWithTracks(path, 320, 240, 5, 3, maxDecoded, rates, flags, ids);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(b->NumTracks, 3u);
    for (u32 i = 0; i < 3; i++) {
        EXPECT_EQ(b->TrackMaxSizes[i], maxDecoded[i]) << "max " << i;
        EXPECT_EQ(b->TrackIDs[i], ids[i]) << "id " << i;
        EXPECT_EQ(b->TrackSizes[i], (rates[i] << 16) | flags[i]) << "packed " << i;
        EXPECT_EQ(b->TrackSizes[i] >> 16, rates[i]) << "rate " << i;
        EXPECT_EQ(b->TrackSizes[i] & 0xFFFF, (u32)flags[i]) << "flags " << i;
        EXPECT_EQ(b->TrackSizes[i] & 0x8000, 0u) << "gate clear " << i;
    }
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Regression: playingtracks (+560) must be 1 only when a track carries the
// 0x8000 BinkOpenTrack gate bit, and playingtrack (+492) must then be that
// track's index (-1 otherwise). Before the fix both keys were derived from
// "NumTracks > 0", which made bungie.bik report ptracks=1 and consequently
// run 137 spurious frame skips.
// ============================================================================

TEST(BinkContainer, PlayingTracksNeedsTrackGateBit) {
    BinkSetSoundSystem((void*)&s_dummySoundSystem, 0);

    char gated[MAX_PATH], plain[MAX_PATH];
    GetTempPathA(MAX_PATH, gated);
    strcpy_s(plain, gated);
    strcat_s(gated, "test_track_gated.bik");
    strcat_s(plain, "test_track_plain.bik");

    CreateBikWithTrack(gated, 64, 64, 1, 0x8000);
    CreateBikWithTrack(plain, 64, 64, 1, 0x2000);   // stereo, gate clear

    HBINK b = BinkOpen(gated, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((u32*)b)[560 / 4], 1u)   << "gated track must set playingtracks";
    EXPECT_EQ(((s32*)b)[492 / 4], 0)    << "playingtrack must be the gated index";
    BinkClose(b);

    b = BinkOpen(plain, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((u32*)b)[560 / 4], 0u)   << "gate clear => no playingtracks";
    EXPECT_EQ(((s32*)b)[492 / 4], -1)   << "no gated track => playingtrack -1";
    BinkClose(b);

    DeleteFileA(gated);
    DeleteFileA(plain);
}
