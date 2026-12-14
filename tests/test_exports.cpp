// ============================================================================
// test_exports.cpp — Tests that all required DLL exports exist
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>

#include "binkw32.h"

// Group 5 (1.0q) decorated stdcall exports that MUST exist for RA2/YR compatibility
// Format: _ExportName@ParamBytes (stdcall decoration)
static const char* GROUP5_EXPORTS_BY_NAME[] = {
    "_BinkBufferBlit@12", "_BinkBufferCheckWinPos@12", "_BinkBufferClear@8",
    "_BinkBufferClose@4", "_BinkBufferGetDescription@4", "_BinkBufferGetError@0",
    "_BinkBufferLock@4", "_BinkBufferOpen@16", "_BinkBufferSetDirectDraw@8",
    "_BinkBufferSetHWND@8", "_BinkBufferSetOffset@12", "_BinkBufferSetResolution@12",
    "_BinkBufferSetScale@12", "_BinkBufferUnlock@4", "_BinkCheckCursor@20",
    "_BinkClose@4", "_BinkCloseTrack@4", "_BinkCopyToBuffer@28",
    "_BinkDDSurfaceType@4", "_BinkDoFrame@4", "_BinkGetError@0",
    "_BinkGetKeyFrame@12", "_BinkGetRealtime@12", "_BinkGetRects@8",
    "_BinkGetSummary@8", "_BinkGetTrackData@8", "_BinkGetTrackID@8",
    "_BinkGetTrackMaxSize@8", "_BinkGetTrackType@8", "_BinkGoto@12",
    "_BinkIsSoftwareCursor@8", "_BinkLogoAddress@0", "_BinkNextFrame@4",
    "_BinkOpen@8", "_BinkOpenDirectSound@4", "_BinkOpenMiles@4",
    "_BinkOpenTrack@8", "_BinkOpenWaveOut@4", "_BinkPause@8",
    "_BinkRestoreCursor@4", "_BinkService@4", "_BinkSetError@4",
    "_BinkSetFrameRate@8", "_BinkSetIO@4", "_BinkSetIOSize@4",
    "_BinkSetPan@8", "_BinkSetSimulate@4", "_BinkSetSoundOnOff@8",
    "_BinkSetSoundSystem@8", "_BinkSetSoundTrack@4", "_BinkSetVideoOnOff@8",
    "_BinkSetVolume@8", "_BinkWait@4",
    "_ExpandBink@56", "_ExpandBundleSizes@8", "_RADSetMemory@8", "_RADTimerRead@0",
    "_radmalloc@4", "_radfree@4",
    "_YUV_init@4", "_YUV_blit_16bpp@48", "_YUV_blit_24bpp@48", "_YUV_blit_32bpp@48",
    "_YUV_blit_YV12@52", "_YUV_blit_YUY2@48", "_YUV_blit_UYVY@48",
};

TEST(Exports, Group5ExportsExist) {
    HMODULE hMod = LoadLibraryA("binkw32.dll");
    ASSERT_NE(hMod, (HMODULE)NULL) << "Failed to load binkw32.dll";

    int missing = 0;
    for (const char* name : GROUP5_EXPORTS_BY_NAME) {
        FARPROC proc = GetProcAddress(hMod, name);
        if (!proc) {
            ADD_FAILURE() << "Missing export: " << name;
            missing++;
        }
    }

    FreeLibrary(hMod);
    EXPECT_EQ(missing, 0) << missing << " exports missing";
}

TEST(Exports, OrdinalsMatchGroup5) {
    struct { int ordinal; const char* name; } group5[] = {
        {34, "BinkOpen"}, {16, "BinkClose"}, {20, "BinkDoFrame"},
        {53, "BinkWait"}, {33, "BinkNextFrame"}, {18, "BinkCopyToBuffer"},
        {30, "BinkGoto"}, {25, "BinkGetSummary"}, {49, "BinkSetSoundSystem"},
        {35, "BinkOpenDirectSound"}, {52, "BinkSetVolume"}, {46, "BinkSetPan"},
        {39, "BinkPause"}, {19, "BinkDDSurfaceType"},
    };

    HMODULE hMod = LoadLibraryA("binkw32.dll");
    ASSERT_NE(hMod, (HMODULE)NULL);

    for (const auto& entry : group5) {
        FARPROC proc = GetProcAddress(hMod, (LPCSTR)entry.ordinal);
        EXPECT_NE(proc, (FARPROC)NULL)
            << "Ordinal " << entry.ordinal << " (" << entry.name << ") not found";
    }

    FreeLibrary(hMod);
}

TEST(Exports, RadSetMemoryByName) {
    HMODULE hMod = LoadLibraryA("binkw32.dll");
    ASSERT_NE(hMod, (HMODULE)NULL);

    // stdcall decorated name
    FARPROC proc = GetProcAddress(hMod, "_RADSetMemory@8");
    EXPECT_NE(proc, (FARPROC)NULL) << "_RADSetMemory@8 not found by name";

    FreeLibrary(hMod);
}

// ============================================================================
// ABI: BINKSUMMARY is a caller-filled output struct, so its layout must match
// the RAD Bink SDK 1.0p header (bink.h from CMR2Decomp/bink-sdk-1.0p): 31
// consecutive u32 fields, 124 bytes. A reorder or an inserted field would
// corrupt the caller's stack without any error, so pin the offsets here.
// ============================================================================

#include <cstddef>

static_assert(sizeof(BINKSUMMARY) == 124u, "SDK 1.0p: 31 u32 fields");
static_assert(offsetof(BINKSUMMARY, Width) == 0u, "SDK 1.0p order");
static_assert(offsetof(BINKSUMMARY, TotalFrames) == 32u, "SDK 1.0p order");
static_assert(offsetof(BINKSUMMARY, SkippedBlits) == 44u, "SDK 1.0p order");
static_assert(offsetof(BINKSUMMARY, TotalAudioDecompTime) == 64u, "SDK 1.0p order");
static_assert(offsetof(BINKSUMMARY, SlowestFrameNum) == 88u, "SDK 1.0p order");
static_assert(offsetof(BINKSUMMARY, Highest1SecFrame) == 120u, "SDK 1.0p order");

TEST(Abi, BinkSummaryMatchesSdk1p) {
    EXPECT_EQ(sizeof(BINKSUMMARY), 124u);
}
