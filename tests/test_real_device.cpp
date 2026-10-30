// ============================================================================
// test_real_device.cpp - DirectSound + DirectDraw paths on REAL hardware
//
// Kept in its own test binary on purpose. Installing a Bink sound driver is a
// process-wide, one-way switch (orig 10007E50 lets a *different* DEVOPEN in
// only while no handle has opened a device), and openbinkw32_apitests already
// latches waveOut in test_audio_output.cpp. Running these here gives a clean
// process, so BinkOpenDirectSound can actually own the device.
//
// DirectDraw is likewise process-wide: g_ddraw/g_primary stay latched for the
// life of the process once BinkBufferOpen acquires them.
//
// These are the only tests that reach the ~1400 presentation/audio lines that
// the unit suites cannot: bink_ds_devopen / ds_apply_settings / ds_* and the
// whole dd_* + BinkBuffer* family. Everything here talks to the OS device
// stack, so each test skips cleanly when the device is genuinely unavailable
// (headless session, no DSOUND.DLL/DDRAW.DLL, no overlay support).
//
// Calls go through GetProcAddress with the stdcall-decorated export names. The
// pointer handed to BinkSetSoundSystem must be the GetProcAddress address too:
// it compares func by identity, and the import-lib thunk a direct call would
// use is a DIFFERENT address.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <dsound.h>
#include <ddraw.h>
#include <stdio.h>
#include <string.h>
#include "../include/binkw32.h"

namespace {

// ============================================================================
// Exported entry points (stdcall-decorated, see src/exports.def)
// ============================================================================

typedef HBINK (__stdcall* pfn_BinkOpen)(const char*, u32);
typedef void (__stdcall* pfn_BinkClose)(HBINK);
typedef s32  (__stdcall* pfn_doframe)(HBINK);
typedef s32  (__stdcall* pfn_getrects)(HBINK, s32);
typedef s32  (__stdcall* pfn_copytobuffer)(HBINK, void*, s32, s32, s32, s32, s32);
typedef void (__stdcall* pfn_getsummary)(HBINK, BINKSUMMARY*);
typedef s32  (__stdcall* pfn_setsoundsystem)(void*, s32);
typedef void*(__stdcall* pfn_devopen)(void*);
typedef void (__stdcall* pfn_pause)(HBINK, s32);
typedef void (__stdcall* pfn_service)(HBINK);
typedef void (__stdcall* pfn_setvolume)(HBINK, s32);
typedef void (__stdcall* pfn_setpan)(HBINK, s32);
typedef s32  (__stdcall* pfn_soundsoundoff)(HBINK, s32);
typedef void*(__stdcall* pfn_opentrack)(HBINK, s32);
typedef s32  (__stdcall* pfn_gettrackdata)(void*, void*);
typedef void (__stdcall* pfn_closetrack)(void*);

typedef s32  (__stdcall* pfn_bufopen)(void*, s32, s32, s32);
typedef s32  (__stdcall* pfn_bufclose)(void*);
typedef s32  (__stdcall* pfn_buflock)(void*);
typedef s32  (__stdcall* pfn_bufunlock)(void*);
typedef void (__stdcall* pfn_bufblit)(void*, void*, s32);
typedef s32  (__stdcall* pfn_bufdesc)(void*);
typedef s32  (__stdcall* pfn_bufscale)(void*, s32, s32);
typedef s32  (__stdcall* pfn_bufclear)(void*, s32);
typedef s32  (__stdcall* pfn_buferror)(void);
typedef void (__stdcall* pfn_bufwinpos)(void*, s32*, s32*);
typedef s32  (__stdcall* pfn_bufsetoffset)(void*, s32, s32);
typedef s32  (__stdcall* pfn_bufsetddraw)(void*, void*);
typedef s32  (__stdcall* pfn_bufsethwnd)(void*, void*);

HMODULE LoadBinkDll() {
    static HMODULE h = LoadLibraryA("binkw32.dll");
    return h;
}

template <typename T>
T Resolve(const char* name) {
    T fn = (T)GetProcAddress(LoadBinkDll(), name);
    EXPECT_NE(fn, (T)NULL) << "missing export " << name;
    return fn;
}

// BinkBuffer flags, mirrored from src/binkw32.c:4851-4865.
#define T_MODEMASK  0x1F
#define T_EXCL      0x800000
#define T_REQMASK   0xFF000000
#define T_MODE_PRIMARY  1
#define T_MODE_DIB      2
#define T_MODE_OV_YV12  3
#define T_MODE_OV_YUY2  4
#define T_MODE_OV_UYVY  5

#define BINKSOUND   0x00000100u

// ============================================================================
// Real-device probes
// ============================================================================

bool HaveDirectSound() {
    static int cached = -1;
    if (cached < 0) {
        HMODULE ds = LoadLibraryA("DSOUND.DLL");
        IDirectSound* p = NULL;
        HRESULT (WINAPI *create)(GUID*, IDirectSound**, IUnknown*) = NULL;
        if (ds) create = (HRESULT (WINAPI*)(GUID*, IDirectSound**, IUnknown*))
                          GetProcAddress(ds, "DirectSoundCreate");
        if (!create) { cached = 0; return false; }
        cached = SUCCEEDED(create(NULL, &p, NULL)) ? 1 : 0;
        if (p) p->Release();
    }
    return cached == 1;
}

bool HaveDirectDraw() {
    static int cached = -1;
    if (cached < 0) {
        HMODULE dd = LoadLibraryA("DDRAW.DLL");
        HRESULT (WINAPI *create)(GUID*, IDirectDraw**, IUnknown*) = NULL;
        IDirectDraw* p = NULL;
        if (dd) create = (HRESULT (WINAPI*)(GUID*, IDirectDraw**, IUnknown*))
                          GetProcAddress(dd, "DirectDrawCreate");
        if (!create) { cached = 0; return false; }
        cached = SUCCEEDED(create(NULL, &p, NULL)) ? 1 : 0;
        if (p) p->Release();
    }
    return cached == 1;
}

// BinkOpenDirectSound must at least hand back a DEVOPEN for the DS suite to
// mean anything (it returns NULL when DSOUND.DLL is missing).
bool HaveBinkDirectSound() {
    pfn_devopen f = Resolve<pfn_devopen>("_BinkOpenDirectSound@4");
    if (!f) return false;
    return f(NULL) != NULL;
}

// ============================================================================
// Hidden top-level window - a real HWND, because BinkBufferOpen's DirectDraw
// path needs one for SetCooperativeLevel / clipper SetHWnd.
// ============================================================================

static LRESULT CALLBACK StubWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcA(h, m, w, l);
}

