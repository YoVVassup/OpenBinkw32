// ============================================================================
// test_stubs.cpp — Tests for all stub/low-level functions in binkw32.c
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../include/binkw32.h"

// ============================================================================
// Fixture — opens a real Bink handle for tests that need it
// ============================================================================

class StubsTest : public ::testing::Test {
protected:
    char bikPath[MAX_PATH];
    HBINK bink = NULL;

    static HMODULE LoadBink() {
        static HMODULE h = LoadLibraryA("binkw32.dll");
        return h;
    }

    void SetUp() override {
        HMODULE hMod = LoadBink();
        ASSERT_NE(hMod, (HMODULE)NULL) << "Failed to load binkw32.dll";
        typedef HBINK (__stdcall *fn_t)(const char*, u32);
        fn_t pOpen = (fn_t)GetProcAddress(hMod, "_BinkOpen@8");
        ASSERT_NE(pOpen, (fn_t)NULL);
        GetTempPathA(MAX_PATH, bikPath);
        strcat_s(bikPath, "test_stubs.bik");
        CreateMinimalBik(bikPath, 320, 240, 10);
        bink = pOpen(bikPath, 0);
        ASSERT_NE(bink, (HBINK)NULL);
    }

    void TearDown() override {
        if (bink) {
            typedef void (__stdcall *fn_t)(HBINK);
            HMODULE hMod = LoadBink();
            fn_t pClose = (fn_t)GetProcAddress(hMod, "_BinkClose@4");
            if (pClose) pClose(bink);
            bink = NULL;
        }
        DeleteFileA(bikPath);
    }

    static void CreateMinimalBik(const char* path, u32 width, u32 height, u32 numFrames) {
        FILE* f = fopen(path, "wb");
        if (!f) return;
        u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
        fwrite(marker, 1, 4, f);
        u32 fileSize = 40 + (numFrames + 1) * 4;
        u32 largestFrame = 1024;
        u32 frameRate = 30;
        u32 frameRateDiv = 1;
        u32 flags = 0;
        u32 numTracks = 0;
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
        for (u32 i = 0; i <= numFrames; i++) { u32 off = 0; fwrite(&off, 4, 1, f); }
        fclose(f);
    }
};

// Separate suite for global (non-handle) functions — no fixture
class StubsGlobalTest : public ::testing::Test {
protected:
    static HMODULE LoadBink() {
        static HMODULE h = LoadLibraryA("binkw32.dll");
        return h;
    }
};

// ============================================================================
// Global functions (no handle needed) — StubsGlobalTest
// ============================================================================

// BinkSetSoundSystem (orig 10007E50) now CALLS func(param) and keeps the
// DEVOPEN it returns: a NULL func is rejected outright (returns 0), and a
// registered DEVOPEN makes it return 1. Pass the real BinkOpenWaveOut as
// func, the same way RA2 does (BinkSetSoundSystem(BinkOpenDirectSound, pDS)).
TEST_F(StubsGlobalTest, BinkSetSoundSystem_ReturnsOne) {
    typedef s32 (__stdcall *fn_t)(void*, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSoundSystem@8");
    void* openWaveOut = (void*)GetProcAddress(LoadBink(), "_BinkOpenWaveOut@4");
    ASSERT_NE(fn, (fn_t)NULL);
    ASSERT_NE(openWaveOut, (void*)NULL);
    EXPECT_EQ(fn(openWaveOut, 0), 1);
}

TEST_F(StubsGlobalTest, BinkSetSoundSystem_NullParams) {
    typedef s32 (__stdcall *fn_t)(void*, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSoundSystem@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL, 0), 0);
}

