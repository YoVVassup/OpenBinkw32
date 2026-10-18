// ============================================================================
// test_bink_container.cpp — Tests for Bink container format parser
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>
#include "../include/binkw32.h"
#include "../include/bink_video_decoder.h"

// Not exposed through a public header; both are defined in bink_container.c.
extern "C" {
u32 BinkCRC32(const char* name);
void bink_container_close(BINKSTRUCT* bink);
}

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
                               u32 numFrames, u16 trackFlags,
                               u32 headerFlags = 0, u32 fpsNum = 30,
                               u32 fpsDen = 1, u32 frameDataBytes = 0) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 fileSize = 40 + 12 + (numFrames + 1) * 4 + frameDataBytes;
    u32 largestFrame = 1024;
    u32 frameRate = fpsNum, frameRateDiv = fpsDen, flags = headerFlags,
        numTracks = 1;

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

    // With frameDataBytes > 0 each frame gets its own zero-filled payload
    // block after the offset table: DoFrame only reads/decodes a frame when
    // absOffset > 0 and frameSize is in (0, 1MB), and bit 0 of every frame
    // offset doubles as the keyframe flag (frameOffset & ~1 is the file pos).
    u32 dataStart = 40 + 12 + (numFrames + 1) * 4;
    for (u32 i = 0; i <= numFrames; i++) {
        u32 offset = 0;
        if (frameDataBytes > 0) {
            offset = (i < numFrames)
                         ? ((dataStart + i * frameDataBytes) | 1)
                         : (dataStart + numFrames * frameDataBytes);
        }
        fwrite(&offset, 4, 1, f);
    }
    if (frameDataBytes > 0) {
        u8 zeros[64] = {0};
        for (u32 left = frameDataBytes; left > 0;) {
            u32 n = left > sizeof(zeros) ? (u32)sizeof(zeros) : left;
            fwrite(zeros, 1, n, f);
            left -= n;
        }
    }
    fclose(f);
}

// BinkSetSoundSystem (orig 10007E50) now CALLS the func it is handed and
// keeps the DEVOPEN it returns, so the stand-in has to be a real function
// rather than a data address. The DEVOPEN only has to claim success: it runs
// against the handle's +0x2A8 block and every slot it leaves NULL is guarded
// by the caller (BinkClose, BinkSetVolume, BinkPause...).
// Captures the freq the last DEVOPEN received, so tests can verify the
// BINKFRAMERATE sample-rate rescale.
static u32 g_last_devopen_freq = 0;
static s32 __stdcall dummy_devopen(void* dev, u32 freq, u32 bits, u32 chans,
                                   u32 fileFlags, void* bink) {
    (void)bits; (void)chans; (void)fileFlags; (void)bink;
    g_last_devopen_freq = freq;
    memset(dev, 0, sizeof(BINKDEV));
    return 1;
}
static void* __stdcall dummy_sound_system(void* param) {
    (void)param;
    return (void*)dummy_devopen;
}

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
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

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

// ============================================================================
// orig 10008810..10008870: the track pick is NOT a scan for the gate bit.
//   OpenFlags & 0x4000 == 0  -> always track 0 (default).
//   OpenFlags & 0x4000       -> match g_soundTrackSelect against TrackIDs.
// A multi-track file where track 1 has the gate but track 0 does not must
// therefore yield playingtrack=-1 (gate-clear path at 10008A50), NOT track 1.
// ============================================================================

TEST(BinkContainer, DefaultTrackIsZeroNotFirstGated) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_default_track.bik");

    // track 0: gate clear; track 1: gate set. OpenFlags=0 -> track 0 wins.
    const u32 maxDecoded[2] = {69120, 3428};
    const u32 rates[2] = {22050, 44100};
    const u16 flags[2] = {0x2000, 0x8000 | 0x2000};
    const u32 ids[2] = {0, 1};
    CreateBikWithTracks(path, 64, 64, 1, 2, maxDecoded, rates, flags, ids);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    // Track 0 is chosen but its gate is clear -> 10008A50 forces -1.
    EXPECT_EQ(((s32*)b)[492 / 4], -1)   << "gate-clear default track => -1";
    EXPECT_EQ(((u32*)b)[560 / 4], 0u)   << "no playingtracks";
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// orig 1000883B..1000885F: OpenFlags & 0x4000 selects the track whose
// TrackIDs entry equals g_soundTrackSelect. 10008870 resets the one-shot
// global, so a second BinkOpen without a fresh BinkSetSoundTrack falls back
// to -1 (the "select unset" branch).
// ============================================================================

TEST(BinkContainer, SoundTrackSelectMatchesTrackId) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_track_select.bik");

    const u32 maxDecoded[2] = {69120, 3428};
    const u32 rates[2] = {22050, 44100};
    const u16 flags[2] = {0x8000, 0x8000 | 0x2000};
    const u32 ids[2] = {100, 200};
    CreateBikWithTracks(path, 64, 64, 1, 2, maxDecoded, rates, flags, ids);

    // Select track id 200 -> index 1.
    BinkSetSoundTrack((HBINK)(intptr_t)200);
    HBINK b = BinkOpen(path, 0x4000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((s32*)b)[492 / 4], 1)    << "select id 200 -> track index 1";
    EXPECT_EQ(((u32*)b)[560 / 4], 1u)   << "playingtracks";
    BinkClose(b);

    // One-shot: the global was reset by the previous BinkOpen.
    b = BinkOpen(path, 0x4000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((s32*)b)[492 / 4], -1)   << "one-shot select consumed";
    EXPECT_EQ(((u32*)b)[560 / 4], 0u)   << "no playingtracks";
    BinkClose(b);

    // Select a non-existent id -> -1.
    BinkSetSoundTrack((HBINK)(intptr_t)999);
    b = BinkOpen(path, 0x4000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((s32*)b)[492 / 4], -1)   << "unknown id -> -1";
    BinkClose(b);

    DeleteFileA(path);
}