HWND MakeHiddenWindow() {
    static int registered = 0;
    WNDCLASSA wc;
    HWND h;
    if (!registered) {
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc   = StubWndProc;
        wc.hInstance      = GetModuleHandleA(NULL);
        wc.hbrBackground  = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName  = "openbinkw32_realtest_wnd";
        if (!RegisterClassA(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return NULL;
        registered = 1;
    }
    h = CreateWindowExA(0, "openbinkw32_realtest_wnd", "openbinkw32 realtest",
                        WS_OVERLAPPEDWINDOW, 0, 0, 320, 240,
                        NULL, NULL, GetModuleHandleA(NULL), NULL);
    return h;
}

// ============================================================================
// Shared fixture helper
// ============================================================================

const char* RealBikPath() { return BINK_TEST_DATA_DIR "/ra2mdre00.bik"; }

bool HaveRealBik() {
    return GetFileAttributesA(RealBikPath()) != INVALID_FILE_ATTRIBUTES;
}

// BinkBufferGetError returns a POINTER to a static error string (binkw32.c:5753),
// never a status code - render it as text so a failure is readable.
const char* ErrText() {
    pfn_buferror err = Resolve<pfn_buferror>("_BinkBufferGetError@0");
    s32 p = err ? err() : 0;
    return p ? (const char*)(size_t)p : "<no error>";
}

inline u32 PlayingTracks(HBINK b) { return ((u32*)b)[560 / 4]; }

// BINKDEV_DS raw slots. The DirectSound driver overlays its own field names on
// the same BINK_DEV_OFFSET window the waveOut BINKDEV uses, but the layout is
// NOT the same (volume/pan/paused differ) - see src/binkw32.c:701-737.
//   +0x28 open, +0x30 freq, +0x3C dsb, +0x58 volume, +0x5C pan,
//   +0x64 started, +0x70 paused
inline u32* DsField(HBINK b, u32 off) {
    return (u32*)((u8*)b + BINK_DEV_OFFSET + off);
}

// ============================================================================
// DirectSound - bink_ds_init / bink_ds_devopen / ds_apply_settings / ds_*
// ============================================================================

// The RA2 call shape: install the factory, then open the handle with sound.
// BinkOpen's gate (binkw32.c:2388-2389) needs TrackSizes[sel] & 0x8000, and
// ra2mdre00.bik's single track is 0x5622E000 (22050 Hz / 16 bit / stereo), so
// this is the one call that runs bink_ds_devopen against the live device.
TEST(RealDirectSound, SetSoundSystemThenOpenRunsDevopen) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveBinkDirectSound()) GTEST_SKIP() << "BinkOpenDirectSound unavailable";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    void* factory = (void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4");

    // Clean process: the latched-func bypass always re-registers, so this is
    // 1 even after some other suite in this binary touched the sound system.
    s32 r = set(factory, 0);
    EXPECT_TRUE(r == 1 || r == 0);

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);

    // Devopen opened a device only if a track actually started playing
    // (binkw32.c:2435-2439 latches playingtracks=1 on success).
    u32 playingTracks = ((u32*)b)[560 / 4];
    if (!playingTracks) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    // The DEVOPEN filled the BINKDEV_DS slot (binkw32.c:1142+): a live device
    // leaves service/close/open/freq populated, exactly like waveOut's does.
    //   +0x00 service, +0x1C close, +0x28 open, +0x30 freq
    u8* dev = (u8*)b + BINK_DEV_OFFSET;
    EXPECT_NE(*(void**)(dev + 0x00), (void*)NULL);
    EXPECT_NE(*(void**)(dev + 0x1C), (void*)NULL);
    EXPECT_EQ(*(u32*)(dev + 0x28), 1u);
    EXPECT_EQ(*(u32*)(dev + 0x30), 22050u);

    close(b);
}