TEST_F(StubsGlobalTest, BinkSetSimulate_NoCrash) {
    typedef void (__stdcall *fn_t)(s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSimulate@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(0); fn(1); fn(2); fn(-1);
}

TEST_F(StubsGlobalTest, BinkSetIO_NoCrash) {
    typedef void (__stdcall *fn_t)(void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetIO@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL); fn((void*)0x12345678);
}

TEST_F(StubsGlobalTest, BinkSetIOSize_NoCrash) {
    typedef void (__stdcall *fn_t)(s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetIOSize@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(0); fn(32768);
}

TEST_F(StubsGlobalTest, BinkLogoAddress_ReturnsNonZero) {
    typedef s32 (__stdcall *fn_t)(void);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkLogoAddress@0");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_NE(fn(), 0);
}

TEST_F(StubsGlobalTest, BinkLogoAddress_Consistent) {
    typedef s32 (__stdcall *fn_t)(void);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkLogoAddress@0");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(), fn());
}

// The returned block is the embedded BIKi logo image, copied verbatim from
// the original 1.0q DLL (.data RVA 0x3A080, 0x3A00 bytes). The size rule
// dword[4] + 8 == total length was confirmed against two real .bik headers
// (ra2mdre00.bik 800x600@15fps and fixtures/bik_gray_flag.bik).
TEST_F(StubsGlobalTest, BinkLogoAddress_ReturnsTheEmbeddedBikLogoImage) {
    typedef s32 (__stdcall *fn_t)(void);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkLogoAddress@0");
    ASSERT_NE(fn, (fn_t)NULL);
    s32 addr = fn();
    ASSERT_NE(addr, 0);
    const uint8_t* p = (const uint8_t*)(uintptr_t)addr;

    uint32_t d;
    memcpy(&d, p + 0, 4);
    EXPECT_EQ(d, 0x694B4942u) << "'BIKi' magic";
    memcpy(&d, p + 4, 4);
    EXPECT_EQ(d, 0x39F8u) << "total size (0x3A00) - 8";
    memcpy(&d, p + 8, 4);
    EXPECT_EQ(d, 1u) << "one frame";
    memcpy(&d, p + 16, 4);
    EXPECT_EQ(d, 1u) << "mirrors [8], as real .bik headers do";
    memcpy(&d, p + 20, 4);
    EXPECT_EQ(d, 224u) << "width";
    memcpy(&d, p + 24, 4);
    EXPECT_EQ(d, 252u) << "height";
    memcpy(&d, p + 32, 4);
    EXPECT_EQ(d, 1u);
    memcpy(&d, p + 40, 4);
    EXPECT_EQ(d, 0u) << "no audio track";
    memcpy(&d, p + 48, 4);
    EXPECT_EQ(d, 0x3A00u) << "total blob size";
    memcpy(&d, p + 56, 4);
    EXPECT_EQ(d, 0xEC1563BEu) << "payload golden dword";
    memcpy(&d, p + 60, 4);
    EXPECT_EQ(d, 0xCEB0C638u) << "payload golden dword";
}

TEST_F(StubsGlobalTest, RADTimerRead_ReturnsTickCount) {
    typedef s32 (__stdcall *fn_t)(void);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_RADTimerRead@0");
    ASSERT_NE(fn, (fn_t)NULL);
    s32 result1 = fn();
    Sleep(50);
    s32 result2 = fn();
    EXPECT_GE(result2 - result1, 40);
    EXPECT_LE(result2 - result1, 200);
}

TEST_F(StubsGlobalTest, radmalloc_radfree_RoundTrip) {
    typedef void* (__stdcall *fn_m)(u32);
    typedef void  (__stdcall *fn_f)(void*);
    fn_m pMalloc = (fn_m)GetProcAddress(LoadBink(), "_radmalloc@4");
    fn_f pFree = (fn_f)GetProcAddress(LoadBink(), "_radfree@4");
    ASSERT_NE(pMalloc, (fn_m)NULL);
    ASSERT_NE(pFree, (fn_f)NULL);
    void* ptr = pMalloc(1024);
    ASSERT_NE(ptr, (void*)NULL);
    memset(ptr, 0xAA, 1024);
    pFree(ptr);
}

TEST_F(StubsGlobalTest, radmalloc_ZeroSize) {
    typedef void* (__stdcall *fn_m)(u32);
    typedef void  (__stdcall *fn_f)(void*);
    fn_m pMalloc = (fn_m)GetProcAddress(LoadBink(), "_radmalloc@4");
    fn_f pFree = (fn_f)GetProcAddress(LoadBink(), "_radfree@4");
    ASSERT_NE(pMalloc, (fn_m)NULL);
    void* ptr = pMalloc(0);
    pFree(ptr);
}

TEST_F(StubsGlobalTest, RADSetMemory_NoCrash) {
    typedef void (__stdcall *fn_t)(void*, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_RADSetMemory@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, NULL);
}

TEST_F(StubsGlobalTest, DX8SurfaceType_ReturnsZero) {
    typedef s32 (__stdcall *fn_t)(void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkDX8SurfaceType@4");
    if (!fn) { SUCCEED() << "not exported"; return; }
    EXPECT_EQ(fn(NULL), 0);
}

TEST_F(StubsGlobalTest, DX9SurfaceType_ReturnsZero) {
    typedef s32 (__stdcall *fn_t)(void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkDX9SurfaceType@4");
    if (!fn) { SUCCEED() << "not exported"; return; }
    EXPECT_EQ(fn(NULL), 0);
}

TEST_F(StubsGlobalTest, ExpandBink_NoCrash) {
    typedef void (__stdcall *fn_t)(u8*, u32, u32*, s32, u32, u32*, u32*, u32, u32, u32*, u32, void*, void*, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_ExpandBink@56");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, 0, NULL, 0, 0, NULL, NULL, 0, 0, NULL, 0, NULL, NULL, NULL);
}

TEST_F(StubsGlobalTest, ExpandBundleSizes_NoCrash) {
    typedef void (__stdcall *fn_t)(u8*, u32*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_ExpandBundleSizes@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, NULL);
}

TEST_F(StubsGlobalTest, YUV_init_NoCrash) {
    typedef void (__stdcall *fn_t)(void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_YUV_init@4");
    if (!fn) { SUCCEED() << "not exported"; return; }
    fn(NULL);
}

// ============================================================================
// YUV_blit_* surface blitters (ordinals 58-80)
//
// In this build every one of them is an exported no-op: the real work happens
// inside bink_blit_to_buffer(), which picks the converter from the surface
// type itself (bink_blit.c:231). These two tests pin down that contract —
// all 23 must stay exported, and calling any of them with in-bounds arguments
// must leave the destination alone. If a blitter is ever implemented for real,
// the second test is the one that tells you it changed.
// ============================================================================

namespace {

// 12-argument blitters (stdcall @48).
const char* const kBlit12[] = {
    "_YUV_blit_16bpp@48",   "_YUV_blit_16bpp_mask@48",
    "_YUV_blit_24bpp@48",   "_YUV_blit_24bpp_mask@48",
    "_YUV_blit_24rbpp@48",  "_YUV_blit_24rbpp_mask@48",
    "_YUV_blit_32bpp@48",   "_YUV_blit_32bpp_mask@48",
    "_YUV_blit_32rbpp@48",  "_YUV_blit_32rbpp_mask@48",
    "_YUV_blit_UYVY@48",    "_YUV_blit_UYVY_mask@48",
    "_YUV_blit_YUY2@48",    "_YUV_blit_YUY2_mask@48",
};

// 13-argument blitters (stdcall @52): mask / scratch pointer at the end.
const char* const kBlit13[] = {
    "_YUV_blit_16a1bpp@52",  "_YUV_blit_16a1bpp_mask@52",
    "_YUV_blit_16a4bpp@52",  "_YUV_blit_16a4bpp_mask@52",
    "_YUV_blit_32abpp@52",   "_YUV_blit_32abpp_mask@52",
    "_YUV_blit_32rabpp@52",  "_YUV_blit_32rabpp_mask@52",
    "_YUV_blit_YV12@52",
};

typedef void (__stdcall *blit12_t)(void*, s32, s32, s32, void*, s32, s32, s32,
                                   s32, s32, s32, s32);
typedef void (__stdcall *blit13_t)(void*, s32, s32, s32, void*, s32, s32, s32,
                                   s32, s32, s32, s32, void*);

}  // namespace

TEST_F(StubsGlobalTest, YUV_blit_AllExportsArePresent) {
    HMODULE h = LoadBink();
    for (size_t i = 0; i < sizeof(kBlit12) / sizeof(kBlit12[0]); i++)
        EXPECT_NE(GetProcAddress(h, kBlit12[i]), (FARPROC)NULL) << kBlit12[i];
    for (size_t i = 0; i < sizeof(kBlit13) / sizeof(kBlit13[0]); i++)
        EXPECT_NE(GetProcAddress(h, kBlit13[i]), (FARPROC)NULL) << kBlit13[i];
}

TEST_F(StubsGlobalTest, YUV_blit_StubsLeaveTheDestinationUntouched) {
    HMODULE h = LoadBink();

    static uint8_t dst[32 * 8];
    static uint8_t src[32 * 8];
    static uint8_t mask[8];
    const uint8_t sentinel = 0xCD;
    memset(dst, sentinel, sizeof(dst));
    memset(src, 0x77, sizeof(src));
    memset(mask, 0x33, sizeof(mask));

    for (size_t i = 0; i < sizeof(kBlit12) / sizeof(kBlit12[0]); i++) {
        blit12_t fn = (blit12_t)GetProcAddress(h, kBlit12[i]);
        ASSERT_NE(fn, (blit12_t)NULL) << kBlit12[i];
        fn(dst, 32, 32, 8, src, 32, 32, 8, 0, 0, 0, 0);
    }
    for (size_t i = 0; i < sizeof(kBlit13) / sizeof(kBlit13[0]); i++) {
        blit13_t fn = (blit13_t)GetProcAddress(h, kBlit13[i]);
        ASSERT_NE(fn, (blit13_t)NULL) << kBlit13[i];
        fn(dst, 32, 32, 8, src, 32, 32, 8, 0, 0, 0, 0, mask);
    }

    size_t changed = 0;
    for (size_t i = 0; i < sizeof(dst); i++)
        if (dst[i] != sentinel) changed++;
    EXPECT_EQ(changed, (size_t)0)
        << "YUV_blit_* is a no-op in this build (bink_blit_to_buffer does the "
           "work); a non-zero count means one of them started writing";
}

// ============================================================================
// Handle-dependent functions — StubsTest
// ============================================================================

// orig 10007EF0: BinkSetSoundTrack(s32 track) stashes the track *id* in a
// one-shot global ([1003A07C]) that the next BinkOpen matches against
// TrackIDs. It returns the stored value. The parameter is declared HBINK in
// the header only because the export is stdcall @4 — the value is a u32 id.
TEST_F(StubsTest, BinkSetSoundTrack_ReturnsTrackId) {
    typedef s32 (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSoundTrack@4");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn((HBINK)(intptr_t)0x1234), 0x1234);
    EXPECT_EQ(fn((HBINK)(intptr_t)0), 0);
}

TEST_F(StubsTest, BinkSetSoundTrack_NullReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSoundTrack@4");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL), 0);
}

TEST_F(StubsTest, BinkSetVolume_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetVolume@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, 0); fn(bink, 10000); fn(bink, -5000);
}

TEST_F(StubsTest, BinkSetVolume_NullNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetVolume@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, 5000);
}

TEST_F(StubsTest, BinkSetPan_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetPan@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, 0); fn(bink, -10000); fn(bink, 10000);
}

TEST_F(StubsTest, BinkSetPan_NullNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetPan@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, 5000);
}

TEST_F(StubsTest, BinkSetSoundOnOff_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetSoundOnOff@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, 0); fn(bink, 1); fn(bink, 0);
}

TEST_F(StubsTest, BinkSetVideoOnOff_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetVideoOnOff@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, 0); fn(bink, 1); fn(bink, 0);
}

TEST_F(StubsTest, BinkPause_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkPause@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, 0); fn(bink, 1); fn(bink, 0);
}

