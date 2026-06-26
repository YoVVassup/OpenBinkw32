// ============================================================================
// test_exports.cpp — Tests that all required DLL exports exist
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>

static const char* REQUIRED_EXPORTS[] = {
    "BinkOpen", "BinkClose", "BinkDoFrame", "BinkNextFrame",
    "BinkWait", "BinkCopyToBuffer", "BinkGoto", "BinkGetSummary",
    "BinkSetSoundSystem", "BinkOpenDirectSound", "BinkSetVolume",
    "BinkSetPan", "BinkPause", "BinkDDSurfaceType",
    "BinkGetError", "BinkSetError", "BinkLogoAddress",
    "BinkGetKeyFrame", "BinkGetRects", "BinkDoFramePlane",
    "BinkCopyToBufferRect", "BinkFreeGlobals", "BinkGetPlatformInfo",
    "BinkGetFrameBuffersInfo", "BinkRegisterFrameBuffers",
    "BinkSetVideoOnOff", "BinkSetSoundOnOff",
    "BinkSetWillLoop", "BinkService", "BinkShouldSkip",
    "BinkOpenTrack", "BinkCloseTrack",
    "BinkGetTrackData", "BinkGetTrackType", "BinkGetTrackMaxSize", "BinkGetTrackID",
    "BinkSetFileOffset", "BinkSetIO", "BinkSetFrameRate", "BinkSetSimulate",
    "BinkSetIOSize", "BinkSetMemory", "BinkDX8SurfaceType", "BinkDX9SurfaceType",
    "BinkBufferOpen", "BinkBufferSetHWND", "BinkBufferClose",
    "BinkBufferLock", "BinkBufferUnlock",
    "BinkBufferSetResolution", "BinkBufferCheckWinPos",
    "BinkBufferSetOffset", "BinkBufferBlit", "BinkBufferSetScale",
    "BinkBufferGetDescription", "BinkBufferGetError", "BinkBufferClear",
    "BinkRestoreCursor", "BinkIsSoftwareCursor", "BinkCheckCursor",
    "BinkBufferSetDirectDraw",
    "BinkStartAsyncThread", "BinkDoFrameAsync", "BinkDoFrameAsyncWait",
    "BinkRequestStopAsyncThread", "BinkWaitStopAsyncThread",
    "BinkSetMixBins", "BinkSetMixBinVolumes",
    "ExpandBink", "ExpandBundleSizes", "RADSetMemory", "RADTimerRead",
    "radmalloc", "radfree",
    "YUV_init",
    "YUV_blit_16bpp", "YUV_blit_24bpp", "YUV_blit_32bpp",
    "YUV_blit_YV12", "YUV_blit_YUY2", "YUV_blit_UYVY",
};

TEST(Exports, AllRequiredExportsExist) {
    HMODULE hMod = LoadLibraryA("openbinkw32.dll");
    ASSERT_NE(hMod, (HMODULE)NULL) << "Failed to load openbinkw32.dll";

    int missing = 0;
    for (const char* name : REQUIRED_EXPORTS) {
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
    // Group 5 ordinals that games import by ordinal
    struct { int ordinal; const char* name; } group5[] = {
        {34, "BinkOpen"}, {16, "BinkClose"}, {20, "BinkDoFrame"},
        {53, "BinkWait"}, {33, "BinkNextFrame"}, {18, "BinkCopyToBuffer"},
        {30, "BinkGoto"}, {25, "BinkGetSummary"}, {49, "BinkSetSoundSystem"},
        {35, "BinkOpenDirectSound"}, {52, "BinkSetVolume"}, {46, "BinkSetPan"},
        {39, "BinkPause"}, {19, "BinkDDSurfaceType"},
    };

    HMODULE hMod = LoadLibraryA("openbinkw32.dll");
    ASSERT_NE(hMod, (HMODULE)NULL);

    for (const auto& entry : group5) {
        FARPROC proc = GetProcAddress(hMod, (LPCSTR)entry.ordinal);
        EXPECT_NE(proc, (FARPROC)NULL)
            << "Ordinal " << entry.ordinal << " (" << entry.name << ") not found";
    }

    FreeLibrary(hMod);
}