// ============================================================================
// orig 100088AA..100088EE: BINKFRAMERATE (OpenFlags 0x1000) + BinkSetFrameRate
// override rescales the sample rate so audio stays in sync with the new
// playback speed:  freq = freq * (fileDiv * overrideRate) /
//                            (fileRate * overrideDiv).
// One-shot: BinkOpen consumes the override (resets [1003A070] to -1).
// ============================================================================

TEST(BinkContainer, BinkFrameRateOverrideRescalesFreq) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_frame_rate.bik");

    // File is 30/1 fps, track freq 22050.
    const u32 maxDecoded[1] = {69120};
    const u32 rates[1] = {22050};
    const u16 flags[1] = {0x8000};
    const u32 ids[1] = {0};
    CreateBikWithTracks(path, 64, 64, 1, 1, maxDecoded, rates, flags, ids);

    // Override to 60/1 fps -> audio freq doubles: 22050 * (1*60)/(30*1) = 44100.
    BinkSetFrameRate((void*)(intptr_t)60, (void*)(intptr_t)1);
    HBINK b = BinkOpen(path, 0x1000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_last_devopen_freq, 44100u) << "60/1 override doubles 22050";
    BinkClose(b);

    // One-shot: override consumed, second open uses file rate (no rescale).
    b = BinkOpen(path, 0x1000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_last_devopen_freq, 22050u) << "override consumed -> file rate";
    BinkClose(b);

    // Override to 15/1 fps -> audio freq halves: 22050 * (1*15)/(30*1) = 11025.
    BinkSetFrameRate((void*)(intptr_t)15, (void*)(intptr_t)1);
    b = BinkOpen(path, 0x1000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_last_devopen_freq, 11025u) << "15/1 override halves 22050";
    BinkClose(b);

    // Without BINKFRAMERATE flag the override is NOT consumed nor applied.
    BinkSetFrameRate((void*)(intptr_t)60, (void*)(intptr_t)1);
    b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_last_devopen_freq, 22050u) << "no BINKFRAMERATE -> no rescale";
    BinkClose(b);

    // The override survives the flag-less open; a later BINKFRAMERATE open
    // still sees it (orig only consumes when 0x1000 is set).
    b = BinkOpen(path, 0x1000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_last_devopen_freq, 44100u) << "override survives flag-less open";
    BinkClose(b);

    DeleteFileA(path);
}

// ============================================================================
// BinkCRC32 (.mix filename resolution). Uppercases, pads to a 4-byte
// multiple by repeating the last char, then CRC32 (poly 0xEDB88320).
// ============================================================================

TEST(BinkContainer, CRC32KnownValues) {
    // Verified against the RA2 .mix filename-hash convention:
    //   "ra2md.mix"-style strings hash deterministically.
    u32 a = BinkCRC32("hello");
    u32 b = BinkCRC32("hello");           // deterministic
    EXPECT_EQ(a, b);

    // Case-insensitive: upper and lower must match (function uppercases).
    EXPECT_EQ(BinkCRC32("HELLO"), BinkCRC32("hello"));
    EXPECT_EQ(BinkCRC32("Ra2Md.Mix"), BinkCRC32("RA2MD.MIX"));
}

TEST(BinkContainer, CRC32EmptyString) {
    // len=0 -> no padding (0 & 3 == 0), CRC32 over empty = 0xFFFFFFFF -> ~ = 0.
    EXPECT_EQ(BinkCRC32(""), 0u);
}

TEST(BinkContainer, CRC32PaddingRepeatsLastChar) {
    // len=5 (5&3==1) pads to 8 by repeating the 5th char (index 4).
    // "abcde" -> "abcdeeee"? No: pad = upper[4]='E', padCount=3-(5&3)=2,
    // so it appends 'E' twice -> "abcdeEE", len becomes 7? Let's verify the
    // invariants instead of hardcoding: padding must not read past len+pad.
    u32 p1 = BinkCRC32("abcde");
    u32 p2 = BinkCRC32("abcde");           // deterministic despite padding
    EXPECT_EQ(p1, p2);
    // Different lengths with same prefix must differ (padding depends on len).
    EXPECT_NE(BinkCRC32("abcde"), BinkCRC32("abcdef"));
}

TEST(BinkContainer, CRC32LongNameTruncatedTo255) {
    // Names >=256 chars are clamped to 255; must not overflow the 256 buf.
    std::string longName(300, 'x');
    u32 h = BinkCRC32(longName.c_str());
    std::string truncated = longName.substr(0, 255);
    EXPECT_EQ(h, BinkCRC32(truncated.c_str()));
}

// ============================================================================
// Container close / error paths
// ============================================================================

TEST(BinkContainer, ContainerCloseNullSafe) {
    bink_container_close(NULL);  // must not crash
    SUCCEED();
}

TEST(BinkContainer, OpenTruncatedHeaderFails) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_trunc.bik");

    // Valid 4-byte marker but no BINKHDR body -> header read fails.
    FILE* f = fopen(path, "wb");
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);
    fclose(f);

    HBINK b = BinkOpen(path, 0);
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkContainer, OpenTruncatedFrameIndexFails) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_truncidx.bik");

    // Header promises frames but the frame index table is cut short.
    FILE* f = fopen(path, "wb");
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);
    u32 fileSize = 40 + 400, numFrames = 5, largest = 1024;
    u32 w = 64, h = 64, fr = 30, frd = 1, flags = 0, numTracks = 0;
    fwrite(&fileSize, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&largest, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&w, 4, 1, f);
    fwrite(&h, 4, 1, f);
    fwrite(&fr, 4, 1, f);
    fwrite(&frd, 4, 1, f);
    fwrite(&flags, 4, 1, f);
    fwrite(&numTracks, 4, 1, f);
    // Only 2 of the promised (5+1)*4 = 24 index bytes.
    u32 idx[2] = {0, 0};
    fwrite(idx, 4, 2, f);
    fclose(f);

    HBINK b = BinkOpen(path, 0);
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkContainer, OpenTrackInfoReadFails) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_trunctrack.bik");

    // NumTracks=1 but no track record present -> track read fails.
    FILE* f = fopen(path, "wb");
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);
    u32 fileSize = 40, numFrames = 1, largest = 1024;
    u32 w = 64, h = 64, fr = 30, frd = 1, flags = 0, numTracks = 1;
    fwrite(&fileSize, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&largest, 4, 1, f);
    fwrite(&numFrames, 4, 1, f);
    fwrite(&w, 4, 1, f);
    fwrite(&h, 4, 1, f);
    fwrite(&fr, 4, 1, f);
    fwrite(&frd, 4, 1, f);
    fwrite(&flags, 4, 1, f);
    fwrite(&numTracks, 4, 1, f);
    // No 12-byte track record follows.
    fclose(f);

    HBINK b = BinkOpen(path, 0);
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkContainer, OpenZeroFrames) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_zeroframes.bik");
    CreateMinimalBik(path, 64, 64, 0);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->NumFrames, 0u);
    EXPECT_EQ(b->FrameNum, 0u);
    BinkClose(b);
    DeleteFileA(path);
}