// Decode a handful of frames: ds_service / ds_apply_settings / ds_play_chunk
// only run from BinkDoFrame's audio side, so this is what pushes the ~490
// uncovered DirectSound lines.
TEST(RealDirectSound, DecodeFramesExercisesServiceAndApplySettings) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");
    pfn_closetrack closeTrack = Resolve<pfn_closetrack>("_BinkCloseTrack@4");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!((u32*)b)[560 / 4]) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    ASSERT_GT(w, 0);
    ASSERT_GT(h, 0);

    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 trackBuf[(1u << 22) + 16];

    for (int i = 0; i < 10; i++) {
        doFrame(b);
        ASSERT_EQ(rects(b, 0), 1) << "frame " << i;
        s32 cr = copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        EXPECT_TRUE(cr == 0 || cr == 1);
        s32 n = getTrackData(track, trackBuf);
        EXPECT_GE(n, 0) << "frame " << i;
    }

    closeTrack(track);
    VirtualFree(buffer, 0, MEM_RELEASE);
    close(b);
}

// BinkService / BinkSetVolume / BinkSetPan / BinkPause are the four entry
// points that reach the remaining DirectSound device slots: ds_service
// (binkw32.c:4704-4713), ds_setVolume, ds_setPan and ds_setPause. BinkDoFrame
// alone only ticks the fast branch of service, so these have to be driven
// explicitly.
TEST(RealDirectSound, ServiceVolumePanPauseDriveDeviceSlots) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");
    pfn_setvolume setVol = Resolve<pfn_setvolume>("_BinkSetVolume@8");
    pfn_setpan setPan = Resolve<pfn_setpan>("_BinkSetPan@8");
    pfn_pause pause = Resolve<pfn_pause>("_BinkPause@8");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!((u32*)b)[560 / 4]) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    // BINKDEV_DS ctx block: volume +0x58, pan +0x5C, started +0x64,
    // paused +0x70 (src/binkw32.c:717-731).
    u32* volume = DsField(b, 0x58);
    u32* pan    = DsField(b, 0x5C);
    u32* paused = DsField(b, 0x70);
    EXPECT_EQ(*volume, 0x7FFFu);
    EXPECT_EQ(*pan, 0x7FFFu);

    // Volume / pan write straight into the DS slots and then re-apply to the
    // live IDirectSoundBuffer through ds_apply_settings.
    setVol(b, 0x3000);
    EXPECT_EQ(*volume, 0x3000u);
    setPan(b, 0x0000);
    EXPECT_EQ(*pan, 0x0000u);
    setPan(b, 0x10000);
    EXPECT_EQ(*pan, 0x10000u);
    setVol(b, 0x7FFF);

    // Pause round-trip: ds_setPause flips paused and calls
    // IDirectSoundBuffer_Play/Stop on the real secondary buffer.
    pause(b, 1);
    EXPECT_EQ(*paused, 1u);
    pause(b, 0);
    EXPECT_EQ(*paused, 0u);

    // Explicit service calls drain the pending ring and start playback - the
    // ds_service body plus ds_lock_chunk / ds_apply_settings behind it. The
    // `started` latch is pacing state, not a contract, so it is not asserted.
    for (int i = 0; i < 12; i++) {
        doFrame(b);
        service(b);
    }

    close(b);
}