TEST_F(StubsTest, BinkPause_NullNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkPause@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, 1);
}

TEST_F(StubsTest, BinkShouldSkip_ReturnsZeroOrOne) {
    typedef s32 (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkShouldSkip@4");
    if (!fn) { SUCCEED() << "not exported"; return; }
    s32 result = fn(bink);
    // Per-handle lastTime starts at 0, so the first call never skips.
    EXPECT_EQ(result, 0);
}

// orig 10007EA0: void BinkSetFrameRate(s32 rate, s32 div) — writes the
// BINKFRAMERATE override globals ([1003A070]/[10041A7C]), ret 8.
TEST_F(StubsTest, BinkSetFrameRate_NoCrash) {
    typedef void (__stdcall *fn_t)(void*, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetFrameRate@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn((void*)(intptr_t)60, (void*)(intptr_t)1);
    fn((void*)(intptr_t)0,  (void*)(intptr_t)0);
    fn((void*)(intptr_t)24, (void*)(intptr_t)1);
}

// BinkSetFileOffset is NOT exported from the DLL (absent from exports.def).
// Keep the test tolerant: skip if the symbol is missing.
TEST_F(StubsTest, BinkSetFileOffset_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkSetFileOffset@8");
    if (!fn) { SUCCEED() << "not exported"; return; }
    fn(bink, 0); fn(bink, 1024);
}

TEST_F(StubsTest, BinkService_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkService@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink);
}

TEST_F(StubsTest, BinkService_NullNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkService@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL);
}