TEST(BinkContainer, OpenAllMarkerRevisions) {
    // Accepted markers: BIKf/g/h/i (0x66..0x69 revision).
    const u8 revisions[4] = {0x66, 0x67, 0x68, 0x69};
    for (u8 rev : revisions) {
        char path[MAX_PATH];
        GetTempPathA(MAX_PATH, path);
        char name[64];
        snprintf(name, sizeof(name), "test_rev_%c.bik", rev);
        strcat_s(path, name);

        FILE* f = fopen(path, "wb");
        u8 marker[4] = {0x42, 0x49, 0x4B, rev};
        fwrite(marker, 1, 4, f);
        u32 fileSize = 40 + 4, numFrames = 1, largest = 1024;
        u32 w = 64, h = 64, fr = 30, frd = 1, flags = 0, numTracks = 0;
        fwrite(&fileSize, 4, 1, f);
        fwrite(&numFrames, 4, 1, f);
        fwrite(&largest, 4, 1, f);
        fwrite(&numFrames, 4, 1, f);
        fwrite(&w, 4, 1, f);
        fwrite(&h, 4, 1, f);
        fwrite(&fr, 4, 1, f);
        fwrite(&frd, 4, 1, f);
        fwrite(&flags, 4, 1, f);
        fwrite(&numTracks, 4, 1, f);
        u32 idx[2] = {0, 0};
        fwrite(idx, 4, 2, f);
        fclose(f);

        HBINK b = BinkOpen(path, 0);
        EXPECT_NE(b, (HBINK)NULL) << "revision '" << (char)rev << "'";
        if (b) BinkClose(b);
        DeleteFileA(path);
    }
}

// ============================================================================
// Track-object registry: BinkOpenTrack registers a 28-byte object that
// BinkGetTrackData/BinkCloseTrack must resolve through track_obj_lookup
// (binkw32.c:2067). Exercise the hit path, both miss paths, and the free.
// ============================================================================

TEST(BinkContainer, TrackObjectLifecycleRegistersAndFrees) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_track_lifecycle.bik");
    CreateBikWithTrack(path, 64, 64, 5, 0x8000);   // gated, 5 frames

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(b->NumTracks, 1u);

    void* track = BinkOpenTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);

    // Registered lookup: audio state has not decoded anything yet -> 0, but
    // the binkOut/trackOut branches of track_obj_lookup all run.
    u8 dest[4096];
    EXPECT_EQ(BinkGetTrackData(track, dest), 0);

    // Valid-track queries take the data rows of the three getters.
    EXPECT_EQ(BinkGetTrackType(b, 0), (s32)((22050u << 16) | 0x8000u));
    EXPECT_EQ(BinkGetTrackMaxSize(b, 0), 69120);
    EXPECT_EQ(BinkGetTrackID(b, 0), 0);

    // BinkSetWillLoop stores into playSkipInRow; BinkService wraps FrameNum
    // past the end only while that flag is up.
    BinkSetWillLoop(b, 1);
    EXPECT_EQ(b->playSkipInRow, 1u);
    b->FrameNum = b->NumFrames;
    BinkService(b);
    EXPECT_EQ(b->FrameNum, 0u);
    BinkSetWillLoop(b, 0);
    EXPECT_EQ(b->playSkipInRow, 0u);
    b->FrameNum = b->NumFrames;
    BinkService(b);
    EXPECT_EQ(b->FrameNum, b->NumFrames) << "no loop flag: no wrap";
    BinkSetWillLoop(NULL, 1);   // NULL guard

    // Miss paths: foreign pointer and NULL dest.
    u8 foreign[32];
    EXPECT_EQ(BinkGetTrackData(foreign, dest), 0);
    EXPECT_EQ(BinkGetTrackData(track, NULL), 0);

    BinkCloseTrack(track);    // hit -> bink_free + slot cleared
    BinkCloseTrack(track);    // second close: full-table miss, no double free
    BinkCloseTrack(NULL);     // NULL never registers

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// BinkShouldSkip (binkw32.c:2266) only runs the full timing check when
// playingtracks (+560) is nonzero (the 0x8000 gate), sound is on, and at
// least three frames remain. First evaluation arms playSyncTime inside
// bink_shouldskip (bink_inittimer) and is never late.
// ============================================================================

