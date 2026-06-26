// ============================================================================
// test_exports.cpp — Tests that all required DLL exports exist
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>

// Group 5 (1.0q) ordinals that MUST exist for RA2/YR compatibility
static const char* GROUP5_EXPORTS_BY_NAME[] = {
    "BinkBufferBlit", "BinkBufferCheckWinPos", "BinkBufferClear",
    "BinkBufferClose", "BinkBufferGetDescription", "BinkBufferGetError",
    "BinkBufferLock", "BinkBufferOpen", "BinkBufferSetDirectDraw",
    "BinkBufferSetHWND", "BinkBufferSetOffset", "BinkBufferSetResolution",
    "BinkBufferSetScale", "BinkBufferUnlock", "BinkCheckCursor",
    "BinkClose", "BinkCloseTrack", "BinkCopyToBuffer",
    "BinkDDSurfaceType", "BinkDoFrame", "BinkGetError",
    "BinkGetKeyFrame", "BinkGetRealtime", "BinkGetRects",
    "BinkGetSummary", "BinkGetTrackData", "BinkGetTrackID",
    "BinkGetTrackMaxSize", "BinkGetTrackType", "BinkGoto",
    "BinkIsSoftwareCursor", "BinkLogoAddress", "BinkNextFrame",
    "BinkOpen", "BinkOpenDirectSound", "BinkOpenMiles",
    "BinkOpenTrack", "BinkOpenWaveOut", "BinkPause",
    "BinkRestoreCursor", "BinkService", "BinkSetError",
    "BinkSetFrameRate", "BinkSetIO", "BinkSetIOSize",
    "BinkSetPan", "BinkSetSimulate", "BinkSetSoundOnOff",
    "BinkSetSoundSystem", "BinkSetSoundTrack", "BinkSetVideoOnOff",
    "BinkSetVolume", "BinkWait",
    "ExpandBink", "ExpandBundleSizes", "RADSetMemory", "RADTimerRead",
    "radmalloc", "radfree",
    "YUV_init", "YUV_blit_16bpp", "YUV_blit_24bpp", "YUV_blit_32bpp",
    "YUV_blit_YV12", "YUV_blit_YUY2", "YUV_blit_UYVY",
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

    FARPROC proc = GetProcAddress(hMod, "RADSetMemory");
    EXPECT_NE(proc, (FARPROC)NULL) << "RADSetMemory not found by name";

    FreeLibrary(hMod);
}