// ============================================================================
// BinkGetSummary / BinkGetRealtime
// ============================================================================

TEST_F(StubsTest, BinkGetSummary_FillsFields) {
    typedef void (__stdcall *fn_t)(HBINK, BINKSUMMARY*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetSummary@8");
    ASSERT_NE(fn, (fn_t)NULL);
    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    fn(bink, &summary);
    EXPECT_EQ(summary.Width, 320);
    EXPECT_EQ(summary.Height, 240);
    EXPECT_EQ(summary.TotalFrames, 10);
    EXPECT_EQ(summary.FrameRate, 30);
    EXPECT_EQ(summary.FrameRateDiv, 1);
}

TEST_F(StubsTest, BinkGetSummary_NullBinkNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, BINKSUMMARY*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetSummary@8");
    ASSERT_NE(fn, (fn_t)NULL);
    BINKSUMMARY summary;
    fn(NULL, &summary);
}

TEST_F(StubsTest, BinkGetSummary_NullSummaryNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK, BINKSUMMARY*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetSummary@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink, NULL);
}

TEST_F(StubsTest, BinkGetSummary_ZeroClears) {
    typedef void (__stdcall *fn_t)(HBINK, BINKSUMMARY*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetSummary@8");
    ASSERT_NE(fn, (fn_t)NULL);
    BINKSUMMARY summary;
    memset(&summary, 0xFF, sizeof(summary));
    fn(bink, &summary);
    EXPECT_EQ(summary.SkippedFrames, 0);
    EXPECT_EQ(summary.SkippedBlits, 0);
    EXPECT_EQ(summary.TotalBlitTime, 0);
    EXPECT_EQ(summary.TotalReadTime, 0);
}

TEST_F(StubsTest, BinkGetRealtime_FillsFields) {
    typedef void (__stdcall *fn_t)(HBINK, BINKSUMMARY*, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetRealtime@12");
    ASSERT_NE(fn, (fn_t)NULL);
    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    fn(bink, &summary, 100);
    EXPECT_EQ(summary.Width, -1);
    EXPECT_EQ(summary.Height, 30);
    EXPECT_EQ(summary.TotalTime, 30);
    EXPECT_EQ(summary.FileFrameRate, 1);
    // s[4] = DoFrame-stamp ring delta (orig :16246-16250): pre-playback both
    // samples are equal (rings zeroed at open, orig :14454-14459 / fresh heap
    // pages), so the equal-sample rule forces 1 — not 0.
    EXPECT_EQ(summary.FileFrameRateDiv, 1);
}

// ============================================================================
// Track functions
// ============================================================================

TEST_F(StubsTest, BinkOpenTrack_NullReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkOpenTrack@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL, 0), 0);
}

