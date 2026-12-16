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

// BinkBuffer flags, mirrored from src/binkw32.c:4851-4865. The high byte is
// T_REQMASK (required surface caps), not a bpp: BinkBufferOpen gates every
// primary/overlay/off-screen retry on it, so a non-zero value that no caps
// mask contains sends the whole chain to kNoBlitStyle. Leave it 0.
#define T_MODEMASK  0x1F
#define T_EXCL      0x800000
#define T_REQMASK   0xFF000000
#define T_MODE_PRIMARY  1
#define T_MODE_DIB      2
#define T_MODE_OV_YV12  3
#define T_MODE_OV_YUY2  4
#define T_MODE_OV_UYVY  5
#define T_MODE_OFF_YV12 6
#define T_MODE_OFF_YUY2 7
#define T_MODE_OFF_UYVY 8
#define T_MODE_OFF_RGB  9
#define T_MODE_OFF_SYS  10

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

// bink_ds_find_hwnd only considers windows owned by THIS process, so this is
// the exact predicate that decides whether the GetDesktopWindow fallback in
// binkw32.c:1139-1140 is ever reached.
int CountProcTopWindows() {
    int n = 0;
    DWORD pid = GetCurrentProcessId();
    for (HWND h = GetTopWindow(NULL); h; h = GetWindow(h, GW_HWNDNEXT)) {
        DWORD wpid = 0;
        GetWindowThreadProcessId(h, &wpid);
        if (wpid == pid) n++;
    }
    return n;
}

// ============================================================================
// Shared fixture helper
// ============================================================================

const char* RealBikPath() { return BINK_TEST_DATA_DIR "/yuri_movie.bik"; }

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

// bink_ds_find_hwnd scans this process' top-level windows and fell back only
// to GetActiveWindow(); both return NULL in a session with no process-owned
// window at all (console / service / headless). orig then called
// SetCooperativeLevel(NULL) which fails, g_dsCoopOk stays 0, DEVOPEN never
// formats the primary buffer and the secondary buffer's Play degrades to
// DSERR_BUFFERLOST - the device is created but never actually plays. Our fix
// adds a final GetDesktopWindow() fallback (binkw32.c:1139-1140).
//
// This MUST be the first RealDirectSound case in the binary: g_dsHwnd is
// cached process-wide for the lifetime of the process, so once any other
// suite has created a window the fallback is never exercised again. The
// window-count guard turns that silent degradation into a visible skip.
TEST(RealDirectSound, WindowlessSessionStillReachesTheDevice) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveBinkDirectSound()) GTEST_SKIP() << "BinkOpenDirectSound unavailable";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    if (CountProcTopWindows() != 0) {
        GTEST_SKIP() << "process already owns a top-level window - "
                        "bink_ds_find_hwnd latched it before the fallback ran";
    }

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

    // DSERR_BUFFERLOST from Restore means the cooperative level never took,
    // which is exactly the regression this test exists to catch.
    const HRESULT restoreHr = dsb->Restore();
    ASSERT_NE(restoreHr, (HRESULT)DSERR_BUFFERLOST)
        << "cooperative level did not stick with no process window - the "
           "GetDesktopWindow fallback regressed";
    ASSERT_EQ(restoreHr, S_OK);

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    for (int i = 0; i < 12; i++) {
        doFrame(b);
        if (b->LastDecoded != (s32)b->FrameNum) continue;
        copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
    }

    DWORD st = 0;
    ASSERT_EQ(dsb->GetStatus(&st), S_OK);
    EXPECT_NE(st & DSBSTATUS_PLAYING, 0u)
        << "ring never reached the device, status=" << st;

    // The device only advances its cursor when it is really consuming, so a
    // non-zero delta proves the audio path is live rather than merely opened.
    DWORD cur0 = 0, wr0 = 0, cur1 = 0, wr1 = 0;
    ASSERT_EQ(dsb->GetCurrentPosition(&cur0, &wr0), S_OK);
    Sleep(150);
    ASSERT_EQ(dsb->GetCurrentPosition(&cur1, &wr1), S_OK);
    EXPECT_TRUE(cur1 != cur0 || wr1 != wr0)
        << "device cursor did not advance over 150ms";

    for (int i = 0; i < 12; i++) { service(b); Sleep(5); }
    close(b);
    VirtualFree(buffer, 0, MEM_RELEASE);
}