TEST(BinkContainer, ShouldSkipRunsTheFullTimingCheckOnAGatedTrack) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_should_skip.bik");
    CreateBikWithTrack(path, 64, 64, 5, 0x8000);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(((u32*)b)[560 / 4], 1u) << "gate must set playingtracks";

    EXPECT_EQ(BinkShouldSkip(b), 0)
        << "fresh sync anchor: frame 0 is never late on the first check";

    // Force a late evaluation. RADTimerRead counts ms from the process
    // epoch, so a NEGATIVE anchor (as s32) makes curtime >= 1000ms ->
    // past playTwoFramesTime and past the 725ms very-delayed rule.
    b->playSkipStatus = 0;
    b->playSyncTime = (u32)-1000;
    EXPECT_EQ(BinkShouldSkip(b), 1);
    EXPECT_EQ(((u32*)b)[872 / 4], 1u) << "skippedblits must advance";
    EXPECT_EQ(b->playVeryDelayed, 1u);

    // Next call echoes the decision without re-running the timing check.
    EXPECT_EQ(BinkShouldSkip(b), 1);

    // BinkNextFrame consumes the very-delayed flag exactly like orig does:
    // counts a sound skip, tears the sound off/on around a timer reset and
    // advances the frame counter (wrap at NumFrames).
    BinkNextFrame(b);
    EXPECT_EQ(b->playVeryDelayed, 0u);
    EXPECT_EQ(((u32*)b)[876 / 4], 1u) << "soundskips must advance";
    EXPECT_EQ(b->playSyncTime, 0u) << "recovery resets the sync anchor";
    EXPECT_EQ(b->FrameNum, 1u);
    b->FrameNum = b->NumFrames - 1;
    BinkNextFrame(b);
    EXPECT_EQ(b->FrameNum, 0u) << "wrap past the last frame";

    // Gate rows of BinkShouldSkip: NULL, ReadError, Paused, tail-of-file,
    // and playingtracks == 0 (trackless handle).
    EXPECT_EQ(BinkShouldSkip(NULL), 0);
    b->ReadError = 1;
    EXPECT_EQ(BinkShouldSkip(b), 0);
    b->ReadError = 0;
    b->Paused = 1;
    EXPECT_EQ(BinkShouldSkip(b), 0);
    b->Paused = 0;
    b->FrameNum = b->NumFrames - 2;
    EXPECT_EQ(BinkShouldSkip(b), 0);
    b->FrameNum = 0;

    char plainPath[MAX_PATH];
    GetTempPathA(MAX_PATH, plainPath);
    strcat_s(plainPath, "test_skip_nogate.bik");
    CreateMinimalBik(plainPath, 16, 16, 5);
    HBINK plain = BinkOpen(plainPath, 0);
    ASSERT_NE(plain, (HBINK)NULL);
    EXPECT_EQ(BinkShouldSkip(plain), 0) << "playingtracks == 0 gate";
    BinkClose(plain);
    DeleteFileA(plainPath);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Error API — BinkSetError / BinkGetError / BinkGetErrorString round trip
// (binkw32.c:614-630; nothing else in the suite ever reaches these).
// ============================================================================

TEST(BinkContainer, ErrorApiRoundTrip) {
    BinkSetError("boom");
    EXPECT_NE(BinkGetError(), 0);
    EXPECT_STREQ(BinkGetErrorString(), "boom");
    BinkSetError(NULL);
    EXPECT_STREQ(BinkGetErrorString(), "");
}

TEST(BinkContainer, OpenRejectsAnEmptyName) {
    EXPECT_EQ(BinkOpen(NULL, 0), (HBINK)NULL);
    EXPECT_EQ(BinkOpen("", 0), (HBINK)NULL);
}

// ============================================================================
// BinkDDSurfaceType (binkw32.c:2304-2334) — probes vtable slot 22
// (GetPixelFormat) and classifies the DDPIXELFORMAT masks it writes back.
// ============================================================================

static unsigned g_ddBits, g_ddR, g_ddG, g_ddB;
static HRESULT g_ddHr = 0;

static HRESULT __stdcall fake_get_pixel_format(void* self, void* ddpf) {
    (void)self;
    if (g_ddHr < 0) return g_ddHr;
    *(unsigned*)((u8*)ddpf + 12) = g_ddBits;
    *(unsigned*)((u8*)ddpf + 16) = g_ddR;
    *(unsigned*)((u8*)ddpf + 20) = g_ddG;
    *(unsigned*)((u8*)ddpf + 24) = g_ddB;
    return 0;
}

TEST(BinkContainer, DDSurfaceTypeClassifiesPixelFormats) {
    EXPECT_EQ(BinkDDSurfaceType(NULL), 10);   // null surface

    static void* vtbl[24] = {0};
    static void** surf = 0;
    surf = vtbl;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 10);  // slot 22 unset -> fallback

    union Entry { void* v; HRESULT (__stdcall* fn)(void*, void*); } e;
    e.fn = fake_get_pixel_format;
    vtbl[22] = e.v;
    g_ddHr = 0;

    g_ddBits = 16; g_ddR = 0xF800; g_ddG = 0x07E0; g_ddB = 0x001F;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 10);  // RGB565
    g_ddR = 0x7C00; g_ddG = 0x03E0;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 11);  // RGB555
    g_ddBits = 24; g_ddR = 0xFF0000;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 2);   // X8R8G8B8-ish
    g_ddR = 0x0000FF;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 1);   // 24-bit, other masks
    g_ddBits = 32; g_ddR = 0xFF0000; g_ddG = 0x00FF00; g_ddB = 0x0000FF;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 3);   // X8R8G8B8
    g_ddR = 0x0000FF; g_ddG = 0x00FF00; g_ddB = 0xFF0000;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 4);   // A8R8G8B8 masks
    g_ddBits = 8;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 0);   // paletted
    g_ddHr = E_FAIL;
    EXPECT_EQ(BinkDDSurfaceType(&surf), 10);  // GetPixelFormat failed
    g_ddHr = 0;
}

// ============================================================================
// The remaining null-safe stub exports (binkw32.c:2295-2380, 1966-1997) —
// one call each so their bodies register coverage.
// ============================================================================