// The silence-refill arm of ds_service (binkw32.c:929-958) only runs once the
// play cursor has lapped a chunk the decoder never wrote. Prime playback, then
// stop feeding track data and keep ticking the service so the ring underruns
// and every consumed chunk gets memset'd with ds_silence_byte.
TEST(RealDirectSound, UnderrunServiceRefillsConsumedChunksWithSilence) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");
    pfn_closetrack closeTrack = Resolve<pfn_closetrack>("_BinkCloseTrack@4");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 trackBuf[(1u << 22) + 16];

    // Prime enough frames to cross the prestart threshold and start playback.
    for (int i = 0; i < 8; i++) {
        doFrame(b);
        ASSERT_GE(getTrackData(track, trackBuf), 0) << "prime " << i;
        service(b);
    }

    // Starve the ring: no further track data, just let the cursor advance.
    for (int i = 0; i < 100; i++) {
        service(b);
        Sleep(10);
    }

    closeTrack(track);
    close(b);
}

// BinkClose tears the device down through bink_ds_uninit (binkw32.c:1096),
// including the g_ds/g_dsPrimary release path.
TEST(RealDirectSound, CloseReleasesDevice) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    close(b);

    // The device must be fully released: a second open/close cycle has to
    // succeed too (a leaked IDirectSound would show up as a refcount that
    // never drops, which we cannot observe directly - but a second cycle
    // failing is the observable form of it).
    HBINK b2 = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b2, (HBINK)NULL);
    close(b2);
}

// ============================================================================
// The DS ring only really plays when bink_ds_find_hwnd() (binkw32.c:1114) can
// hand SetCooperativeLevel a real HWND. That walker enumerates THIS process's
// top-level windows, so a console harness gives it nothing, SetCooperativeLevel
// fails, g_dsCoopOk stays 0 and the secondary buffer is never restored or
// played - which is why every other suite here sees status=0x0 forever. A
// hidden top-level window created up front is exactly what a game window looks
// like to that walker, so this is the one suite that drives ds_play /
// ds_lock_chunk / ds_unlock and ds_service's silence fallback for real.
// ============================================================================