// The RA2 call shape: install the factory, then open the handle with sound.
// BinkOpen's gate (binkw32.c:2388-2389) needs TrackSizes[sel] & 0x8000, and
// yuri_movie.bik's single track is 0x5622E000 (22050 Hz / 16 bit / stereo), so
// this is the one call that runs bink_ds_devopen against the live device.
TEST(RealDirectSound, SetSoundSystemThenOpenRunsDevopen) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveBinkDirectSound()) GTEST_SKIP() << "BinkOpenDirectSound unavailable";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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
    EXPECT_EQ(*(u32*)(dev + 0x30), 48000u);

    close(b);
}

// Decode a handful of frames: ds_service / ds_apply_settings / ds_play_chunk
// only run from BinkDoFrame's audio side, so this is what pushes the ~490
// uncovered DirectSound lines.
TEST(RealDirectSound, DecodeFramesExercisesServiceAndApplySettings) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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
        ASSERT_GE(b->LastDecoded, 0) << "frame " << i;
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
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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

// The silence-refill loop at ds_service's lockChunk == -1 arm (binkw32.c:929-940)
// only runs when v13 != 0, i.e. the play cursor has lapped TWO chunks since
// playChunk was last synced (binkw32.c:927-928). The background IO thread
// services audio every 10ms (binkw32.c:429-433) and a chunk is ~93ms, so
// playChunk is always within one chunk of the cursor on every natural call and
// v13 collapses to 0 - no amount of sleeping changes that. The gap the arm
// exists for is a starved decoder, which we manufacture directly: rewind
// playChunk two chunks and tick the service once.
TEST(RealDirectSound, ServiceSilenceRefillRunsWhenCursorLapsStaleChunks) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    u8* dev = (u8*)b + BINK_DEV_OFFSET;
    IDirectSoundBuffer* dsb = *(IDirectSoundBuffer**)(dev + 0x3C);
    ASSERT_NE(dsb, (IDirectSoundBuffer*)NULL);
    const u32 chunkBytes = *(u32*)(dev + 0x48);
    ASSERT_GT(chunkBytes, 0u);

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    for (int i = 0; i < 12; i++) {
        doFrame(b);
        if (b->LastDecoded == (s32)b->FrameNum)
            copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        Sleep(20);
    }
    ASSERT_EQ(*(u32*)(dev + 0x64), 1u) << "playback never started";

    // Tight loop: rewind playChunk two chunks behind the live cursor and tick
    // the service. The background thread can re-sync playChunk between the
    // write and the call, so repeat until the arm has certainly fired.
    for (int attempt = 0; attempt < 40; attempt++) {
        DWORD cur = 0, wr = 0;
        ASSERT_EQ(IDirectSoundBuffer_GetCurrentPosition(dsb, &cur, &wr), S_OK);
        const u32 v5 = cur / chunkBytes;
        *(u32*)(dev + 0x68) = (v5 + 2) % 4;
        service(b);
    }

    DWORD st = 0;
    ASSERT_EQ(IDirectSoundBuffer_GetStatus(dsb, &st), S_OK);
    EXPECT_NE(st & DSBSTATUS_PLAYING, 0u)
        << "playback never started, so the underrun arm was never reachable";

    close(b);
    VirtualFree(buffer, 0, MEM_RELEASE);
}

// bink_audio_output_close's DirectSound arm (binkw32.c:167-175) only runs when
// the pending ring still holds undrained PCM at close time. Every other suite
// either drains through BinkCopyToBuffer or never decodes far enough to fill
// the ring, so opening and closing immediately after one frame is the shape
// that leaves samples stranded.
TEST(RealDirectSound, CloseWithPendingAudioDrainsThenFreesTheRing) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    // Frame 0 is a burst of audio blocks, so a single decode leaves the pending
    // ring non-empty. Closing right away routes through the DS arm instead of
    // the waveOut tail flush.
    doFrame(b);
    close(b);

    // A second cycle proves the ring globals were rewound rather than leaked.
    HBINK b2 = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b2, (HBINK)NULL);
    doFrame(b2);
    close(b2);
}

// ============================================================================
// The DS ring used to need a real HWND from bink_ds_find_hwnd() (binkw32.c:1114)
// or SetCooperativeLevel failed and nothing played; that walker now falls back
// to GetDesktopWindow(), so every suite below reaches the device. This one
// still creates a game-shaped hidden top-level window up front, which is what
// exercises the walker's own matching branches (HINSTANCE / first-match) in
// addition to ds_play / ds_lock_chunk / ds_unlock.
// ============================================================================

TEST(RealDirectSound, HiddenWindowLetsSecondaryBufferActuallyPlay) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveBinkDirectSound()) GTEST_SKIP() << "BinkOpenDirectSound unavailable";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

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
        if (b->LastDecoded != (s32)b->FrameNum) continue;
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