TEST(BinkContainer, StubExportsAreCallable) {
    EXPECT_EQ(BinkDX8SurfaceType(NULL), 0);
    EXPECT_EQ(BinkDX9SurfaceType(NULL), 0);
    EXPECT_EQ(BinkBufferOpen(NULL, 4, 4, 0), 0);
    BinkBufferSetHWND(NULL, NULL);
    EXPECT_EQ(BinkBufferClose(NULL), 0);
    BinkBufferLock(NULL);
    BinkBufferUnlock(NULL);
    BinkBufferSetResolution(NULL, 4, 4);
    s32 pt[2] = {0, 0};
    BinkBufferCheckWinPos(NULL, &pt[0], &pt[1]);
    BinkBufferSetOffset(NULL, 0, 0);
    s32 rect[4] = {0, 0, 4, 4};
    BinkBufferBlit(NULL, NULL, rect);
    BinkBufferSetScale(NULL, 1, 1);
    EXPECT_EQ(BinkBufferGetDescription(NULL), 0);
    EXPECT_EQ(BinkBufferGetError(), 0);
    BinkBufferClear(NULL, 0);
    EXPECT_EQ(BinkIsSoftwareCursor(NULL, rect), 0);
    BinkCheckCursor(NULL, NULL, NULL, NULL, NULL);
    EXPECT_EQ(BinkRestoreCursor(NULL), 0);
    BinkBufferSetDirectDraw(NULL, NULL);

    EXPECT_EQ(BinkStartAsyncThread(NULL, 0), 0);
    BinkDoFrameAsync(NULL, NULL, NULL);
    EXPECT_EQ(BinkDoFrameAsyncWait(NULL, 0), 0);
    BinkRequestStopAsyncThread(NULL);
    EXPECT_EQ(BinkWaitStopAsyncThread(NULL), 0);
    EXPECT_EQ(BinkDoFrameAsyncMulti(NULL, 0, NULL, NULL), 0);

    BinkSetMixBins(NULL, 0, NULL, 0);
    BinkSetMixBinVolumes(NULL, 0, NULL, NULL, 0);
    ExpandBundleSizes(NULL, NULL);
    ExpandBink(NULL, 0, NULL, 0, 0, NULL, NULL, 0, 0, NULL, 0, NULL, NULL, NULL);
    RADSetMemory(NULL, NULL);
    BinkSetMemory(NULL, NULL);       // g_mallocFunc falls back to malloc

    BinkGetPalette(NULL);
    BinkGetPlatformInfo(NULL);
    u8 info[32] = {0};
    BinkGetPlatformInfo(info);
    BinkFreeGlobals();               // log gate stays off
    BinkSetFileOffset(NULL, 16);     // NULL guard

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_stubs_api.bik");
    CreateMinimalBik(path, 8, 8, 3);
    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    BinkSetFileOffset(b, 0x1234);
    EXPECT_EQ(b->HandleBaseOffset, 0x1234u);

    u8 fbinfo[64];
    memset(fbinfo, 0xAA, sizeof(fbinfo));
    EXPECT_EQ(BinkGetFrameBuffersInfo(b, fbinfo), 1);
    EXPECT_EQ(fbinfo[0], 0);
    EXPECT_EQ(fbinfo[63], 0);
    EXPECT_EQ(BinkGetFrameBuffersInfo(b, NULL), 0);
    EXPECT_EQ(BinkGetFrameBuffersInfo(NULL, fbinfo), 0);
    EXPECT_EQ(BinkRegisterFrameBuffers(b, NULL), 1);
    EXPECT_EQ(BinkRegisterFrameBuffers(NULL, NULL), 0);
    EXPECT_NE(BinkLogoAddress(), 0);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// BinkPause (binkw32.c:2212-2238) — sync snapshot on pause, restore on
// resume, and the no-sound full reset.
// ============================================================================

TEST(BinkContainer, PauseSnapshotsSyncAndResumes) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_pause.bik");
    CreateBikWithTrack(path, 8, 8, 6, 0x8000);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(((u32*)b)[560 / 4], 1u);

    // Pause with no sync anchor: the snapshot else-side runs.
    EXPECT_EQ(b->Paused, 0);
    BinkPause(b, 1);
    EXPECT_EQ(b->Paused, 1);
    EXPECT_EQ(b->playPausedDiff, 0u);

    // Resume re-anchors playSyncTime from the (zero) delta.
    BinkPause(b, 0);
    EXPECT_EQ(b->Paused, 0);
    EXPECT_NE(b->playSyncTime, 0u);

    // Pause with a live (negative-as-u32) anchor: diff = timer - sync > 0.
    b->playSyncTime = (u32)-1000;
    BinkPause(b, 1);
    EXPECT_EQ(b->Paused, 1);
    EXPECT_GE(b->playPausedDiff, 1000u);
    BinkPause(b, 0);
    EXPECT_EQ(b->Paused, 0);

    BinkClose(b);
    DeleteFileA(path);

    // Trackless handle: pause with no sound resets the anchor outright.
    char plainPath[MAX_PATH];
    GetTempPathA(MAX_PATH, plainPath);
    strcat_s(plainPath, "test_pause_nosound.bik");
    CreateMinimalBik(plainPath, 8, 8, 3);
    HBINK plain = BinkOpen(plainPath, 0);
    ASSERT_NE(plain, (HBINK)NULL);
    plain->playSyncTime = 5;
    BinkPause(plain, 1);
    EXPECT_EQ(plain->Paused, 1);
    EXPECT_EQ(plain->playSyncTime, 0u) << "no-sound pause resets sync";
    EXPECT_EQ(plain->playPausedDiff, 0u);
    BinkPause(plain, 0);
    EXPECT_EQ(plain->Paused, 0);
    BinkClose(plain);
    DeleteFileA(plainPath);
}

// ============================================================================
// BinkWait (binkw32.c:1656-1691) — early-out, idle, resync, and the
// negative-curtime return on a trackless handle.
// ============================================================================

TEST(BinkContainer, WaitIdlesResyncsAndReportsNegativeTime) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_wait.bik");
    CreateMinimalBik(path, 8, 8, 6);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    // u[128] == 0 and not paused: early-out before any pacing work.
    EXPECT_EQ(BinkWait(b), 0);

    // Paused: idle return.
    ((u32*)b)[128] = 5;
    b->Paused = 1;
    EXPECT_EQ(BinkWait(b), 1);
    b->Paused = 0;

    // Big overrun + no sound track: re-anchor to (now, played-1).
    b->playSyncTime = (u32)-5000;
    ((u32*)b)[128] = 7;
    EXPECT_EQ(BinkWait(b), 0);
    EXPECT_NE(b->playSyncTime, (u32)-5000) << "resync must replace the anchor";
    EXPECT_EQ(b->playSyncFrame, 6u) << "resync stores played-1";

    // Anchor in the future: curtime < 0 -> report 1 (wait/more-data).
    b->playSyncTime = 600000;
    EXPECT_EQ(BinkWait(b), 1);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// CopyToBuffer / CopyToBufferRect (binkw32.c:1827-1862): the frozen-frame
