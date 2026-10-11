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