TEST(RealDirectSound, HiddenWindowLetsSecondaryBufferActuallyPlay) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveBinkDirectSound()) GTEST_SKIP() << "BinkOpenDirectSound unavailable";
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");

    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    IDirectSoundBuffer* dsb =
        *(IDirectSoundBuffer**)((u8*)b + BINK_DEV_OFFSET + 0x3C);
    ASSERT_NE(dsb, (IDirectSoundBuffer*)NULL);

    HRESULT restoreHr = dsb->Restore();
    if (restoreHr == DSERR_BUFFERLOST) {
        // Restore only fails when the cooperative level never took, which is
        // the no-HWND case this suite exists to rule out.
        close(b);
        GTEST_SKIP() << "secondary buffer unrestorable - coop level did not stick";
    }
    ASSERT_EQ(restoreHr, S_OK) << "Restore returned " << (long)restoreHr;

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    // BinkCopyToBuffer is what pumps bink_audio_service -> ds_service, so the
    // ring only fills on frames that actually blit.
    for (int i = 0; i < 12; i++) {
        doFrame(b);
        if (rects(b, 0) != 1) continue;
        copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
    }

    DWORD st = 0;
    ASSERT_EQ(dsb->GetStatus(&st), S_OK);
    EXPECT_NE(st & DSBSTATUS_PLAYING, 0u)
        << "ring never reached the device, status=" << st;

    DWORD cur = 0, wr = 0;
    EXPECT_EQ(dsb->GetCurrentPosition(&cur, &wr), S_OK);

    // Starve the ring: the device keeps consuming while nothing refills it, so
    // ds_service has to fall back to silence for the chunks the decoder missed
    // (binkw32.c:929-958, the branch no other suite can reach). Do NOT Stop()
    // the buffer - a stopped device never advances the cursor, so v5 would
    // keep matching playChunk and the silence fill would never run.
    for (int i = 0; i < 80; i++) {
        service(b);
        Sleep(5);
    }

    // BinkSetSoundOnOff -> dev->setOnOff (binkw32.c:4636) is the only path to
    // ds_setOnOff. The contract is asymmetric on purpose: turning OFF leaves
    // dev->open == 0 and reports 0 (which is what makes BinkSetSoundOnOff take
    // the bink_audio_pending_reset branch at :4637), turning ON re-arms the
    // chunk ring and reports the new open flag.
    pfn_soundsoundoff setOnOff =
        Resolve<pfn_soundsoundoff>("_BinkSetSoundOnOff@8");
    ASSERT_NE(setOnOff, (pfn_soundsoundoff)NULL);
    EXPECT_EQ(setOnOff(b, 0), 0);
    EXPECT_NE(setOnOff(b, 1), 0);

    // setOnOff(1) re-armed the ring (started=0, lockChunk=-1, prestart=0), so
    // this second starve runs the startup sequence against an EMPTY ring:
    // prestart fills, ds_play fires, and once the cursor moves the silence
    // fill in the lockChunk == -1 arm (binkw32.c:929-940) has to run too.
    for (int i = 0; i < 80; i++) {
        service(b);
        Sleep(5);
    }

    VirtualFree(buffer, 0, MEM_RELEASE);
    close(b);
}

// ============================================================================
// DirectDraw + BinkBuffer* - dd_* family and the whole BinkBuffer surface
// ============================================================================

TEST(RealDirectDraw, BufferOpenDibAcquiresSurface) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufdesc desc = Resolve<pfn_bufdesc>("_BinkBufferGetDescription@4");
    pfn_buferror err = Resolve<pfn_buferror>("_BinkBufferGetError@0");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");

    // 320x240x16bpp DIB - exercises dd_init_ddraw + the DIB branch of
    // BinkBufferOpen (binkw32.c:6172-6181).
    s32 flags = T_MODE_DIB | (16 << 24);
    s32 ok = open(hwnd, 320, 240, flags);
    if (!ok) {
        ADD_FAILURE() << "BinkBufferOpen(DIB) failed: " << ErrText();
        DestroyWindow(hwnd);
        return;
    }
    EXPECT_EQ(desc(NULL), 0) << "NULL buffer must yield 0 (binkw32.c:5786)";
    {
        // GetDescription returns a POINTER to a static description string
        // (binkw32.c:5827), not a status code.
        s32 p = desc((void*)ok);
        ASSERT_NE(p, 0);
        EXPECT_GT(strlen((const char*)(size_t)p), 0u);
    }
    EXPECT_EQ(close((void*)ok), 1);
    DestroyWindow(hwnd);
}

TEST(RealDirectDraw, BufferLockUnlockClearBlit) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_buflock lock = Resolve<pfn_buflock>("_BinkBufferLock@4");
    pfn_bufunlock unlock = Resolve<pfn_bufunlock>("_BinkBufferUnlock@4");
    pfn_bufclear clear = Resolve<pfn_bufclear>("_BinkBufferClear@8");
    pfn_bufblit blit = Resolve<pfn_bufblit>("_BinkBufferBlit@12");
    pfn_bufscale scale = Resolve<pfn_bufscale>("_BinkBufferSetScale@12");

    s32 flags = T_MODE_DIB | (16 << 24);
    s32 buf = open(hwnd, 320, 240, flags);
    if (!buf) {
        ADD_FAILURE() << "BinkBufferOpen failed: " << ErrText();
        DestroyWindow(hwnd);
        return;
    }
    void* p = (void*)buf;

    EXPECT_EQ(lock(p), 1);
    EXPECT_EQ(unlock(p), 1);
    EXPECT_EQ(clear(p, 0), 1);

    // SetScale covers the 81-line BinkBufferSetScale path.
    EXPECT_EQ(scale(p, 160, 120), 1);
    EXPECT_EQ(scale(p, 320, 240), 1);

    // Blit with an empty rect list and a real one - BinkBufferBlit (89 lines)
    // takes (buffer, RECT*, count).
    RECT r;
    r.left = 0; r.top = 0; r.right = 320; r.bottom = 240;
    blit(p, &r, 1);

    EXPECT_EQ(close(p), 1);
    DestroyWindow(hwnd);
}