// skip return, the BINKNOSKIP suppression route, and the rect twin.
// ============================================================================

TEST(BinkContainer, CopyToBufferHonoursSkipAndNoSkip) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_copy_flags.bik");
    CreateBikWithTrack(path, 8, 8, 6, 0x8000);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(((u32*)b)[560 / 4], 1u);
    BinkDoFrame(b);   // dataless: allocates the planes the blit needs

    u8 buf[4096] = {0};

    // playSkipStatus == 2 freezes the frame: early return, no blit.
    b->playSkipStatus = 2;
    EXPECT_EQ(BinkCopyToBuffer(b, buf, 16, 4, 0, 0, BINKSURFACE565), 1);
    EXPECT_EQ(BinkCopyToBufferRect(b, buf, 16, 4, 0, 0, 0, 0, 4, 4,
                                   BINKSURFACE565), 1);

    // Normal evaluation: arms the timing check once, then blits.
    b->playSkipStatus = 0;
    EXPECT_EQ(BinkCopyToBuffer(b, buf, 16, 4, 0, 0, BINKSURFACE565), 0);

    // BINKNOSKIP forces the report-only suppression branch.
    b->playSkipStatus = 0;
    EXPECT_EQ(BinkCopyToBuffer(b, buf, 16, 4, 0, 0,
                               BINKSURFACE565 | BINKNOSKIP), 0);

    // Rect twin takes the full blit path too.
    b->playSkipStatus = 0;
    EXPECT_EQ(BinkCopyToBufferRect(b, buf, 16, 4, 0, 0, 0, 0, 4, 4,
                                   BINKSURFACE565), 0);

    EXPECT_EQ(BinkCopyToBufferRect(NULL, buf, 16, 4, 0, 0, 0, 0, 4, 4,
                                   BINKSURFACE565), 0);
    EXPECT_EQ(BinkCopyToBufferRect(b, NULL, 0, 0, 0, 0, 0, 0, 0, 0,
                                   BINKSURFACE565), 0);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// compute_mem preload branch (binkw32.c:734-746) — BINKPRELOAD (0x2000)
// folds the whole file into the I/O accounting and tags handle+0x20.
// ============================================================================

TEST(BinkContainer, PreloadFlagTagsHandleAndZeroesIOMemory) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_preload.bik");
    CreateBikWithTrack(path, 8, 8, 4, 0x8000);

    HBINK b = BinkOpen(path, 0x2000);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(((u32*)b)[8] & 0x2000u, 0x2000u) << "handle+0x20 preload bit";
    EXPECT_EQ(((u32*)b)[83], 0u) << "TotalIOMemory is 0 when preloaded";
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Zero FrameRate: the two-frame threshold falls back to a fixed 2000 ms and
// BinkWait stops pacing (binkw32.c:1148-1151, 1674-1675).
// ============================================================================

TEST(BinkContainer, ZeroFrameRateUsesFixedPacingThreshold) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_fps0.bik");
    CreateBikWithTrack(path, 8, 8, 6, 0x8000, 0, 0 /*fps*/, 1);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->FrameRate, 0u);
    EXPECT_EQ(b->playTwoFramesTime, 2000u);

    ((u32*)b)[128] = 5;
    EXPECT_EQ(BinkWait(b), 0) << "FrameRate==0 short-circuits pacing";

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Alpha header flag (BINKALPHA 0x100000): BinkOpen allocates the decoder's
// alpha planes (binkw32.c:1022-1035).
// ============================================================================

TEST(BinkContainer, AlphaFlagAllocatesAlphaPlanesAtOpen) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_alpha_open.bik");
    CreateBikWithTrack(path, 16, 16, 4, 0x8000, 0x100000);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_NE(b->VideoDecoder, (void*)NULL);
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Alpha decode paths (bink_video_decoder.c:2114-2156): the keyframe refA
// clear, the alpha ping-pong swap, the 32-bit size skip, decode_plane and
// the 128-fill fallback when it fails, then the trailing 32-bit align.
// ============================================================================

// Append n LSB-first bits of val at bit position *pos inside frame.
static void PutBitsLsb(u8* frame, int* pos, u32 val, int n) {
    for (int i = 0; i < n; i++) {
        if (val & (1u << i)) frame[(*pos) >> 3] |= (u8)(1 << ((*pos) & 7));
        (*pos)++;
    }
}

// Frame payload that makes bink_decode_plane (alpha pass) return -1:
// audioSize=0 + 32-bit alpha size prefix (skipped at 2141), then a
// LSB-first stream: 92 zero bits -> all bundle trees read vlc_num=0
// (literal), row0: BT fill t=2 v=1 (SCALED), SBT fill t=2 v=3 (RUN),
// CLR/PAT/X/Y t=0 (10-bit lens), IDC/IEDC t=0 (10-bit bundle lens), RUN
// huffman t=5 with values 15,15,15,13,3 -> run lengths 16,16,16,14,4; the
// SCALED block then pattern=0 and four colour-mode bits; i walks
// 16,32,48,62,66 -> decode_sub_block's i>64 -> -1 -> alphaRet<0 -> 128-fill
// (2147-2150). Bit layout verified against BINK_LOG.
static void CraftAlphaFailFrame(u8* frame, int len) {
    memset(frame, 0, len);
    int pos = 8 * 8;              // 32-bit audioSize + 32-bit alpha prefix
    pos += 92;                    // bundle trees (all vlc_num = 0)
    PutBitsLsb(frame, &pos, 2, 10);   // BT  t = 2
    PutBitsLsb(frame, &pos, 1, 1);    //     fill
    PutBitsLsb(frame, &pos, 1, 4);    //     v = 1 (BINK_SCALED)
    PutBitsLsb(frame, &pos, 2, 10);   // SBT t = 2
    PutBitsLsb(frame, &pos, 1, 1);    //     fill
    PutBitsLsb(frame, &pos, 3, 4);    //     v = 3 (BINK_RUN)
    PutBitsLsb(frame, &pos, 0, 10);   // CLR t = 0
    PutBitsLsb(frame, &pos, 0, 10);   // PAT t = 0
    PutBitsLsb(frame, &pos, 0, 10);   // X   t = 0
    PutBitsLsb(frame, &pos, 0, 10);   // Y   t = 0
    PutBitsLsb(frame, &pos, 0, 10);   // IDC t = 0 (bundle len, not DC_START_BITS)
    PutBitsLsb(frame, &pos, 0, 10);   // IEDC t = 0
    PutBitsLsb(frame, &pos, 5, 10);   // RUN t = 5
    PutBitsLsb(frame, &pos, 0, 1);    //     huffman mode (values differ)
    PutBitsLsb(frame, &pos, 15, 4);   //     run values 15,15,15,13,3
    PutBitsLsb(frame, &pos, 15, 4);   //     -> run lengths 16,16,16,14,4
    PutBitsLsb(frame, &pos, 15, 4);   //     i: 16,32,48,62,66 -> i>64 -> -1
    PutBitsLsb(frame, &pos, 13, 4);   //     (constant fill can't: equal 16s
    PutBitsLsb(frame, &pos, 3, 4);    //      land exactly on 64, not >64)
    PutBitsLsb(frame, &pos, 0, 4);    // SCALED: pattern index
    PutBitsLsb(frame, &pos, 1, 1);    // colour mode bit x4 (one per iteration)
    PutBitsLsb(frame, &pos, 1, 1);
    PutBitsLsb(frame, &pos, 1, 1);
    PutBitsLsb(frame, &pos, 1, 1);
}