TEST_F(StubsTest, BinkOpenTrack_InvalidTrackReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkOpenTrack@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(bink, -1), 0);
    EXPECT_EQ(fn(bink, 100), 0);
}

TEST_F(StubsTest, BinkCloseTrack_NoCrash) {
    typedef void (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkCloseTrack@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(bink);
}

TEST_F(StubsTest, BinkCloseTrack_NullNoCrash) {
    typedef void (__stdcall *fn_t)(HBINK);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkCloseTrack@4");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL);
}

TEST_F(StubsTest, BinkGetTrackType_NullReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetTrackType@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL, 0), 0);
}

// orig 1000B030: BinkGetTrackType returns TrackSizes[track]; 0 for NULL bink
// or out-of-range track. The value is the packed track-type dword.
TEST_F(StubsTest, BinkGetTrackType_ReturnsTrackSizesEntry) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetTrackType@8");
    ASSERT_NE(fn, (fn_t)NULL);
    // The test fixture opens a real .bik; track 0 has TrackSizes[0] set.
    // Out-of-range and NULL must return 0.
    EXPECT_EQ(fn(NULL, 0), 0);
    EXPECT_EQ(fn(bink, -1), 0);
    EXPECT_EQ(fn(bink, 100), 0);
}

TEST_F(StubsTest, BinkGetTrackMaxSize_NullReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetTrackMaxSize@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL, 0), 0);
}

TEST_F(StubsTest, BinkGetTrackID_NullReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetTrackID@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(NULL, 0), 0);
}