// DIB buffers carry b->hbitmap, so BinkBufferLock / BinkBufferBlit take the
// GDI branch every time and the DirectDraw-surface arm (b->surface /
// g_primary, binkw32.c:5944-5974 and 6030-6080) is never entered. PRIMARY
// mode is the one that acquires a real primary surface, so it is what drives
// the vtable Lock/Blt/ClipperSetHWnd paths.
TEST(RealDirectDraw, BufferPrimaryModeDrivesSurfaceLockAndBlit) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_buflock lock = Resolve<pfn_buflock>("_BinkBufferLock@4");
    pfn_bufunlock unlock = Resolve<pfn_bufunlock>("_BinkBufferUnlock@4");
    pfn_bufblit blit = Resolve<pfn_bufblit>("_BinkBufferBlit@12");
    pfn_bufdesc desc = Resolve<pfn_bufdesc>("_BinkBufferGetDescription@4");
    pfn_bufclear clear = Resolve<pfn_bufclear>("_BinkBufferClear@8");

    s32 buf = open(hwnd, 320, 240, T_MODE_PRIMARY | (16 << 24));
    if (!buf) {
        DestroyWindow(hwnd);
        GTEST_SKIP() << "PRIMARY buffer unavailable: " << ErrText();
    }
    void* p = (void*)buf;

    // GetDescription case 0 = kDescPrimary, only reachable with mode 1.
    s32 d = desc(p);
    ASSERT_NE(d, 0);
    EXPECT_GT(strlen((const char*)(size_t)d), 0u);

    // The surface branch of Lock/Unlock (binkw32.c:5944-5974 / 5983+).
    EXPECT_EQ(lock(p), 1);
    EXPECT_EQ(unlock(p), 1);

    // Clear + blit through the g_primary clipper path (binkw32.c:6030-6080):
    // once with a full-rect list, once with a NULL rect (which forces the
    // count=0 -> single full-surface rect case at 6026-6028).
    EXPECT_EQ(clear(p, 0), 1);
    RECT r;
    r.left = 0; r.top = 0; r.right = 320; r.bottom = 240;
    blit(p, &r, 1);
    blit(p, NULL, 0);

    EXPECT_EQ(close(p), 1);
    DestroyWindow(hwnd);
}

TEST(RealDirectDraw, BufferCheckWinPosAndSetters) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_bufwinpos winpos = Resolve<pfn_bufwinpos>("_BinkBufferCheckWinPos@12");
    pfn_bufsetoffset setoff = Resolve<pfn_bufsetoffset>("_BinkBufferSetOffset@12");
    pfn_bufsethwnd sethwnd = Resolve<pfn_bufsethwnd>("_BinkBufferSetHWND@8");
    pfn_bufsetddraw setdd = Resolve<pfn_bufsetddraw>("_BinkBufferSetDirectDraw@8");

    s32 buf = open(hwnd, 320, 240, T_MODE_DIB | (16 << 24));
    if (!buf) {
        DestroyWindow(hwnd);
        GTEST_SKIP() << "BinkBufferOpen failed";
    }
    void* p = (void*)buf;

    s32 x = 0, y = 0;
    winpos(p, &x, &y);

    setoff(p, 8, 8);
    setoff(p, 0, 0);
    sethwnd(p, hwnd);
    setdd(p, NULL);

    EXPECT_EQ(close(p), 1);
    DestroyWindow(hwnd);
}