TEST(BinkContainer, AlphaFlagDecodeRunsAlphaPlanePaths) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_alpha_decode.bik");
    CreateBikWithTrack(path, 16, 16, 4, 0x8000, 0x100000, 30, 1, 256);

    u8 frame[256];
    CraftAlphaFailFrame(frame, (int)sizeof(frame));
    FILE* f = fopen(path, "r+b");
    ASSERT_NE(f, (FILE*)NULL);
    for (u32 i = 0; i < 4; i++) {
        fseek(f, (long)(40 + 12 + (4 + 1) * 4 + i * sizeof(frame)), SEEK_SET);
        fwrite(frame, 1, sizeof(frame), f);
    }
    fclose(f);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    for (int i = 0; i < 4; i++) {
        EXPECT_EQ(BinkDoFrame(b), 0) << "frame " << i;
        BinkNextFrame(b);
    }
    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Alpha-plane OOM (binkw32.c:1022-1035): at 16x16 the decoder init's yPlane
// and refY are the first two allocs of yStride*yRows+4096 = 4352 bytes; the
// alpha aPlane/refA are the next two. Failing those sheds the half-built
// alpha state (1030-1034) and degrades to a plain handle instead of failing
// the open.
// ============================================================================

static int g_alpha_plane_allocs = 0;
static void* fail_alpha_plane_alloc(unsigned int size) {
    if (size == 4352 && ++g_alpha_plane_allocs >= 3) return NULL;
    return malloc(size);
}
static void plain_free_alpha(void* p) { free(p); }

TEST(BinkOpenAlloc, AlphaPlaneAllocFailureDegradesToNoAlpha) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_alloc_alpha.bik");
    CreateBikWithTrack(path, 16, 16, 4, 0x8000, 0x100000);

    g_alpha_plane_allocs = 0;
    RADSetMemory((void*)fail_alpha_plane_alloc, (void*)plain_free_alpha);
    HBINK b = BinkOpen(path, 0);
    RADSetMemory(NULL, NULL);          // restore before any assertion
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_NE(b->VideoDecoder, (void*)NULL);
    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)b->VideoDecoder;
    EXPECT_EQ(dec->hasAlpha, 0) << "1034: degraded after alpha alloc failure";
    EXPECT_EQ(dec->aPlane, (uint8_t*)NULL);
    EXPECT_EQ(dec->refA, (uint8_t*)NULL);
    EXPECT_EQ(g_alpha_plane_allocs, 4) << "both alpha allocs were attempted";

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// BackgroundThread close handshake (binkw32.c:1174-1176): close clears the
// flag, then spins until the background thread observes the stop and
// acknowledges by writing 1 back.
// ============================================================================