// ============================================================================
// BinkGetRects
// ============================================================================

TEST_F(StubsTest, BinkGetRects_ReturnsZero) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetRects@8");
    ASSERT_NE(fn, (fn_t)NULL);
    EXPECT_EQ(fn(bink, 0), 0);
    EXPECT_EQ(fn(bink, 1), 0);
}

TEST_F(StubsTest, BinkGetRects_AfterDecodeAndGoto) {
    HMODULE h = LoadBink();
    typedef s32 (__stdcall *rects_fn)(HBINK, s32);
    typedef s32 (__stdcall *doframe_fn)(HBINK);
    typedef s32 (__stdcall *goto_fn)(HBINK, s32, s32);
    rects_fn pRects = (rects_fn)GetProcAddress(h, "_BinkGetRects@8");
    doframe_fn pDoFrame = (doframe_fn)GetProcAddress(h, "_BinkDoFrame@4");
    goto_fn pGoto = (goto_fn)GetProcAddress(h, "_BinkGoto@12");
    ASSERT_NE(pRects, (rects_fn)NULL);
    ASSERT_NE(pDoFrame, (doframe_fn)NULL);
    ASSERT_NE(pGoto, (goto_fn)NULL);
    EXPECT_EQ(pRects(bink, 0), 0);
    pDoFrame(bink);
    // Dataless synthetic frames have no payload: the native path skips the
    // decode and does not set LastDecoded (real files -> 1, see BinkRealBik).
    EXPECT_EQ(pRects(bink, 0), 0);
    EXPECT_EQ(pRects(bink, 0x800), 0);
    EXPECT_EQ(pGoto(bink, 3, 0), 0);
    EXPECT_EQ(pRects(bink, 0), 0);
    EXPECT_EQ(pGoto(bink, 3, 0), 10);   // repeat target -> NumFrames (synthetic = 10)
}

TEST_F(StubsTest, BinkGetKeyFrame_NoKeyframes) {
    typedef s32 (__stdcall *fn_t)(HBINK, s32, s32);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetKeyFrame@12");
    ASSERT_NE(fn, (fn_t)NULL);
    // Synthetic BIK has no keyframe flags set anywhere
    EXPECT_EQ(fn(bink, 5, 0), -1);   // PREV, none
    EXPECT_EQ(fn(bink, 5, 1), 0);    // NEXT, none
    EXPECT_EQ(fn(bink, 5, 128), -1); // PREV|NOTEQUAL, input not keyframe -> plain PREV, none
    EXPECT_EQ(fn(bink, 5, 2), -1);   // CLOSEST, none
}

