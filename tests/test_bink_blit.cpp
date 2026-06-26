// ============================================================================
// test_bink_blit.cpp — Tests for YUV to RGB blitting via BinkCopyToBuffer
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include "../include/binkw32.h"

// ============================================================================
// Helper: Create minimal .bik + decode first frame
// ============================================================================

static void CreateMinimalBik(const char* path, u32 width, u32 height) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 fileSize = 4 + 40 + 4; // marker + header + 1 frame index entry
    u32 numFrames = 1;
    u32 largestFrame = 1024;
    u32 frameRate = 30, frameRateDiv = 1, flags = 0, numTracks = 0;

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

    // Write 2 frame index entries (numFrames + 1 = 2)
    u32 offset = 0;
    fwrite(&offset, 4, 1, f);
    fwrite(&offset, 4, 1, f);

    fclose(f);
}

// ============================================================================
// Tests
// ============================================================================

TEST(BinkBlit, Rgb565ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit565.bik");
    CreateMinimalBik(path, 4, 4);

    printf("File: %s\n", path);
    DWORD attr = GetFileAttributesA(path);
    printf("File exists: %d\n", attr != INVALID_FILE_ATTRIBUTES);

    HBINK bink = BinkOpen(path, 0);
    printf("BinkOpen: %p\n", bink);
    ASSERT_NE(bink, (HBINK)NULL);

    BinkDoFrame(bink);

    int pitch = (4 * 2 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);
    ASSERT_NE(buffer, (u8*)NULL);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 1);

    // Buffer should have been written to (not all zeros for gray fill)
    u16* pixels = (u16*)buffer;
    int allZero = 1;
    for (int i = 0; i < 16; i++) {
        if (pixels[i] != 0) { allZero = 0; break; }
    }
    // With Y=128 gray fill, pixels should NOT be all zero
    EXPECT_EQ(allZero, 0);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, Rgb24ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit24.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    int pitch = (4 * 3 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE24);
    EXPECT_EQ(result, 1);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, Rgb32ViaCopyToBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit32.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    int pitch = (4 * 4 + 15) & ~15;
    u8* buffer = (u8*)calloc(1, pitch * 4);

    s32 result = BinkCopyToBuffer(bink, buffer, pitch, 4, 0, 0, BINKSURFACE32);
    EXPECT_EQ(result, 1);

    free(buffer);
    BinkClose(bink);
    DeleteFileA(path);
}

TEST(BinkBlit, CopyToBufferNull) {
    u8 buf[100];
    s32 result = BinkCopyToBuffer(NULL, buf, 100, 10, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);
}

TEST(BinkBlit, CopyToBufferNullBuffer) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, "test_blit_null.bik");
    CreateMinimalBik(path, 4, 4);

    HBINK bink = BinkOpen(path, 0);
    ASSERT_NE(bink, (HBINK)NULL);
    BinkDoFrame(bink);

    s32 result = BinkCopyToBuffer(bink, NULL, 0, 0, 0, 0, BINKSURFACE565);
    EXPECT_EQ(result, 0);

    BinkClose(bink);
    DeleteFileA(path);
}