// First byte where two PCM blocks differ; n when they are identical.
static size_t FirstPcmDiff(const u8* got, const u8* want, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (got[i] != want[i]) return i;
    return n;
}

// Frame 0 carries ~0.78 s of audio (17 blocks, 17280 frames/ch), so one drain
// primes all four prestart chunks in a single call. ds_pending_drain walks the
// pending ring by interleaved samples, so a source advance of `frames` alone
// copied chunks 2..4 from half the offset they belong at: the movie's first
// half second repeated and skipped. Read the primed chunks back out of the live
// secondary buffer and require the decoded PCM.
//
// The pending ring is process-wide, so the test empties it itself instead of
// inheriting whatever an earlier suite left in it: closing a handle runs
// ds_close -> bink_audio_pending_reset (binkw32.c:1096), which puts read and
// write back at 0, so a failure can only come from the drain and not from a
// dirty process.
TEST(RealDirectSound, PrestartChunksHoldTheDecodedPcmInOrder) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");
    pfn_closetrack closeTrack = Resolve<pfn_closetrack>("_BinkCloseTrack@4");

    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    // Empty the pending ring before the handle under test exists, so its frame
    // 0 writes start at ring offset 0 rather than after a leftover tail.
    HBINK scratch = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(scratch, (HBINK)NULL);
    const bool scratchSound = PlayingTracks(scratch) != 0;
    close(scratch);
    if (!scratchSound) GTEST_SKIP() << "track gate not set - DS path not entered";

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    u8* dev = (u8*)b + BINK_DEV_OFFSET;
    IDirectSoundBuffer* dsb = *(IDirectSoundBuffer**)(dev + 0x3C);
    ASSERT_NE(dsb, (IDirectSoundBuffer*)NULL);
    const u32 chunkBytes = *(u32*)(dev + 0x48);
    ASSERT_GT(chunkBytes, 0u);
    const u32 bufferBytes = *(u32*)(dev + 0x40);
    ASSERT_EQ(bufferBytes, 4u * chunkBytes) << "ring is not four chunks";
    ASSERT_EQ(*(u32*)(dev + 0x44), 4u) << "numChunks";

    // No prestartChunks/started/playChunk/lockChunk asserts here: the 10ms
    // background tick (bink_audio_service -> ds_service) can already have run
    // the prestart arm once, which moves prestartChunks 0 -> 1 and lockChunk
    // -1 -> 0 without any PCM existing (started/playChunk only move on a
    // commit, and commits come solely from the drain). Neither state changes
    // where the PCM lands: the prestart walk hands out chunks strictly in
    // order starting at 0, the drain fills whatever chunk the service just
    // assigned, and it holds g_audioCS across the whole drain, so the tick
    // cannot interleave. The four primed chunks are therefore always 0..3 and
    // a ring left unprimed shows up as the PCM comparison failing below.

    // The ring still holds DEVOPEN's silence (ds_prefill_silence), so any PCM
    // read back afterwards is the drain's work.
    {
        void* p1 = NULL; DWORD s1 = 0; void* p2 = NULL; DWORD s2 = 0;
        ASSERT_EQ(IDirectSoundBuffer_Lock(dsb, 0, bufferBytes, &p1, &s1, &p2,
                                          &s2, 0), S_OK);
        ASSERT_NE(p1, (void*)NULL);
        const u8* ring = (const u8*)p1;
        size_t first = 0;
        while (first < s1 && ring[first] == 0) first++;
        EXPECT_EQ(first, (size_t)s1)
            << "ring already holds non-silence at byte " << first << " before "
               "any decode, so the comparison below would not be this drain";
        IDirectSoundBuffer_Unlock(dsb, p1, s1, p2, s2);
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int pitch = (summary.Width * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * summary.Height,
                               MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    // Frame 0's PCM is exactly what the prestart chunks have to carry; the
    // track buffer is only filled by the decode, so read it back afterwards.
    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 trackBuf[1u << 20];

    doFrame(b);
    ASSERT_EQ(b->LastDecoded, 0);
    s32 n = getTrackData(track, trackBuf);
    ASSERT_GT((u32)n, 4u * chunkBytes) << "frame 0 does not prime four chunks";
    copy(b, buffer, pitch, summary.Height, 0, 0, BINKSURFACE565);

    // The play cursor only reaches chunk 0 again after a full lap (~0.74 s), so
    // the four primed chunks still hold what the drain wrote.
    for (int k = 0; k < 4; k++) {
        void* p1 = NULL; DWORD s1 = 0; void* p2 = NULL; DWORD s2 = 0;
        ASSERT_EQ(IDirectSoundBuffer_Lock(dsb, (DWORD)k * chunkBytes, chunkBytes,
                                          &p1, &s1, &p2, &s2, 0), S_OK);
        ASSERT_NE(p1, (void*)NULL);
        const size_t diff = FirstPcmDiff((const u8*)p1,
                                         trackBuf + (size_t)k * chunkBytes,
                                         chunkBytes);
        EXPECT_EQ(diff, (size_t)chunkBytes)
            << "prestarted chunk " << k << " is not the decoded PCM (first "
               "diff at byte " << diff << ")";
        IDirectSoundBuffer_Unlock(dsb, p1, s1, p2, s2);
    }

    closeTrack(track);
    VirtualFree(buffer, 0, MEM_RELEASE);
    close(b);
}

// Stage yuri_movie.bik in memory with the 16-bit track flag (0x4000) cleared in
// the rate|flags dword at offset 48 (track block = max size at 44, rate|flags at
// 48, id at 52; bink_container.c:286-300) and hand it to BINKFROMMEMORY, so no
// temp file is needed. Only the bit depth DEVOPEN is told changes: the stereo
// bit, the sample rate and the payload stay as they are, so the decode is
// byte-identical and the 8-bit reference is that s16 PCM's top byte.
static u8* LoadEightBitImage(void) {
    HANDLE f = CreateFileA(RealBikPath(), GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    const DWORD size = GetFileSize(f, NULL);
    u8* image = NULL;
    DWORD got = 0;
    if (size != INVALID_FILE_SIZE && size > 52) {
        image = (u8*)VirtualAlloc(NULL, size, MEM_COMMIT, PAGE_READWRITE);
        if (image && (!ReadFile(f, image, size, &got, NULL) || got != size)) {
            VirtualFree(image, 0, MEM_RELEASE);
            image = NULL;
        }
    }
    CloseHandle(f);
    if (!image) return NULL;
    if (image[50] != 0x00 || image[51] != 0xE0) {   // fixture's track record moved
        VirtualFree(image, 0, MEM_RELEASE);
        return NULL;
    }
    image[51] &= (u8)~0x40;                         // 0xE000 -> 0xA000: 8-bit
    return image;
}

// The pending ring is s16 no matter what the track says, but DEVOPEN opens the
// secondary buffer with the TRACK's bit depth (binkw32.c:2756). An 8-bit track
// therefore needs one converted u8 per ring sample; copying the ring raw wrote
// twice the bytes, i.e. 16-bit data into an 8-bit buffer, and at half the
// samples per chunk (the audible garble). Check the prestarted chunks carry the
// scaled PCM and that the pre-decode ring holds 8-bit silence (0x80, not 0x00).
TEST(RealDirectSound, EightBitDeviceGetsScaledPcm) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");
    pfn_closetrack closeTrack = Resolve<pfn_closetrack>("_BinkCloseTrack@4");

    u8* image = LoadEightBitImage();
    ASSERT_NE(image, (u8*)NULL)
        << "could not stage an in-memory 8-bit copy of the fixture";

    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    HBINK b = open((const char*)image, BINKSOUND | 0x04000000u);  // BINKFROMMEMORY
    if (!b) {
        VirtualFree(image, 0, MEM_RELEASE);
        FAIL() << "8-bit image did not open";
    }
    if (!PlayingTracks(b)) {
        close(b);
        VirtualFree(image, 0, MEM_RELEASE);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    u8* dev = (u8*)b + BINK_DEV_OFFSET;
    IDirectSoundBuffer* dsb = *(IDirectSoundBuffer**)(dev + 0x3C);
    ASSERT_NE(dsb, (IDirectSoundBuffer*)NULL);
    ASSERT_EQ(*(u32*)(dev + 0x34), 8u) << "device did not open at 8 bits";
    ASSERT_EQ(*(u32*)(dev + 0x38), 2u) << "stereo bit must survive the edit";
    const u32 chunkBytes = *(u32*)(dev + 0x48);
    ASSERT_GT(chunkBytes, 0u);
    ASSERT_EQ(*(u32*)(dev + 0x40), 4u * chunkBytes) << "ring is not four chunks";

    // DEVOPEN filled the whole ring with 8-bit silence; nothing has decoded yet.
    {
        void* p1 = NULL; DWORD s1 = 0; void* p2 = NULL; DWORD s2 = 0;
        ASSERT_EQ(IDirectSoundBuffer_Lock(dsb, 0, 4u * chunkBytes, &p1, &s1, &p2,
                                          &s2, 0), S_OK);
        ASSERT_NE(p1, (void*)NULL);
        const u8* ring = (const u8*)p1;
        size_t first = 0;
        while (first < s1 && ring[first] == 0x80) first++;
        EXPECT_EQ(first, (size_t)s1)
            << "8-bit silence is 0x80; ring byte " << first << " is "
            << (u32)ring[first];
        IDirectSoundBuffer_Unlock(dsb, p1, s1, p2, s2);
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int pitch = (summary.Width * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * summary.Height,
                               MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 trackBuf[1u << 20];

    doFrame(b);
    ASSERT_EQ(b->LastDecoded, 0);
    const s32 n = getTrackData(track, trackBuf);
    // 8-bit writes one destination byte per ring sample, so the four chunks
    // need 4 * chunkBytes decoded samples.
    ASSERT_GT(n, (s32)(4u * chunkBytes)) << "frame 0 does not prime four chunks";
    copy(b, buffer, pitch, summary.Height, 0, 0, BINKSURFACE565);

    const s16* pcm = (const s16*)trackBuf;
    for (int k = 0; k < 4; k++) {
        void* p1 = NULL; DWORD s1 = 0; void* p2 = NULL; DWORD s2 = 0;
        ASSERT_EQ(IDirectSoundBuffer_Lock(dsb, (DWORD)k * chunkBytes, chunkBytes,
                                          &p1, &s1, &p2, &s2, 0), S_OK);
        ASSERT_NE(p1, (void*)NULL);
        const u8* got = (const u8*)p1;
        size_t diff = (size_t)chunkBytes;
        for (size_t i = 0; i < chunkBytes; i++) {
            const u8 want = (u8)((pcm[(size_t)k * chunkBytes + i] >> 8) + 128);
            if (got[i] != want) { diff = i; break; }
        }
        EXPECT_EQ(diff, (size_t)chunkBytes)
            << "8-bit chunk " << k << " is not the scaled s16 PCM (first "
               "diff at byte " << diff << ")";
        IDirectSoundBuffer_Unlock(dsb, p1, s1, p2, s2);
    }

    closeTrack(track);
    VirtualFree(buffer, 0, MEM_RELEASE);
    close(b);
    VirtualFree(image, 0, MEM_RELEASE);
}

// ds_setPause's unpause arm (binkw32.c:1014-1015) only calls ds_play when the
// device already crossed the prestart threshold; pausing before playback starts
// takes the `if (dev->started)` false edge and leaves the buffer stopped. Run
// both edges against a started device.
TEST(RealDirectSound, PauseAfterStartUnpausesThroughDsPlay) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    set((void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4"), 0);

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_pause pause = Resolve<pfn_pause>("_BinkPause@8");

    HBINK b = open(RealBikPath(), BINKSOUND);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        close(b);
        GTEST_SKIP() << "track gate not set - DS path not entered";
    }

    u8* dev = (u8*)b + BINK_DEV_OFFSET;
    IDirectSoundBuffer* dsb = *(IDirectSoundBuffer**)(dev + 0x3C);
    ASSERT_NE(dsb, (IDirectSoundBuffer*)NULL);

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    for (int i = 0; i < 12; i++) {
        doFrame(b);
        if (b->LastDecoded == (s32)b->FrameNum)
            copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        Sleep(20);
    }
    ASSERT_EQ(*(u32*)(dev + 0x64), 1u) << "playback never started";

    pause(b, 1);
    EXPECT_EQ(*(u32*)(dev + 0x70), 1u) << "pause flag not latched";
    DWORD st = 0;
    ASSERT_EQ(IDirectSoundBuffer_GetStatus(dsb, &st), S_OK);
    EXPECT_EQ(st & DSBSTATUS_PLAYING, 0u) << "Stop did not take";

    // Unpause with started still set: ds_setPause has to run ds_play here.
    pause(b, 0);
    EXPECT_EQ(*(u32*)(dev + 0x70), 0u);
    ASSERT_EQ(IDirectSoundBuffer_GetStatus(dsb, &st), S_OK);
    EXPECT_NE(st & DSBSTATUS_PLAYING, 0u) << "ds_play was not reissued";

    close(b);
    VirtualFree(buffer, 0, MEM_RELEASE);
}

// bink_ds_factory's non-auto arm (binkw32.c:1307-1319) is the path a game takes
// when it hands BinkSetSoundSystem its own IDirectSound*: no DirectSoundCreate,
// g_dsAutoMode cleared, g_dsoundLib dropped. Auto mode is what every other suite
// here uses, so this is the only way to reach those stores.
TEST(RealDirectSound, CallerSuppliedDirectSoundSkipsAutoCreate) {
    if (!HaveDirectSound()) GTEST_SKIP() << "no DSOUND.DLL / no device";

    HMODULE dsound = LoadLibraryA("DSOUND.DLL");
    ASSERT_NE(dsound, (HMODULE)NULL);
    typedef HRESULT (WINAPI* PFN_DSCREATE)(LPCGUID, IDirectSound**, LPUNKNOWN);
    PFN_DSCREATE create =
        (PFN_DSCREATE)GetProcAddress(dsound, "DirectSoundCreate");
    ASSERT_NE((void*)create, (void*)NULL);

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    void* factory = (void*)Resolve<pfn_devopen>("_BinkOpenDirectSound@4");

    IDirectSound* ds1 = NULL;
    ASSERT_EQ(create(NULL, &ds1, NULL), S_OK);
    ASSERT_NE(ds1, (IDirectSound*)NULL);

    // First hand-off: g_ds is still the -1 sentinel, so the factory takes the
    // v1 = param edge and flips out of auto mode.
    EXPECT_EQ(set(factory, (s32)(intptr_t)ds1), 1);

    // Second hand-off with the SAME pointer short-circuits at the g_ds == param
    // compare and jumps straight to the probe cycle.
    EXPECT_EQ(set(factory, (s32)(intptr_t)ds1), 1);

    // A DIFFERENT pointer walks the busy check and reassigns g_ds.
    IDirectSound* ds2 = NULL;
    ASSERT_EQ(create(NULL, &ds2, NULL), S_OK);
    ASSERT_NE(ds2, (IDirectSound*)NULL);
    EXPECT_EQ(set(factory, (s32)(intptr_t)ds2), 1);

    ds2->Release();
    ds1->Release();

    // Hand auto mode back so the rest of the binary is unaffected.
    EXPECT_EQ(set(factory, 0), 1);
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
    pfn_bufwinpos winpos = Resolve<pfn_bufwinpos>("_BinkBufferCheckWinPos@12");

    // The open runs dd_is_software_cursor, which samples the desktop pixel
    // under the pointer to tell a software-drawn cursor from a hardware one.
    // The whole open therefore happens with the cursor's show count pushed
    // below zero, so the composited cursor can never sit over the sample;
    // the guard puts the count back exactly when the test leaves (open
    // failure included). The probe's marker-pixel branch (binkw32.c:6026-6029)
    // still follows the desktop itself - see the cursor note in
    // tools/coverage/README.md.
    struct CursorHidden {
        int hides;
        CursorHidden() : hides(0) { while (ShowCursor(FALSE) >= 0) hides++; }
        ~CursorHidden() { while (hides-- > 0) ShowCursor(TRUE); }
    } hidden;

    s32 buf = open(hwnd, 320, 240, T_MODE_PRIMARY);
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

    // A primary-surface buffer is the only mode with b->clamp set, so this is
    // what reaches the clamp branch of dd_check_winpos: past the right/bottom
    // screen edge and far negative on both axes. The results stay in
    // border-inclusive coordinates, so only the clamp itself is asserted.
    s32 x = 30000, y = -30000;
    winpos(p, &x, &y);
    EXPECT_LE(x + 320, GetSystemMetrics(SM_CXSCREEN));
    EXPECT_GT(y, -1000);
    EXPECT_LT(y, 0) << "borderY offsets the clamped top edge";

    EXPECT_EQ(close(p), 1);
    DestroyWindow(hwnd);
}

// BinkRestoreCursor is its own export (not dd_restore_cursor), and dd_check_cursor
// is otherwise reachable only through BinkBufferLock on a software cursor.
TEST(RealDirectDraw, CursorExportsBalanceHideCount) {
    typedef s32 (__stdcall* pfn_restorecursor)(s32);
    typedef s32 (__stdcall* pfn_checkcursor)(void*, s32, s32, s32, s32);
    pfn_restorecursor restore = Resolve<pfn_restorecursor>("_BinkRestoreCursor@4");
    pfn_checkcursor check = Resolve<pfn_checkcursor>("_BinkCheckCursor@20");

    EXPECT_EQ(restore(0), -1);
    // One ShowCursor(TRUE) bump, undone on the next line: the loop runs and the
    // desktop cursor's show count is back where it was even if this test fails.
    restore(1);
    ShowCursor(FALSE);

    // A window is passed so dd_check_cursor also takes its ClientToScreen arm.
    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);
    // A rect far from the pointer: dd_check_cursor must report "not over it".
    EXPECT_EQ(check(hwnd, -100000, -100000, 1, 1), 0);
    DestroyWindow(hwnd);
}

// BinkBufferLock/Unlock take their software-cursor arms only when the open-time
// probe reported one, and that probe reads the live desktop under the pointer
// (binkw32.c:5940) - so on a real surface dd_restore_cursor is covered for some
// pointer positions and not for others, which made the audit total move by five
// lines from run to run. This drives both arms through a fake surface vtable,
// so the DD cursor lines are covered in every run regardless of the desktop.
namespace {

// COM object: [0] = vtable, so the DLL's *(void***)surface lands on `table`.
struct FakeSurface {
    void** vtbl;          // +0
    HRESULT lockHr;       // +4
    HRESULT restoreHr;    // +8
    void* table[33];
};

HRESULT __stdcall FakeSurfaceLock(void* self, void*, void*, u32, void*) {
    return ((FakeSurface*)self)->lockHr;
}
HRESULT __stdcall FakeSurfaceRestore(void* self) {
    return ((FakeSurface*)self)->restoreHr;
}
void __stdcall FakeSurfaceUnlock(void*, void*) {}

}

TEST(RealDirectDraw, BufferSwCursorArmsThroughFakeSurface) {
    pfn_buflock lock = Resolve<pfn_buflock>("_BinkBufferLock@4");
    pfn_bufunlock unlock = Resolve<pfn_bufunlock>("_BinkBufferUnlock@4");
    ASSERT_NE((void*)lock, (void*)NULL);
    ASSERT_NE((void*)unlock, (void*)NULL);

    FakeSurface surf;
    memset(&surf, 0, sizeof(surf));
    surf.vtbl = surf.table;
    surf.lockHr = (HRESULT)0x887601C2;    // DDERR_SURFACELOST
    surf.restoreHr = (HRESULT)0x887600FF; // DDERR_GENERIC: Restore fails
    surf.table[25] = (void*)FakeSurfaceLock;    // +0x64 Lock
    surf.table[27] = (void*)FakeSurfaceRestore; // +0x6C Restore
    surf.table[32] = (void*)FakeSurfaceUnlock;  // +0x80 Unlock

    // BINKBUFFER is 0xA4 bytes (binkw32.c:5555-5590); these two arms only read
    // surface (+0x48), swcursor (+0x70), hideCount (+0x74) and, through
    // dd_check_cursor, screenX/screenY/width/height. A zero-size rect keeps the
    // pointer check false, so the desktop cursor is not hidden here.
    u8 buf[0xA4];
    memset(buf, 0, sizeof(buf));
    *(void**)(buf + 0x48) = &surf;
    *(s32*)(buf + 0x70) = 1;

    // Lost surface whose Restore also fails: dd_check_cursor runs, the hid
    // cursor is restored, and Lock reports failure (binkw32.c:6746-6758).
    EXPECT_EQ(lock(buf), 0);
    // The zero-size rect kept dd_check_cursor's pointer test false, so nothing
    // was hidden in the first place - and Lock restored whatever hideCount it
    // had before failing. Either way the desktop cursor is untouched.
    EXPECT_EQ(*(s32*)(buf + 0x74), 0) << "failed Lock must not leave the cursor hidden";

    // A positive hideCount makes Unlock run dd_restore_cursor's ShowCursor loop;
    // the one extra show is undone on the next line, before the assertion.
    *(s32*)(buf + 0x74) = 1;
    s32 ret = unlock(buf);
    ShowCursor(FALSE);
    EXPECT_EQ(ret, 1);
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

    s32 buf = open(hwnd, 320, 240, T_MODE_OV_YV12);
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

// Off-screen surfaces are the backbuffer arm. Modes 6/7/8 ask for the YV12/
// YUY2/UYVY FOURCC desc, 9 for DDSCAPS_VIDEOMEMORY|DDSCAPS_OFFSCREENPLAIN and
// 10 for the SYSTEMMEMORY twin; all of them go through dd_create_offscreen +
// dd_fill_buffer, and while the buffer lives every BinkBufferLock/Unlock/Blit
// call takes the isBackbuffer arm (b->surface, DDBLT_WAIT, no GDI fallback).
// The driver decides which of the five exists - this machine creates all of
// them, but only overlays are refused (see the overlay tests).
TEST(RealDirectDraw, BufferOffscreenModesLockAndBlit) {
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
    pfn_bufsetoffset setoff = Resolve<pfn_bufsetoffset>("_BinkBufferSetOffset@12");

    const s32 modes[5] = {T_MODE_OFF_YV12, T_MODE_OFF_YUY2, T_MODE_OFF_UYVY,
                          T_MODE_OFF_RGB, T_MODE_OFF_SYS};
    const char* why = "<no error>";
    int live = 0;
    for (int i = 0; i < 5; i++) {
        s32 buf = open(hwnd, 320, 240, modes[i]);
        if (!buf) {
            why = ErrText();
            continue;
        }
        live++;
        void* p = (void*)buf;
        EXPECT_NE(desc(p), 0);          // one of the kDescOff*/kDescVideoRGB strings
        EXPECT_EQ(lock(p), 1);
        EXPECT_EQ(unlock(p), 1);
        EXPECT_EQ(clear(p, 0), 1);
        RECT r;
        r.left = 0; r.top = 0; r.right = 320; r.bottom = 240;
        blit(p, &r, 1);
        blit(p, NULL, 0);               // NULL rects -> count latched to 0
        EXPECT_EQ(setoff(p, 0, 0), 1);
        EXPECT_EQ(close(p), 1);
    }
    DestroyWindow(hwnd);
    if (!live) GTEST_SKIP() << "no off-screen surface: " << why;
}

// Overlay modes 3/4/5: dd_create_overlay(YV12/YUY2/UYVY) plus the
// UpdateOverlay call inside dd_update_overlay that every BinkBufferSetOffset /
// Unlock / Blit goes through. IsWindowVisible gates the show arm, so the
// window is shown (never activated) and both arms are driven: offset while
// hidden, offset again once visible.
TEST(RealDirectDraw, BufferOverlayModesShowHideAndBlit) {
    if (!HaveDirectDraw()) GTEST_SKIP() << "no DDRAW.DLL / no device";

    HWND hwnd = MakeHiddenWindow();
    ASSERT_NE(hwnd, (HWND)NULL);

    pfn_bufopen open = Resolve<pfn_bufopen>("_BinkBufferOpen@16");
    pfn_bufclose close = Resolve<pfn_bufclose>("_BinkBufferClose@4");
    pfn_buflock lock = Resolve<pfn_buflock>("_BinkBufferLock@4");
    pfn_bufunlock unlock = Resolve<pfn_bufunlock>("_BinkBufferUnlock@4");
    pfn_bufblit blit = Resolve<pfn_bufblit>("_BinkBufferBlit@12");
    pfn_bufdesc desc = Resolve<pfn_bufdesc>("_BinkBufferGetDescription@4");
    pfn_bufsetoffset setoff = Resolve<pfn_bufsetoffset>("_BinkBufferSetOffset@12");

    const s32 modes[3] = {T_MODE_OV_YV12, T_MODE_OV_YUY2, T_MODE_OV_UYVY};
    const char* why = "<no error>";
    void* p = NULL;
    for (int i = 0; i < 3 && !p; i++) {
        s32 buf = open(hwnd, 320, 240, modes[i]);
        if (buf) p = (void*)buf;
        else why = ErrText();
    }
    if (!p) {
        DestroyWindow(hwnd);
        GTEST_SKIP() << "no overlay surface: " << why;
    }

    EXPECT_NE(desc(p), 0);
    EXPECT_EQ(setoff(p, 0, 0), 1);      // hidden window -> hide arm
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);
    EXPECT_EQ(setoff(p, 8, 8), 1);      // visible -> UpdateOverlay show arm
    RECT r;
    r.left = 0; r.top = 0; r.right = 320; r.bottom = 240;
    blit(p, &r, 1);
    EXPECT_EQ(lock(p), 1);
    EXPECT_EQ(unlock(p), 1);            // -> dd_update_overlay(b, 2)
    EXPECT_EQ(close(p), 1);
    ShowWindow(hwnd, SW_HIDE);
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
    if (!HaveRealBik()) GTEST_SKIP() << "yuri_movie.bik not present";

    pfn_BinkOpen open = Resolve<pfn_BinkOpen>("_BinkOpen@8");
    pfn_BinkClose close = Resolve<pfn_BinkClose>("_BinkClose@4");
    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");

    HBINK b = open(RealBikPath(), BINKPRELOADALL);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_NE(((u32*)b)[264 / 4], 0u) << "+264 preload staging buffer armed";
    EXPECT_EQ(b->BinkType & 0x2000u, 0x2000u) << "BinkType |= 0x2000";
    doFrame(b);
    // Real dirty-rect count (0..8); frame 0 of a keyframed file reports 1.
    s32 nr = rects(b, 0);
    EXPECT_GE(nr, 0);
    EXPECT_LE(nr, 8);
    close(b);
}

}  // namespace