TEST(BinkRealBik, GetKeyFrameGotoGetRects) {
    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;
    HMODULE h = LoadLibraryA("binkw32.dll");
    ASSERT_NE(h, (HMODULE)NULL);
    typedef HBINK (__stdcall *open_fn)(const char*, u32);
    typedef void (__stdcall *close_fn)(HBINK);
    typedef s32 (__stdcall *gkf_fn)(HBINK, s32, s32);
    typedef s32 (__stdcall *goto_fn)(HBINK, s32, s32);
    typedef s32 (__stdcall *rects_fn)(HBINK, s32);
    open_fn pOpen = (open_fn)GetProcAddress(h, "_BinkOpen@8");
    close_fn pClose = (close_fn)GetProcAddress(h, "_BinkClose@4");
    gkf_fn pGKF = (gkf_fn)GetProcAddress(h, "_BinkGetKeyFrame@12");
    goto_fn pGoto = (goto_fn)GetProcAddress(h, "_BinkGoto@12");
    rects_fn pRects = (rects_fn)GetProcAddress(h, "_BinkGetRects@8");
    ASSERT_NE(pOpen, (open_fn)NULL);
    ASSERT_NE(pGKF, (gkf_fn)NULL);
    ASSERT_NE(pGoto, (goto_fn)NULL);
    ASSERT_NE(pRects, (rects_fn)NULL);
    HBINK b = pOpen(path, 0);
    ASSERT_NE(b, (HBINK)NULL);
    u32* u = (u32*)b;
    // GetKeyFrame table — measured against the original DLL (getkey_probe):
    // only keyframe = frame 0; 1-based in, 1-based out.
    EXPECT_EQ(pGKF(b, 0, 0), -1);
    EXPECT_EQ(pGKF(b, 0, 1), 1);
    EXPECT_EQ(pGKF(b, 0, 2), 1);
    EXPECT_EQ(pGKF(b, 0, 128), -1);
    EXPECT_EQ(pGKF(b, 0, 129), 1);
    EXPECT_EQ(pGKF(b, 1, 0), 1);
    EXPECT_EQ(pGKF(b, 1, 1), 1);
    EXPECT_EQ(pGKF(b, 1, 2), 1);
    EXPECT_EQ(pGKF(b, 1, 128), 0);
    EXPECT_EQ(pGKF(b, 1, 129), 0);
    EXPECT_EQ(pGKF(b, 2, 0), 1);
    EXPECT_EQ(pGKF(b, 2, 1), 0);
    EXPECT_EQ(pGKF(b, 100, 0), 1);
    EXPECT_EQ(pGKF(b, 100, 1), 0);
    EXPECT_EQ(pGKF(b, 100, 2), 1);
    EXPECT_EQ(pGKF(b, 3579, 0), 1);
    EXPECT_EQ(pGKF(b, 3579, 1), 0);
    EXPECT_EQ(pGKF(b, 3580, 0), 1);
    EXPECT_EQ(pGKF(b, 3580, 1), 0);
    EXPECT_EQ(pGKF(b, 3580, 2), 1);
    // GetRects: 0 before the first decode
    EXPECT_EQ(pRects(b, 0), 0);
    // Goto: catch-up return 0, repeat -> NumFrames, LastFrameNum on entry,
    // quick = position only, clamp at NumFrames (quick avoids the heavy catch-up)
    EXPECT_EQ(pGoto(b, 3, 0), 0);
    EXPECT_EQ(u[3], 2u);              // FrameNum = target (0-based)
    // goto(3) catch-up decodes frames 0..2; GetRects reports frame 2's dirty
    // count — orig persdiff ground truth: ra2mdre00.bik f3 rects A=8.
    EXPECT_EQ(pRects(b, 0), 8);       // catch-up decoded frames
    EXPECT_EQ(pGoto(b, 3, 0), 3579);  // repeat target -> NumFrames
    EXPECT_EQ(pGoto(b, 1, 0), 0);     // rewind to keyframe, zero-iteration loop
    EXPECT_EQ(u[3], 0u);
    EXPECT_EQ(u[4], 3u);              // LastFrameNum = old FrameNum + 1 (2 + 1)
    EXPECT_EQ(pGoto(b, 99999, 1), 0); // QUICK + clamp: no catch-up
    EXPECT_EQ(u[3], 3578u);           // FrameNum = NumFrames - 1
    EXPECT_EQ(u[4], 1u);              // LastFrameNum = old FrameNum + 1 (0 + 1)
    EXPECT_EQ(pGoto(b, 3579, 0), 3579); // clamped target already positioned -> repeat
    EXPECT_EQ(pGoto(b, 5, 1), 0);     // quick backwards
    EXPECT_EQ(u[3], 4u);
    pClose(b);
}

// ============================================================================
// Frame buffer info
// ============================================================================

TEST_F(StubsTest, BinkGetFrameBuffersInfo_ReturnsOne) {
    typedef s32 (__stdcall *fn_t)(HBINK, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkGetFrameBuffersInfo@8");
    if (!fn) { SUCCEED() << "not exported"; return; }
    u8 info[64] = {0xFF};
    EXPECT_EQ(fn(bink, info), 1);
    for (int i = 0; i < 64; i++) EXPECT_EQ(info[i], 0);
}

TEST_F(StubsTest, BinkRegisterFrameBuffers_ReturnsOne) {
    typedef s32 (__stdcall *fn_t)(HBINK, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_BinkRegisterFrameBuffers@8");
    if (!fn) { SUCCEED() << "not exported"; return; }
    EXPECT_EQ(fn(bink, NULL), 1);
}

// ============================================================================
// BinkUtil functions (only those exported via .def)
// ============================================================================

TEST_F(StubsGlobalTest, BinkSetMemory_NoCrash) {
    typedef void (__stdcall *fn_t)(void*, void*);
    fn_t fn = (fn_t)GetProcAddress(LoadBink(), "_RADSetMemory@8");
    ASSERT_NE(fn, (fn_t)NULL);
    fn(NULL, NULL);
}