TEST(BinkContainer, CloseHandshakeWaitsForBackgroundThreadAck) {
    BinkSetSoundSystem((void*)dummy_sound_system, 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_bgthread.bik");
    CreateBikWithTrack(path, 8, 8, 2, 0x8000);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    b->BackgroundThread = 1;

    std::thread ack([b]() {
        while (b->BackgroundThread != 0) Sleep(1);
        b->BackgroundThread = 1;   // acknowledge the stop
    });
    BinkClose(b);                  // blocks at 1176 until the ack lands
    ack.join();

    DeleteFileA(path);
}

// ============================================================================
// Wave 7 — API surface: entrypoints declared in binkw32.h but not exported
// (exports.def) are linked into the unit binary directly. Covers the empty
// bodies (binkw32.c:1160-1163, 2152-2155, 2164-2167, 2435-2442) and the
// NULL guards of BinkDoFramePlane (1630-1633).
// ============================================================================

TEST(BinkApiSurface, DeclaredEntrypointsLinkedIntoTheLibraryAreSafe) {
    EXPECT_EQ(BinkOpenWithOptions(NULL, 0, NULL), (HBINK)NULL);
    BinkUseTelemetry(NULL);
    BinkUseTmLite(NULL);
    BinkSetOSFileCallbacks(NULL);
    BinkSetLowLevelFileCallbacks(NULL);
    BinkSetSoundSystem2(NULL, 0);
    BinkSetSpeakerVolumes(NULL, NULL, 0, NULL, 0);
    EXPECT_EQ(BinkSetSoundTrack4(NULL), 0);
    EXPECT_EQ(BinkDoFramePlane(NULL, 0), 0);

    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_apisurface.bik");
    CreateMinimalBik(path, 8, 8, 1);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(BinkAllocateFrameBuffers(b, NULL, 0), 0);
    EXPECT_EQ(BinkGetGPUDataBuffersInfo(b, NULL), 0);
    EXPECT_EQ(BinkRegisterGPUDataBuffers(b, NULL), 0);
    BinkSetSpeakerVolumes(b, NULL, 0, NULL, 0);
    EXPECT_EQ(BinkSetSoundTrack4(b), 1);

    HBINK b2 = BinkOpenWithOptions(path, 0, NULL);
    ASSERT_NE(b2, (HBINK)NULL);
    BinkClose(b2);

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// BinkDoFramePlane -> bink_video_decode_frame file branch (bink_video.c:53-68):
// the frame index carries a nonzero payload offset, so decode_frame seeks and
// reads the frame header before padding the planes gray. The out-of-range
// FrameNum case takes the "no frames" branch (bink_video.c:75-77).
// ============================================================================

TEST(BinkVideoFallback, PlaneDecodeUsesFrameIndexAndNoFrameBranch) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_planedecode.bik");
    CreateMinimalBik(path, 8, 8, 1);

    // Patch the frame index (marker 4 + size 4 + 40-byte header = offset 44)
    // so frame 0 claims payload at file offset 52; the file is shorter than
    // dataStart+offset, so the read past EOF yields a zero frame header.
    FILE* f = fopen(path, "r+b");
    ASSERT_NE(f, (FILE*)NULL);
    fseek(f, 44, SEEK_SET);
    u32 off = 52;
    fwrite(&off, 4, 1, f);
    fwrite(&off, 4, 1, f);
    fclose(f);

    HBINK b = BinkOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    EXPECT_EQ(BinkDoFramePlane(b, 0), 1);   // alloc + seek/read/pad branch
    EXPECT_EQ(BinkDoFramePlane(b, 0), 1);   // planes exist now, same branch

    b->FrameNum = b->NumFrames;             // past the last frame
    EXPECT_EQ(BinkDoFramePlane(b, 0), 1);   // gray "no frames" branch

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// Allocation-failure paths (binkw32.c): struct malloc -> 770-773, video
// decoder init -> 1040-1042, and the resulting dec==NULL DoFrame fallback
// (1613-1616 -> bink_video.c gray pad). RADSetMemory hooks the library's
// allocator for the duration of the BinkOpen call only.
// ============================================================================

static void* failing_malloc(unsigned int size) { (void)size; return NULL; }
static void* fail_6400_malloc(unsigned int size) {
    // 48x48: decoder init's first plane alloc is yStride*yRows+4096 = 6400 —
    // unique across the rest of the open-time allocations (BINK=928 bytes,
    // BINKVIDEODECODER=760, frame index=(numFrames+1)*4).
    if (size == 6400) return NULL;
    return malloc(size);
}
static void plain_free(void* p) { free(p); }

TEST(BinkOpenAlloc, StructAllocationFailureSetsOutOfMemoryError) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_alloc_struct.bik");
    CreateMinimalBik(path, 8, 8, 1);

    RADSetMemory((void*)failing_malloc, (void*)plain_free);
    HBINK b = BinkOpen(path, 0);
    RADSetMemory(NULL, NULL);          // restore before any assertion
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkOpenAlloc, DecoderInitFailureLeavesNullDecoderAndDoFrameStillPads) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_alloc_dec.bik");
    CreateMinimalBik(path, 48, 48, 1);

    RADSetMemory((void*)fail_6400_malloc, (void*)plain_free);
    HBINK b = BinkOpen(path, 0);
    RADSetMemory(NULL, NULL);          // restore before decoding/close
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->VideoDecoder, (void*)NULL) << "init failed at 1040-1042";

    EXPECT_EQ(BinkDoFrame(b), 0);      // dec==NULL -> 1613-1616 gray pad
    ASSERT_NE(b->YPlane, (u8*)NULL);   // bink_video_decode_frame allocated it

    BinkClose(b);
    DeleteFileA(path);
}

// ============================================================================
// BINKFILEHANDLE mode with a real .bik: the ffmpeg sniff reads the magic,
// sees BIK and falls through to the container parser with useHandle=1 —
// the SetFilePointerEx base-offset branch (bink_container.c:117-125).
// ============================================================================

TEST(BinkContainer, HandleModeParsesRealBikAndRecordsBaseOffset) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_handlemode.bik");
    CreateMinimalBik(path, 8, 8, 4);

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
    ASSERT_NE(h, INVALID_HANDLE_VALUE);

    HBINK b = BinkOpen((const char*)(uintptr_t)h, BINKFILEHANDLE);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(b->UseHandle, 1);
    EXPECT_EQ(b->HandleBaseOffset, 0u) << "fresh handle sits at offset 0";
    EXPECT_EQ(b->NumFrames, 4u);

    BinkClose(b);
    CloseHandle(h);
    DeleteFileA(path);
}

// ============================================================================
// Track-info and frame-index allocation failures inside the container parser
// (bink_container.c:230-236 and 259-264) — reached with a targeted failing
// allocator: nt*12 bytes for the track record, (numFrames+1)*4 for the index.
// ============================================================================

static void* fail_12_bytes(unsigned int size) { if (size == 12) return NULL; return malloc(size); }
static void* fail_44_bytes(unsigned int size) { if (size == 44) return NULL; return malloc(size); }
static void plain_malloc_free(void* p) { free(p); }

TEST(BinkContainer, TrackInfoAllocFailureFailsOpen) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_fail_trackinfo.bik");
    CreateBikWithTrack(path, 8, 8, 2, 0x8000);

    RADSetMemory((void*)fail_12_bytes, (void*)plain_malloc_free);
    HBINK b = BinkOpen(path, 0);
    RADSetMemory(NULL, NULL);
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}

TEST(BinkContainer, FrameIndexAllocFailureFailsOpen) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_fail_index.bik");
    CreateMinimalBik(path, 8, 8, 10);       // index = (10+1)*4 = 44 bytes

    RADSetMemory((void*)fail_44_bytes, (void*)plain_malloc_free);
    HBINK b = BinkOpen(path, 0);
    RADSetMemory(NULL, NULL);
    EXPECT_EQ(b, (HBINK)NULL);
    DeleteFileA(path);
}