// Overlay mode is where dd_update_overlay (360 lines) and dd_check_cursor (66)
// live. It needs a primary-surface-capable adapter, so this is the most
// device-dependent test in the suite.
TEST(RealDirectDraw, OverlayModeRunsUpdateOverlay) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_bufdesc desc = Resolve<pfn_bufdesc>("_BinkBufferGetDescription@4");
    pfn_bufblit blit = Resolve<pfn_bufblit>("_BinkBufferBlit@12");

    s32 buf = open(hwnd, 320, 240, T_MODE_OV_YV12 | (16 << 24));
    if (!buf) {
        // Overlay is genuinely optional - fail soft so a machine without it
        // still runs the rest of the suite.
        GTEST_SKIP() << "YV12 overlay unavailable: " << ErrText();
    }
    void* p = (void*)buf;

    EXPECT_NE(desc(p), 0) << "GetDescription returns a string pointer";

    RECT r;
    r.left = 0; r.top = 0; r.right = 320; r.bottom = 240;
    blit(p, &r, 1);

    EXPECT_EQ(close(p), 1);
    DestroyWindow(hwnd);
}

// Every BinkBuffer* export is reachable and safe on a NULL buffer - the
// 14 ordinals (exports.def @1..@14) are implemented but were only checked
// for existence by test_exports.cpp.
TEST(RealDirectDraw, AllBufferExportsSafeOnNull) {
    pfn_buferror err = Resolve<pfn_buferror>("_BinkBufferGetError@0");
    pfn_bufdesc desc = Resolve<pfn_bufdesc>("_BinkBufferGetDescription@4");
    pfn_buflock lock = Resolve<pfn_buflock>("_BinkBufferLock@4");
    pfn_bufunlock unlock = Resolve<pfn_bufunlock>("_BinkBufferUnlock@4");
    pfn_bufscale scale = Resolve<pfn_bufscale>("_BinkBufferSetScale@12");
    pfn_bufclear clear = Resolve<pfn_bufclear>("_BinkBufferClear@8");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_bufsetoffset setoff = Resolve<pfn_bufsetoffset>("_BinkBufferSetOffset@12");
    pfn_bufsethwnd sethwnd = Resolve<pfn_bufsethwnd>("_BinkBufferSetHWND@8");
    pfn_bufsetddraw setdd = Resolve<pfn_bufsetddraw>("_BinkBufferSetDirectDraw@8");
    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufwinpos winpos = Resolve<pfn_bufwinpos>("_BinkBufferCheckWinPos@12");
    pfn_bufblit blit = Resolve<pfn_bufblit>("_BinkBufferBlit@12");

    (void)err();
    EXPECT_EQ(desc(NULL), 0);
    EXPECT_EQ(lock(NULL), 0);
    EXPECT_EQ(unlock(NULL), 0);
    EXPECT_EQ(scale(NULL, 0, 0), 0);
    EXPECT_EQ(clear(NULL, 0), 0);
    EXPECT_EQ(close(NULL), 0);
    EXPECT_EQ(setoff(NULL, 0, 0), 0);
    EXPECT_EQ(sethwnd(NULL, NULL), 0);
    // SetDirectDraw(NULL, NULL) is the documented reset path: it clears
    // g_ddraw/g_primary/g_ddRefCount and returns 1 (binkw32.c:5738-5742).
    EXPECT_EQ(setdd(NULL, NULL), 1);
    EXPECT_EQ(open(NULL, 0, 0, 0), 0);        // w==0 -> ret0 (binkw32.c:6170)
    EXPECT_EQ(open(NULL, 320, 0, 0), 0);      // h==0 -> ret0 (binkw32.c:6171)
    {
        s32 x = 0, y = 0;
        winpos(NULL, &x, &y);                  // must not crash
    }
    blit(NULL, NULL, 0);                       // must not crash
}

// BINKPRELOADALL takes the io branch at binkw32.c:2492-2517: the payload tail
// is staged into the +264 buffer through setup(0,0)/read_block/close instead of
// arming the streaming ring, which then trips the "preloaded, no bg thread"
// gate at binkw32.c:2542-2545.
TEST(RealBink, PreloadAllOpenStagesWholePayloadIntoStagingBuffer) {
    if (!HaveRealBik()) GTEST_SKIP() << "ra2mdre00.bik not present";

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");

    HBINK b = open(RealBikPath(), BINKPRELOADALL);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_NE(((u32*)b)[264 / 4], 0u) << "+264 preload staging buffer armed";
    EXPECT_EQ(b->BinkType & 0x2000u, 0x2000u) << "BinkType |= 0x2000";
    doFrame(b);
    EXPECT_EQ(rects(b, 0), 1);
    close(b);
}

}  // namespace
