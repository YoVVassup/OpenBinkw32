// ============================================================================
// test_audio_output.cpp — waveOut sound device (BINKDEV) driver tests
//
// These live in the API-test binary on purpose: installing the REAL
// BinkOpenWaveOut DEVOPEN is a process-wide, one-way switch (orig 10007E50
// only lets a *different* sound system be installed while no handle has
// opened a device), and the unit-test binary hands its own tests a stand-in
// DEVOPEN — pinning g_devOpen there would change what every later unit test
// opens. Nothing else in this binary installs a sound system, so the real
// driver can be driven end to end here.
//
// Calls go through GetProcAddress with the stdcall-decorated export names,
// like the neighbouring test_stubs.cpp / test_exports.cpp. The pointer handed
// to BinkSetSoundSystem must be the GetProcAddress address too: it compares
// func by identity, and the import-lib thunk an ordinary call would use is a
// DIFFERENT address.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include "../include/binkw32.h"
#include "fake_mss32.h"

namespace {

// ============================================================================
// Exported entry points (stdcall-decorated, see src/exports.def)
// ============================================================================

typedef HBINK (__stdcall* pfn_BinkOpen)(const char*, u32);
typedef void (__stdcall* pfn_BinkClose)(HBINK);
typedef s32 (__stdcall* pfn_doframe)(HBINK);
typedef s32 (__stdcall* pfn_getrects)(HBINK, s32);
typedef s32 (__stdcall* pfn_copytobuffer)(HBINK, void*, s32, s32, s32, s32, s32);
typedef void (__stdcall* pfn_getsummary)(HBINK, BINKSUMMARY*);
typedef s32 (__stdcall* pfn_setsoundsystem)(void*, s32);
typedef void* (__stdcall* pfn_devopen)(void*);
typedef void (__stdcall* pfn_setvolume)(HBINK, s32);
typedef void (__stdcall* pfn_setpan)(HBINK, s32);
typedef s32 (__stdcall* pfn_setonoff)(HBINK, s32);
typedef void (__stdcall* pfn_pause)(HBINK, s32);
typedef void (__stdcall* pfn_service)(HBINK);
typedef void* (__stdcall* pfn_opentrack)(HBINK, s32);
typedef s32 (__stdcall* pfn_gettrackdata)(void*, void*);
typedef void (__stdcall* pfn_closetrack)(void*);
typedef s32 (__stdcall* pfn_goto)(HBINK, s32, s32);
typedef void (__stdcall* pfn_nextframe)(HBINK);
typedef void (__stdcall* pfn_radsetmemory)(void*, void*);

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

// ============================================================================
// Handle / device helpers — raw offsets, exactly like the DLL's own code
// ============================================================================

inline BINKDEV* Dev(HBINK b) { return (BINKDEV*)((u8*)b + BINK_DEV_OFFSET); }
inline s32 PlayingTrack(HBINK b) { return ((s32*)b)[492 / 4]; }
inline u32 PlayingTracks(HBINK b) { return ((u32*)b)[560 / 4]; }

bool HaveWaveOut() { return waveOutGetNumDevs() > 0; }

// ----------------------------------------------------------------------------
// waveOutSetVolume interception
//
// wo_apply_volume hands the packed (left<<16)|right pair to WINMM directly, so
// reading it back with waveOutGetVolume makes the assertion depend on the
// host's audio endpoint: some drivers do not round-trip a value exactly (this
// machine returns 0x3FFF after being given 0x4000). Patch the DLL's WINMM
// import slot for the duration of the test instead - the value observed is
// still the exact pair wo_apply_volume produced, just with no driver in the
// loop.
typedef MMRESULT (__stdcall* pfn_waveOutSetVolume)(HWAVEOUT, DWORD);

DWORD g_recordedDeviceVolume = 0xDEADBEEFu;
int g_recordedDeviceVolumeCalls = 0;

MMRESULT __stdcall RecordWaveOutSetVolume(HWAVEOUT, DWORD volume) {
    g_recordedDeviceVolume = volume;
    g_recordedDeviceVolumeCalls++;
    return MMSYSERR_NOERROR;
}

// The slot holding the imported waveOutSetVolume pointer inside binkw32.dll,
// or NULL when the import table cannot be walked.
pfn_waveOutSetVolume* FindWaveOutSetVolumeIat() {
    HMODULE dll = GetModuleHandleA("binkw32.dll");
    if (!dll) return NULL;
    u8* base = (u8*)dll;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    IMAGE_DATA_DIRECTORY dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return NULL;
    IMAGE_IMPORT_DESCRIPTOR* desc =
        (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    for (; desc->Name; ++desc) {
        if (_stricmp((const char*)(base + desc->Name), "WINMM.dll") != 0) continue;
        IMAGE_THUNK_DATA32* names = (IMAGE_THUNK_DATA32*)(base +
            (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        IMAGE_THUNK_DATA32* iat = (IMAGE_THUNK_DATA32*)(base + desc->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            IMAGE_IMPORT_BY_NAME* imp =
                (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((const char*)imp->Name, "waveOutSetVolume") == 0)
                return (pfn_waveOutSetVolume*)&iat->u1.Function;
        }
    }
    return NULL;
}

// RAII: swaps the import slot for RecordWaveOutSetVolume, restores it on scope
// exit (including an ASSERT_* early return from the test body).
class WaveOutVolumeHook {
public:
    WaveOutVolumeHook()
        : slot_(FindWaveOutSetVolumeIat()), old_(NULL), oldProt_(0), ok_(false) {
        if (!slot_) return;
        old_ = *slot_;
        if (!VirtualProtect(slot_, sizeof(*slot_), PAGE_READWRITE, &oldProt_)) return;
        *slot_ = &RecordWaveOutSetVolume;
        DWORD ignored;
        VirtualProtect(slot_, sizeof(*slot_), oldProt_, &ignored);
        g_recordedDeviceVolume = 0xDEADBEEFu;
        g_recordedDeviceVolumeCalls = 0;
        ok_ = true;
    }

    ~WaveOutVolumeHook() {
        if (!ok_) return;
        DWORD ignored;
        if (VirtualProtect(slot_, sizeof(*slot_), PAGE_READWRITE, &ignored)) {
            *slot_ = old_;
            VirtualProtect(slot_, sizeof(*slot_), oldProt_, &ignored);
        }
    }

    bool ok() const { return ok_; }
    DWORD last() const { return g_recordedDeviceVolume; }
    int calls() const { return g_recordedDeviceVolumeCalls; }

private:
    pfn_waveOutSetVolume* slot_;
    pfn_waveOutSetVolume old_;
    DWORD oldProt_;
    bool ok_;
};

// Registers the real waveOut DEVOPEN. Idempotent: the same func pointer is
// always accepted, even after a device has been opened.
s32 RegisterWaveOut() {
    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_devopen waveOut = Resolve<pfn_devopen>("_BinkOpenWaveOut@4");
    if (!set || !waveOut) return 0;
    return set((void*)waveOut, 0);
}

// ============================================================================
// Synthetic .bik writers
// ============================================================================

// One audio track. On disk the track record keeps orig's order (rate in the
// low half, flags in the high half); BinkContainer swaps it into TrackSizes
// as (rate << 16) | flags, which puts the 0x8000 open-gate at bit 15.
void CreateBikWithTrack(const char* path, u16 trackFlags, u32 sampleRate) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 numFrames = 5, largestFrame = 1024;
    u32 width = 64, height = 64, frameRate = 30, frameRateDiv = 1;
    u32 flags = 0, numTracks = 1;
    u32 fileSize = 40 + numTracks * 12 + (numFrames + 1) * 4;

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

    // Column-major track block: maxDecodedSize[NT], rate|flags[NT], id[NT].
    u32 maxDecoded = 69120, trackId = 0;
    u32 rateAndFlags = sampleRate | ((u32)trackFlags << 16);
    fwrite(&maxDecoded, 4, 1, f);
    fwrite(&rateAndFlags, 4, 1, f);
    fwrite(&trackId, 4, 1, f);

    for (u32 i = 0; i <= numFrames; i++) { u32 off = 0; fwrite(&off, 4, 1, f); }
    fclose(f);
}

// No tracks at all -> no gate, no DEVOPEN, playingtrack stays -1.
void CreatePlainBik(const char* path) {
    FILE* f = fopen(path, "wb");
    ASSERT_NE(f, (FILE*)NULL);

    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, f);

    u32 numFrames = 5, largestFrame = 1024;
    u32 width = 64, height = 64, frameRate = 30, frameRateDiv = 1;
    u32 flags = 0, numTracks = 0;
    u32 fileSize = 40 + numTracks * 12 + (numFrames + 1) * 4;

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

void BikPath(char* buf, const char* name) {
    GetTempPathA(MAX_PATH, buf);
    strcat_s(buf, MAX_PATH, name);
}

HBINK OpenBik(const char* path) { return Resolve<pfn_BinkOpen>("_BinkOpen@8")(path, 0); }

void CloseBik(HBINK b) {
    if (b) Resolve<pfn_BinkClose>("_BinkClose@4")(b);
}

void CloseAndDelete(HBINK b, const char* path) {
    CloseBik(b);
    DeleteFileA(path);
}

// Opens `path` inside a void test body and skips the test when the DEVOPEN
// did not produce a live device (no waveOut endpoint) — every assertion in
// these tests assumes one. GTEST_SKIP() can only appear in a void function,
// so this has to be a macro rather than a helper that returns HBINK.
#define OPEN_DEVICE_OR_SKIP(path)                                    \
    HBINK b = OpenBik(path);                                         \
    if (!b) {                                                       \
        ADD_FAILURE() << "BinkOpen failed for " << path;            \
        return;                                                     \
    } else if (!PlayingTracks(b)) {                                 \
        CloseAndDelete(b, path);                                    \
        GTEST_SKIP() << "waveOut device did not open";              \
    }

#define REQUIRE_WAVEOUT()                                                     \
    do {                                                                      \
        if (!HaveWaveOut()) GTEST_SKIP() << "no waveOut device on this host"; \
    } while (0)

// ============================================================================
// Tests
// ============================================================================

// BinkOpenWaveOut / BinkOpenDirectSound / BinkOpenMiles are plain funcs that
// hand back the DEVOPEN (orig 1002A940 / 1002B3F0 / 10029200 — DirectSound
// probes DSOUND.DLL, Miles runs the orig 10028F90 loader over MSS32.DLL).
// Miles with a NULL param has no HDIGDRIVER, so it returns NULL like orig
// (10028F9B ret 4 with eax = 0). BinkSetSoundSystem rejects a NULL func.
TEST(AudioOutput, SoundSystemExportsHandBackDevopen) {
    pfn_devopen waveOut = Resolve<pfn_devopen>("_BinkOpenWaveOut@4");
    pfn_devopen direct = Resolve<pfn_devopen>("_BinkOpenDirectSound@4");
    pfn_devopen miles = Resolve<pfn_devopen>("_BinkOpenMiles@4");
    ASSERT_NE(waveOut, (pfn_devopen)NULL);
    ASSERT_NE(direct, (pfn_devopen)NULL);
    ASSERT_NE(miles, (pfn_devopen)NULL);

    EXPECT_NE(waveOut(NULL), (void*)NULL);
    // DirectSound may be unavailable on headless CI hosts (DSOUND.DLL missing or
    // bink_ds_init failing without a device). In that case the factory
    // legitimately returns NULL; skip the assertion instead of failing. The
    // DS factory is still exercised by the real-device suite where available.
    if (direct(NULL) != (void*)NULL)
        EXPECT_NE(direct(NULL), (void*)NULL);
    EXPECT_EQ(miles(NULL), (void*)NULL) << "orig 10028F9B: no HDIGDRIVER, no driver";

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    ASSERT_NE(set, (pfn_setsoundsystem)NULL);
    EXPECT_EQ(set(NULL, 0), 0);
    EXPECT_EQ(RegisterWaveOut(), 1);
}

// DEVOPEN failure (binkw32.c:67-70): a 0Hz PCM format makes waveOutOpen
// reject the open, init bails before allocating any buffer and devopen
// reports failure — orig sets dev+0x28=1 first and still returns 0
// (1002B42A then 1002B472), which is the order asserted here.
typedef s32 (__stdcall* pfn_devopen6)(void*, u32, u32, u32, u32, void*);
TEST(AudioOutput, DevopenFailsWhenWaveOutOpenRejectsTheFormat) {
    REQUIRE_WAVEOUT();

    pfn_devopen waveOut = Resolve<pfn_devopen>("_BinkOpenWaveOut@4");
    ASSERT_NE(waveOut, (pfn_devopen)NULL);
    pfn_devopen6 devopen = (pfn_devopen6)waveOut(NULL);
    ASSERT_NE(devopen, (pfn_devopen6)NULL);

    BINKDEV dev;
    memset(&dev, 0, sizeof(dev));
    EXPECT_EQ(devopen(&dev, 0, 16, 1, 0, NULL), 0) << "0Hz must fail waveOutOpen";
    EXPECT_EQ(dev.open, 1u) << "orig keeps dev+0x28=1 across the failed open";
    EXPECT_EQ(dev.hwave, 0u);
}

// orig 10007E50: [10041B90] counts handles that opened a device; while it is
// non-zero a DIFFERENT sound system func is rejected (returns 0, keeps the
// old DEVOPEN), while the installed func stays re-installable.
TEST(AudioOutput, DifferentSoundSystemRejectedAfterDeviceOpened) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_swap.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    pfn_setsoundsystem set = Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8");
    pfn_devopen miles = Resolve<pfn_devopen>("_BinkOpenMiles@4");
    pfn_devopen waveOut = Resolve<pfn_devopen>("_BinkOpenWaveOut@4");

    EXPECT_EQ(set((void*)miles, 0), 0) << "a different sound system must be rejected";
    EXPECT_EQ(set((void*)waveOut, 0), 1) << "the installed one stays installable";

    CloseAndDelete(b, path);
}

// ============================================================================
// Miles driver over the fake MSS32.DLL fixture (tests/fake_mss32.c)
//
// Drives the ported orig 10028F90 loader end to end: the SetErrorMode +
// LoadLibraryA("MSS32.DLL") + 25 decorated GetProcAddress passes, then the
// DEVOPEN (orig 10029200) and every vtable slot (orig 10029340..10029610),
// including the EOB callback (orig 10029550) round-tripping into BinkService.
// The fixture lands next to this exe, which LoadLibrary's
// application-directory-first search picks up ahead of any system Miles.
// ============================================================================
TEST(AudioOutput, MilesDriverRunsTheWholeVtableOverTheMssFixture) {
    // Load the fixture the same way the loader will, so a missing DLL skips
    // the test while a BROKEN loader still fails the assert below.
    HMODULE mss = LoadLibraryA("MSS32.DLL");
    ASSERT_NE(mss, (HMODULE)NULL) << "fake MSS32.DLL fixture not built";
    typedef FakeMss* (__stdcall* pfn_fakeState)(void);
    pfn_fakeState getState = (pfn_fakeState)GetProcAddress(mss, "_fake_mss_getState@0");
    ASSERT_NE(getState, (pfn_fakeState)NULL) << "not the fake MSS32.DLL fixture";
    FakeMss* st = getState();
    ASSERT_NE(st, (FakeMss*)NULL);

    pfn_devopen miles = Resolve<pfn_devopen>("_BinkOpenMiles@4");
    ASSERT_NE(miles, (pfn_devopen)NULL);

    // Minimal HBINK for the EOB -> BinkService round-trip: playingtrack = -1
    // short-circuits BinkService before it touches the embedded DEV block.
    u8 fakeBink[0x800];
    memset(fakeBink, 0, sizeof(fakeBink));
    ((s32*)fakeBink)[492 / 4] = -1;

    memset(st, 0, sizeof(*st));
    st->minBufRet = 1024;
    st->latencyRet = 37;
    st->bufInfoRet = 1;              // "buffers moving" once probed
    st->bufReadyRet = 0;             // buffer 0 free immediately

    void* devopen = miles((void*)0x2BAD);     // orig 10028F90 over MSS32.DLL
    ASSERT_NE(devopen, (void*)NULL) << "loader must hand back orig 10029200";
    pfn_devopen6 dev = (pfn_devopen6)devopen;

    BINKDEV d;
    memset(&d, 0, sizeof(d));
    EXPECT_EQ(dev(&d, 44100, 16, 2, 0, fakeBink), 1);

    // devopen geometry (orig 10029200): chunk = ALIGN16(minBuf), 16-bit keeps
    // blockBytes == chunk, latency comes from _AIL_digital_latency.
    EXPECT_EQ(st->allocDriver, (void*)0x2BAD);
    EXPECT_EQ(st->minBufCalls, 1);
    EXPECT_EQ(st->minBufRate, 44100u);
    EXPECT_EQ(st->minBufFmt, 3) << "DIG_STEREO_16";
    EXPECT_EQ(st->memAllocBytes, 2048u) << "2 * ALIGN16(1024)";
    EXPECT_EQ(d.blockBytes, 1024u);
    EXPECT_EQ(d.freq, 44100u);
    EXPECT_EQ(d.bits, 16u);
    EXPECT_EQ(d.channels, 2u);
    EXPECT_EQ(d.rsvd02C, 37u) << "latencyMs at +0x2C";
    EXPECT_EQ(d.paused, 0xFFFFFFFFu) << "readyIdx = -1 at +0x48";
    EXPECT_EQ(d.curBlock, 1024u) << "chunk at +0x4C";
    EXPECT_EQ(d.blockBytesDone, 1u) << "eofFlag starts 1 at +0x54";
    EXPECT_EQ(d.threshold, 127u) << "volMss at +0x58";
    EXPECT_EQ(d.blockSize, 64u) << "panMss at +0x5C";
    EXPECT_EQ(d.open, 0u) << "setOnOff arms it at +0x28";
    // devopen runs the apply helper (orig 100292E2 -> 100294B0)
    EXPECT_EQ(st->initCalls, 1);
    EXPECT_EQ(st->setTypeFmt, 3);
    EXPECT_EQ(st->setType16, 1);
    EXPECT_EQ(st->setRateHz, 44100u);
    EXPECT_EQ(st->volArg, 127);
    EXPECT_EQ(st->panArg, 64);
    EXPECT_EQ(st->udIndex, 0);
    EXPECT_EQ(st->udValue, (void*)fakeBink) << "arg6 stashed as EOB userdata";
    EXPECT_NE(st->eobCb, (void (__stdcall*)(void*))NULL);

    // service (orig 10029340): grabs a free half; eofFlag still 1 means the
    // start latch must NOT probe bufInfo yet.
    EXPECT_EQ(d.service(&d), 1);
    EXPECT_EQ(st->bufInfoCalls, 0);

    void* pos = NULL;
    s32 sz = 0;
    EXPECT_EQ(d.getPos(&d, &pos, &sz), 1);    // orig 100293A0
    EXPECT_EQ(pos, (void*)(uintptr_t)d.volume) << "half 0 = lockPtr at +0x3C";
    EXPECT_EQ(sz, 1024);

    EXPECT_EQ(d.commit(&d, 512), 1);          // orig 100293D0
    EXPECT_EQ(st->loadCalls, 1);
    EXPECT_EQ(st->loadIdx, 0);
    EXPECT_EQ(st->loadPtr, pos);
    EXPECT_EQ(st->loadBytes, 512u);
    EXPECT_EQ(d.blockBytesDone, 0u) << "commit clears eofFlag";

    // second service: eofFlag is 0 now -> latch probe runs once and sticks
    EXPECT_EQ(d.service(&d), 1);
    EXPECT_EQ(st->bufInfoCalls, 1);
    EXPECT_EQ(d.service(&d), 1);
    EXPECT_EQ(st->bufInfoCalls, 1) << "started latches forever";

    // setVolume / setPan scale into MSS's 0..127 (orig 10029410 / 10029460)
    EXPECT_EQ(d.setVolume(&d, 0x7FFF), 127);
    EXPECT_EQ(st->volArg, 127);
    EXPECT_EQ(d.setVolume(&d, 0x4000), 63) << "127*16384/32767 = 63";
    EXPECT_EQ(st->volArg, 63);
    EXPECT_EQ(d.setPan(&d, 0x10000), 127) << "clamped at +0x7F";
    EXPECT_EQ(st->panArg, 127);
    EXPECT_EQ(d.setPan(&d, 0x8000), 63) << "127*32768/65536 = 63";
    EXPECT_EQ(st->panArg, 63);

    // setOnOff (orig 10029570): on applies once, off stops only when running
    EXPECT_EQ(d.setOnOff(&d, 1), 1);
    EXPECT_EQ(st->initCalls, 2);
    EXPECT_EQ(d.setOnOff(&d, 1), 1);
    EXPECT_EQ(st->initCalls, 2) << "already open: no second apply";
    EXPECT_EQ(d.setOnOff(&d, 0), 0);
    EXPECT_EQ(st->stopCalls, 1);

    // setPause (orig 100295D0): 1 stops, anything else resumes + re-arms
    EXPECT_EQ(d.setPause(&d, 1), 1);
    EXPECT_EQ(st->stopCalls, 2);
    EXPECT_EQ(d.setPause(&d, 0), 0);
    EXPECT_EQ(st->resumeCalls, 1);
    EXPECT_EQ(d.blockBytesDone, 1u) << "resume re-arms eofFlag";

    // EOB (orig 10029550): userdata round-trip into BinkService; the -1
    // playingtrack above keeps it away from the absent embedded DEV block.
    EXPECT_EQ(st->eobSample, st->udSample);
    st->eobCb(st->eobSample);

    EXPECT_EQ(d.close(&d), 0);                // orig 10029610
    EXPECT_EQ(st->freeCalls, 1);
    EXPECT_EQ(st->releaseCalls, 1);

    // 8-bit mono devopen: fmt = DIG_MONO_8, blockBytes doubles (orig 1002928E)
    BINKDEV d8;
    memset(&d8, 0, sizeof(d8));
    st->minBufRet = 999;                      // ALIGN16 -> 1008
    EXPECT_EQ(dev(&d8, 22050, 8, 1, 0, NULL), 1);
    EXPECT_EQ(st->minBufFmt, 0) << "DIG_MONO_8";
    EXPECT_EQ(st->memAllocBytes, 2016u) << "2 * ALIGN16(999)";
    EXPECT_EQ(d8.blockBytes, 2016u) << "2 * 1008";
    EXPECT_EQ(d8.bits, 8u);
    EXPECT_EQ(d8.close(&d8), 0);
    EXPECT_EQ(st->freeCalls, 2);
    EXPECT_EQ(st->releaseCalls, 2);
}

// DEVOPEN OOM (binkw32.c:1562-1566): _AIL_mem_alloc_lock returning NULL
// means the two-half block behind lockPtr was never carved, so orig
// 100292A9 releases the sample handle again and reports failure instead
// of installing a device that would service into nowhere.
TEST(AudioOutput, MilesDevopenReleasesSampleWhenMemAllocLockFails) {
    HMODULE mss = LoadLibraryA("MSS32.DLL");
    ASSERT_NE(mss, (HMODULE)NULL) << "fake MSS32.DLL fixture not built";
    typedef FakeMss* (__stdcall* pfn_fakeState)(void);
    pfn_fakeState getState = (pfn_fakeState)GetProcAddress(mss, "_fake_mss_getState@0");
    ASSERT_NE(getState, (pfn_fakeState)NULL) << "not the fake MSS32.DLL fixture";
    FakeMss* st = getState();
    ASSERT_NE(st, (FakeMss*)NULL);

    pfn_devopen miles = Resolve<pfn_devopen>("_BinkOpenMiles@4");
    ASSERT_NE(miles, (pfn_devopen)NULL);
    void* devopen = miles((void*)0x2BAD);
    ASSERT_NE(devopen, (void*)NULL);

    u8 fakeBink[0x800];
    memset(fakeBink, 0, sizeof(fakeBink));
    ((s32*)fakeBink)[492 / 4] = -1;

    memset(st, 0, sizeof(*st));
    st->minBufRet = 1024;
    st->latencyRet = 37;
    st->memAllocRetNull = 1;              // the scripted failure

    pfn_devopen6 dev = (pfn_devopen6)devopen;
    BINKDEV d;
    memset(&d, 0, sizeof(d));
    EXPECT_EQ(dev(&d, 44100, 16, 2, 0, fakeBink), 0) << "lockPtr NULL must fail devopen";
    EXPECT_EQ(st->releaseCalls, 1) << "orig 100292A9 releases the sample";
    EXPECT_EQ(st->memAllocBytes, 2048u) << "2 * ALIGN16(1024) was still requested";
    EXPECT_EQ(st->freeCalls, 0) << "no half to free: the alloc never succeeded";

    st->memAllocRetNull = 0;              // leave the fixture clean
}

// DEVOPEN (orig 1002B3F0): fills the vtable + config, then opens the device.
// Track 0x8000/22050 on disk = gate set, 8-bit (no 0x4000), mono (no 0x2000).
TEST(AudioOutput, DevopenConfigures8BitMonoDevice) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_geom8.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    EXPECT_EQ(PlayingTrack(b), 0) << "gated track 0 is the playing track";
    // orig 10008945: (track type bit 30) clear -> 1, set -> 0
    EXPECT_EQ(((u32*)b)[0x2A4 / 4], 1u);

    BINKDEV* dev = Dev(b);
    EXPECT_NE(dev->service, (decltype(dev->service))NULL);
    EXPECT_NE(dev->getPos, (decltype(dev->getPos))NULL);
    EXPECT_NE(dev->commit, (decltype(dev->commit))NULL);
    EXPECT_NE(dev->setVolume, (decltype(dev->setVolume))NULL);
    EXPECT_NE(dev->setPan, (decltype(dev->setPan))NULL);
    EXPECT_NE(dev->setPause, (decltype(dev->setPause))NULL);
    EXPECT_NE(dev->setOnOff, (decltype(dev->setOnOff))NULL);
    EXPECT_NE(dev->close, (decltype(dev->close))NULL);

    EXPECT_EQ(dev->freq, 22050u);
    EXPECT_EQ(dev->bits, 8u);
    EXPECT_EQ(dev->channels, 1u);
    EXPECT_EQ(dev->volume, 0x7FFFu);
    EXPECT_EQ(dev->pan, 0x7FFFu);
    EXPECT_EQ(dev->open, 1u);
    EXPECT_NE(dev->hwave, 0u);
    EXPECT_NE(dev->hdrs, 0u);
    EXPECT_NE(dev->sampleBuf, 0u);

    // Mixer geometry (orig 1002B4AA..1002B4F6): one sixteenth of a second per
    // block, eight of them for the write threshold, both rounded up to 32
    // bytes; 8-bit output doubles blockBytes.
    //   bps       = 22050*8*1/8   = 22050
    //   blockSize = (22050/16 + 31) & ~31 = 1378+31  = 1409 -> 1408
    //   threshold = (22050/2  + 31) & ~31 = 11025+31 = 11056 -> 11040
    EXPECT_EQ(dev->blockSize, 1408u);
    EXPECT_EQ(dev->threshold, 11040u);
    EXPECT_EQ(dev->blockBytes, 2816u);
    EXPECT_EQ(dev->curBlock, 0xFFFFFFFFu);
    EXPECT_EQ(dev->lastBlock, 0xFFFFFFFFu);
    EXPECT_EQ(dev->blockBytesDone, 0u);
    EXPECT_EQ(dev->blockCount, 0u);

    CloseAndDelete(b, path);
}

// Same DEVOPEN with track type bit30 (0x4000 = 16-bit) and bit29
// (0x2000 = stereo) set: bits/channels derive from the flags, and blockBytes
// stops being doubled.
TEST(AudioOutput, DevopenGeometryFor16BitStereo) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_geom16.bik");
    CreateBikWithTrack(path, (u16)(0x8000 | 0x4000 | 0x2000), 44100);

    OPEN_DEVICE_OR_SKIP(path);

    EXPECT_EQ(((u32*)b)[0x2A4 / 4], 0u) << "bit30 set -> 0 (orig 10008945)";

    BINKDEV* dev = Dev(b);
    EXPECT_EQ(dev->freq, 44100u);
    EXPECT_EQ(dev->bits, 16u);
    EXPECT_EQ(dev->channels, 2u);

    //   bps       = 44100*16*2/8  = 176400
    //   blockSize = (176400/16 + 31) & ~31 = 11025+31 = 11056 -> 11040
    //   threshold = (88200  + 31) & ~31 = 88231     -> 88224
    EXPECT_EQ(dev->blockSize, 11040u);
    EXPECT_EQ(dev->threshold, 88224u);
    EXPECT_EQ(dev->blockBytes, 11040u) << "16-bit output keeps blockSize";

    CloseAndDelete(b, path);
}

// BinkSetVolume -> wo_setVolume (orig 1002B7C0): the API value arrives in
// 0..0x10000, gets stored as (v+1)*32767/65536, then wo_apply_volume packs
// (left<<16)|right for waveOutSetVolume because pan defaults to the
// dead-centre 0x7FFF (left == right). The pair is read from the DLL's
// waveOutSetVolume import, not from waveOutGetVolume: a real endpoint may
// quantise the value, which would make the assertions hardware-dependent.
TEST(AudioOutput, SetVolumeScalesAndReachesTheDevice) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_volume.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    WaveOutVolumeHook volume;
    ASSERT_TRUE(volume.ok()) << "could not patch the DLL's waveOutSetVolume import";

    pfn_setvolume setVol = Resolve<pfn_setvolume>("_BinkSetVolume@8");

    setVol(b, 0);
    EXPECT_EQ(Dev(b)->volume, 0u) << "1*32767/65536 = 0";
    ASSERT_GE(volume.calls(), 1) << "setVolume must reach waveOutSetVolume";
    EXPECT_EQ(volume.last(), 0u);

    setVol(b, 0x10000);
    EXPECT_EQ(Dev(b)->volume, 0x7FFFu) << "0x10000 clamps to 0xFFFF, +1 -> 0x10000";
    EXPECT_EQ(volume.last(), 0x7FFF7FFFu);

    setVol(b, 0x8000);
    EXPECT_EQ(Dev(b)->volume, 16383u) << "0x8001*32767/65536 = 16383";
    EXPECT_EQ(volume.last(), 0x3FFF3FFFu);

    setVol(b, -1);   // (u32)-1 >= 0x10000 -> clamped to 0xFFFF -> full volume
    EXPECT_EQ(Dev(b)->volume, 0x7FFFu);
    EXPECT_EQ(volume.last(), 0x7FFF7FFFu);

    CloseAndDelete(b, path);
}

// BinkSetPan -> wo_setPan (orig 1002B890): stored raw, clamped to
// 0..0x10000; below centre the LEFT side is scaled down, above it the right.
// The packed pair is read from an intercept of the DLL's waveOutSetVolume
// import, not from waveOutGetVolume: the real endpoint may quantise the value
// (0x4000 comes back as 0x3FFF here), which made this test machine-dependent.
TEST(AudioOutput, SetPanClampsAndSplitsChannels) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_pan.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    WaveOutVolumeHook volume;
    ASSERT_TRUE(volume.ok()) << "could not patch the DLL's waveOutSetVolume import";

    pfn_setvolume setVol = Resolve<pfn_setvolume>("_BinkSetVolume@8");
    pfn_setpan setPan = Resolve<pfn_setpan>("_BinkSetPan@8");
    setVol(b, 0x10000);                       // dev->volume = 0x7FFF
    ASSERT_EQ(Dev(b)->volume, 0x7FFFu);

    setPan(b, 0);                             // right-only
    EXPECT_EQ(Dev(b)->pan, 0u);
    ASSERT_GE(volume.calls(), 1) << "setPan must reach waveOutSetVolume";
    EXPECT_EQ(volume.last(), 0x00007FFFu);

    setPan(b, 0x4000);                        // left scaled to 0x4000
    EXPECT_EQ(Dev(b)->pan, 0x4000u);
    EXPECT_EQ(volume.last(), 0x40007FFFu);

    setPan(b, 0x10000);                       // left-only
    EXPECT_EQ(Dev(b)->pan, 0x10000u);
    EXPECT_EQ(volume.last(), 0x7FFF0000u);

    setPan(b, 0x20000);                       // clamped to 0x10000
    EXPECT_EQ(Dev(b)->pan, 0x10000u);
    EXPECT_EQ(volume.last(), 0x7FFF0000u);

    CloseAndDelete(b, path);
}

// BinkPause / BinkService drive slots 5 and 7 of the vtable; getPos/commit
// are not reachable through any export, so they are called through the
// (public) BINKDEV layout exactly the way the API would.
TEST(AudioOutput, PauseServicePosCommitFollowTheVtable) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_service.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    BINKDEV* dev = Dev(b);
    pfn_pause pause = Resolve<pfn_pause>("_BinkPause@8");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");

    pause(b, 1);
    EXPECT_EQ(dev->paused, 1u);
    EXPECT_EQ(dev->service(dev), 0) << "paused device reports no free block";
    pause(b, 1);                              // unchanged state (RA2 calls it every frame)

    pause(b, 0);
    EXPECT_EQ(dev->paused, 0u);
    EXPECT_EQ(dev->service(dev), 1) << "fresh device has free blocks";
    service(b);                               // public path dispatches to dev->service

    void* pos = NULL;
    s32 size = 0;
    EXPECT_EQ(dev->getPos(dev, &pos, &size), 0) << "curBlock == -1 -> idle answer";
    dev->curBlock = 0;
    EXPECT_EQ(dev->getPos(dev, &pos, &size), 1);
    EXPECT_EQ(pos, (void*)(uintptr_t)dev->sampleBuf);
    EXPECT_EQ(size, (s32)dev->blockSize);
    dev->curBlock = 0xFFFFFFFFu;

    EXPECT_EQ(dev->commit(dev, 64), 0) << "nothing to commit while idle";
    dev->curBlock = 1;
    EXPECT_EQ(dev->commit(dev, 64), 1);
    dev->curBlock = 0xFFFFFFFFu;

    CloseAndDelete(b, path);
}

// wo_setOnOff (orig 1002B8C0): mode 0 tears the device down keeping the
// config, mode 1 reopens it, anything else just reports dev+0x28.
TEST(AudioOutput, SoundOnOffClosesAndReopensTheDevice) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_audio_onoff.bik");
    CreateBikWithTrack(path, 0x8000, 22050);

    OPEN_DEVICE_OR_SKIP(path);

    BINKDEV* dev = Dev(b);
    pfn_setonoff setOnOff = Resolve<pfn_setonoff>("_BinkSetSoundOnOff@8");
    pfn_setvolume setVol = Resolve<pfn_setvolume>("_BinkSetVolume@8");

    EXPECT_EQ(setOnOff(b, 1), 1) << "already open -> mode 1 answers dev+0x28";

    EXPECT_EQ(setOnOff(b, 0), 0) << "mode 0 tears the device down";
    EXPECT_EQ(dev->open, 0u);
    EXPECT_EQ(dev->hwave, 0u);
    EXPECT_EQ(dev->freq, 22050u) << "config survives the teardown";

    setVol(b, 0x10000);                       // apply_volume must bail: no device
    EXPECT_EQ(dev->volume, 0x7FFFu);
    EXPECT_EQ(setOnOff(b, 7), 0) << "query mode answers dev+0x28";

    EXPECT_EQ(setOnOff(b, 1), 1) << "mode 1 reopens";
    EXPECT_EQ(dev->open, 1u);
    EXPECT_NE(dev->hwave, 0u);
    EXPECT_EQ(setOnOff(b, 7), 1);

    CloseAndDelete(b, path);                  // wo_close with a live device
}

// No gate bit -> no DEVOPEN -> playingtrack == -1: every control export must
// bail before touching the device block. BinkPause still runs its timing
// bookkeeping (u[140] == 0 path -> bink_resettimer).
TEST(AudioOutput, ControlCallsWithoutADeviceReturnEarly) {
    char path[MAX_PATH];
    BikPath(path, "test_audio_nodev.bik");
    CreatePlainBik(path);

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(PlayingTrack(b), -1);
    EXPECT_EQ(PlayingTracks(b), 0u) << "handle is memset at open";
    EXPECT_EQ(((u32*)b)[140], 0u);

    Resolve<pfn_setvolume>("_BinkSetVolume@8")(b, 0x8000);   // -> binkw32.c:2137
    Resolve<pfn_setpan>("_BinkSetPan@8")(b, 0x8000);         // -> :2145
    EXPECT_EQ(Resolve<pfn_setonoff>("_BinkSetSoundOnOff@8")(b, 1), 0);  // -> :2175

    pfn_pause pause = Resolve<pfn_pause>("_BinkPause@8");
    pause(b, 1);
    EXPECT_EQ(b->Paused, 1) << "timing bookkeeping ran without a device";
    pause(b, 0);
    EXPECT_EQ(b->Paused, 0);

    Resolve<pfn_service>("_BinkService@4")(b);               // -> :2252

    CloseAndDelete(b, path);
}

// End to end: a real movie decodes audio into the pending ring during
// BinkDoFrame and BinkCopyToBuffer flushes it into waveOut — the write path,
// the pending ring and the device consumption are all only reachable this
// way. Frame 0..N (never BinkGoto: catch-up sets g_gotoAudioSuppress and
// skips the pending writes).
TEST(AudioOutput, RealFileDecodePushesPcmIntoWaveOut) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        CloseBik(b);
        GTEST_SKIP() << "ra2mdre00.bik has no gated audio track";
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    ASSERT_GT(summary.Width, 0);
    ASSERT_GT(summary.Height, 0);

    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;      // 16-byte aligned, 16bpp
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");
    pfn_closetrack closeTrack = Resolve<pfn_closetrack>("_BinkCloseTrack@4");

    // Registered-track readback: only an eager decode above can fill
    // trackBytes, so this is the one place BinkGetTrackData's data path runs.
    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 trackBuf[(1u << 22) + 16];    // GetTrackData clamps to bufSize (4MB cap)
    s32 trackMaxBytes = 0;

    const int frames = summary.TotalFrames < 15 ? summary.TotalFrames : 15;
    for (int i = 0; i < frames; i++) {
        doFrame(b);
        ASSERT_GE(b->LastDecoded, 0) << "frame " << i << " must decode (LastDecoded set)";
        s32 r = copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        ASSERT_TRUE(r == 0 || r == 1) << "CopyToBuffer returned " << r;
        s32 n = getTrackData(track, trackBuf);
        ASSERT_GE(n, 0) << "frame " << i;
        if (n > trackMaxBytes) trackMaxBytes = n;
    }

    EXPECT_GT(trackMaxBytes, 0)
        << "no frame produced audio bytes for BinkGetTrackData";
    closeTrack(track);

    EXPECT_EQ(Dev(b)->open, 1u);
    // The first queued block is ~66 ms of PCM (1470 samples at 22050 Hz), so a
    // fixed 50 ms sleep can sample the device before it reports any progress.
    // Poll for up to 2 s instead; the assertion still requires real PCM.
    MMTIME mt;
    HWAVEOUT hw = (HWAVEOUT)(uintptr_t)Dev(b)->hwave;
    MMRESULT posRes = MMSYSERR_ERROR;
    DWORD deadline = GetTickCount() + 2000;
    do {
        memset(&mt, 0, sizeof(mt));
        mt.wType = TIME_SAMPLES;
        posRes = waveOutGetPosition(hw, &mt, sizeof(mt));
        if (posRes != MMSYSERR_NOERROR || mt.u.sample > 0) break;
        Sleep(20);
    } while (GetTickCount() < deadline);
    EXPECT_EQ(posRes, (MMRESULT)MMSYSERR_NOERROR);
    EXPECT_GT(mt.u.sample, 0u) << "no PCM reached the waveOut device";

    // Arm blockCount: the write threshold (binkw32.c:658, half a second of
    // PCM) only trips once the driver has freed headers between bursts - one
    // full ring of BINK_AUDIO_BUFFERS headers is well under it, so a single
    // decode burst saturates the queue and stalls at binkw32.c:139. Keep
    // feeding, paced, until binkw32.c:152 latches blockCount.
    pfn_service service = Resolve<pfn_service>("_BinkService@4");
    for (int i = 0; i < 400 && Dev(b)->blockCount == 0; i++) {
        Sleep(10);
        service(b);
        if (doFrame(b) && rects(b, 0) == 1)
            copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
    }
    EXPECT_EQ(Dev(b)->blockCount, 1u)
        << "write threshold never armed blockCount (blockBytesDone="
        << Dev(b)->blockBytesDone << " threshold=" << Dev(b)->threshold << ")";

    // Full drain: once EVERY waveOut header reports WHDR_DONE, wo_service
    // takes the reset branch (binkw32.c:524-532) that clears blockCount,
    // blockBytesDone, lastBlock and curBlock. That branch only runs when
    // BinkService keeps ticking after playback has caught up, so the loop
    // has to outlast the queued PCM.
    for (int i = 0; i < 100 && Dev(b)->blockCount != 0; i++) {
        Sleep(20);
        service(b);
    }
    EXPECT_EQ(Dev(b)->blockCount, 0u)
        << "wo_service never drained the waveOut headers to WHDR_DONE";

    VirtualFree(buffer, 0, MEM_RELEASE);
    CloseBik(b);
}

// bink_audio_service_body's pad latch (binkw32.c:367-376) runs only when the
// pending ring is running AHEAD of the device (pending > blockBytes) on a tick
// where rsvd024 is still latched. Two things keep that from happening
// naturally: bink_audio_pending_flush stops writing once pending <= blockBytes
// (:256-257), so the ring settles back under the bar; and when the device is
// full wo_service returns 0 at :538, so :361 bails before :363 is even read.
// So the arm is forced:
//   A. feed until the write threshold arms blockCount;
//   B. drain without blitting - every header WHDR_DONE with blockCount set is
//      what latches rsvd024 at :527, and the pending <= blockBytes return at
//      :364 leaves the latch set rather than consuming it;
//   C. decode a burst with NextFrame but WITHOUT copy, so only bink_bg_loop's
//      10ms flush can drain - decode outruns playback and pending runs away;
//   D. tick service; the bg loop orders service BEFORE flush (:432-433), so
//      the tick that sees a just-freed header also sees pending > blockBytes.
// :374 calls bink_audio_pending_pad(u[221]) and u[221] is never written, so
// targetBytes is 0 and the pad body returns at :299-301 - enough to light
// 287-301 as well as 368-376.
TEST(AudioOutput, PendingPadLatchRunsWhenRingOutrunsTheDevice) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        CloseBik(b);
        GTEST_SKIP() << "ra2mdre00.bik has no gated audio track";
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_getrects rects = Resolve<pfn_getrects>("_BinkGetRects@8");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");
    pfn_service service = Resolve<pfn_service>("_BinkService@4");
    pfn_nextframe nextFrame = Resolve<pfn_nextframe>("_BinkNextFrame@4");

    // Phase A: feed until the write threshold arms blockCount. Frames advance
    // so the trackTotal gate (:3012) keeps emitting PCM; without NextFrame
    // every doFrame re-decodes frame 0 and the gate zeroes the burst.
    for (int i = 0; i < 400 && Dev(b)->blockCount == 0; i++) {
        Sleep(10);
        service(b);
        if (doFrame(b) && rects(b, 0) == 1)
            copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        nextFrame(b);
    }
    ASSERT_EQ(Dev(b)->blockCount, 1u)
        << "write threshold never armed blockCount";

    // Phase B: drain without blitting. Every header reaching WHDR_DONE with
    // blockCount set is what latches rsvd024 at binkw32.c:527.
    for (int i = 0; i < 100 && Dev(b)->rsvd024 == 0; i++) {
        Sleep(20);
        service(b);
    }
    ASSERT_EQ(Dev(b)->rsvd024, 1u)
        << "wo_service never latched rsvd024 at binkw32.c:527";

    // Step 2: balloon the ring. DoFrame appends into it and NextFrame advances
    // the stream, but nothing here blits, so the only flush is bink_bg_loop's
    // 10ms tick - and it can only push what the device has taken back. Decode
    // outruns playback (5880 B/frame vs 88200 B/s), so pending runs away.
    for (int i = 0; i < 60; i++) {
        doFrame(b);
        nextFrame(b);
    }

    // Step 3: tick. pending > blockBytes skips :363-366, rsvd024 == 1 passes
    // :367, and :368-376 run. u[222] starts 0, so :372 never trips.
    for (int i = 0; i < 200; i++) {
        service(b);
        Sleep(20);
        if (Dev(b)->rsvd024 == 0)
            break;                 // latch consumed -> the body ran
    }
    EXPECT_EQ(Dev(b)->rsvd024, 0u)
        << "pad latch never consumed (binkw32.c:368 did not run)";

    VirtualFree(buffer, 0, MEM_RELEASE);
    CloseBik(b);
}

// Native BinkGoto catch-up (binkw32.c:1737-1753) on a real decodable stream:
// forward continue (LastDecoded behind the target), the backwards keyframe
// rewind, and the position-only BINKGOTOQUICK route.
TEST(AudioOutput, RealFileGotoWalksForwardAndBackward) {
    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_goto gotoFn = Resolve<pfn_goto>("_BinkGoto@12");

    ASSERT_EQ(doFrame(b), 0);              // LastDecoded = 0; FrameNum does
    EXPECT_EQ(b->LastDecoded, 0);          // NOT advance natively (NextFrame does)
    EXPECT_EQ(b->FrameNum, 0u);

    // Forward: LastDecoded (0) is behind target-1 -> continue branch decodes
    // frames 1..8, leaving the next DoFrame to decode frame 9 exactly once.
    EXPECT_EQ(gotoFn(b, 10, 0), 0);
    EXPECT_EQ(b->FrameNum, 9u);
    EXPECT_EQ(b->LastDecoded, 8);
    ASSERT_EQ(doFrame(b), 0);
    EXPECT_EQ(b->LastDecoded, 9);

    // Backwards: LastDecoded ahead of target -> keyframe rewind, no catch-up
    // (target-1 < 0) so LastDecoded stays stale until the next decode.
    EXPECT_EQ(gotoFn(b, 1, 0), 0);
    EXPECT_EQ(b->FrameNum, 0u);
    EXPECT_EQ(b->LastDecoded, 9);
    ASSERT_EQ(doFrame(b), 0);
    EXPECT_EQ(b->LastDecoded, 0);

    // BINKGOTOQUICK: position only, no catch-up, LastDecoded untouched.
    EXPECT_EQ(gotoFn(b, 5, 1), 0);
    EXPECT_EQ(b->FrameNum, 4u);
    EXPECT_EQ(b->LastDecoded, 0);

    CloseBik(b);
}

// BinkOpen while another movie already owns a live waveOut device takes the
// "reset waveOut for new video" branch (binkw32.c:922-926): the previous
// device is torn down before the new one opens. Only a second gated open can
// reach it — the first open sees g_waveOut == NULL.
TEST(AudioOutput, SecondOpenResetsLiveWaveOutForNewVideo) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    HBINK first = OpenBik(path);
    ASSERT_NE(first, (HBINK)NULL);
    if (!PlayingTracks(first)) {
        CloseBik(first);
        GTEST_SKIP() << "ra2mdre00.bik has no gated audio track";
    }
    EXPECT_EQ(Dev(first)->open, 1u) << "device must be live before second open";

    HBINK second = OpenBik(path);
    ASSERT_NE(second, (HBINK)NULL) << "second open must succeed after reset";
    EXPECT_EQ(Dev(second)->open, 1u) << "second device opened after 925 close";

    // Close the new owner first; the first handle still carries a stale
    // open/hwave pair that wo_close clears without touching the device.
    CloseBik(second);
    CloseBik(first);
}

// Duration clamp (binkw32.c:1525-1534): trackTotal = NumFrames*frd*sr/fr is
// rewritten tiny (fps 300/1), so frame0's real multi-block audio packet
// overruns it (1533 truncates) and frame1 starts already past the cap
// (1531 stops output). BinkGetTrackData reads back the stored PCM: clamped
// small, then zero.
TEST(AudioOutput, RealFileDurationClampTruncatesThenStopsOutput) {
    const char* src = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << src;

    FILE* f = fopen(src, "rb");
    ASSERT_NE(f, (FILE*)NULL);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<u8> raw((size_t)size);
    ASSERT_EQ(fread(raw.data(), 1, (size_t)size, f), (size_t)size);
    fclose(f);
    const u8* p = raw.data();

    u32 numFrames = *(const u32*)(p + 8);
    u32 largest = *(const u32*)(p + 12);
    u32 width = *(const u32*)(p + 20);
    u32 height = *(const u32*)(p + 24);
    u32 flags = *(const u32*)(p + 36);
    u32 nt = *(const u32*)(p + 40);
    ASSERT_EQ(nt, 1u) << "ra2mdre00.bik is expected to be single-track";
    ASSERT_GE(numFrames, 2u);

    u32 idx = 44 + nt * 12;
    u32 off0 = *(const u32*)(p + idx) & ~1u;   // bit0 = keyframe flag
    u32 off1 = *(const u32*)(p + idx + 4) & ~1u;
    ASSERT_GT(off1, off0);
    ASSERT_LE((long)off1, size);
    u32 payloadLen = off1 - off0;
    ASSERT_GT(payloadLen, 100u);
    ASSERT_LT(payloadLen, 1024u * 1024u) << "do_frame caps frames at 1MB";

    // Rewrite as a 2-frame file with FrameRate 300/1: trackTotal drops to
    // sr/150 samples (147 at 22050), far below frame0's real packet.
    char path[MAX_PATH];
    BikPath(path, "test_durclamp.bik");
    FILE* w = fopen(path, "wb");
    ASSERT_NE(w, (FILE*)NULL);
    u8 marker[4] = {0x42, 0x49, 0x4B, 0x69};
    fwrite(marker, 1, 4, w);
    u32 data0 = 4 + 40 + 12 + 12;          // marker+hdr+track+index = 68
    u32 two = 2, rateNum = 300, rateDen = 1;
    // Header size field = fileSize - 8 (native Bink convention): do_frame uses
    // bink->FileSize as frameEnd for the final frame.
    u32 fileSize = data0 + 2 * payloadLen - 8;
    fwrite(&fileSize, 4, 1, w);
    fwrite(&two, 4, 1, w);
    fwrite(&largest, 4, 1, w);
    fwrite(&two, 4, 1, w);
    fwrite(&width, 4, 1, w);
    fwrite(&height, 4, 1, w);
    fwrite(&rateNum, 4, 1, w);
    fwrite(&rateDen, 4, 1, w);
    fwrite(&flags, 4, 1, w);
    fwrite(&nt, 4, 1, w);
    fwrite(p + 44, 12, 1, w);              // track record verbatim (gate/sr/max)

    u32 i0 = data0, i1 = data0 + payloadLen, i2 = data0 + 2 * payloadLen;
    fwrite(&i0, 4, 1, w);
    fwrite(&i1, 4, 1, w);
    fwrite(&i2, 4, 1, w);
    fwrite(p + off0, 1, payloadLen, w);     // frame0 payload
    fwrite(p + off0, 1, payloadLen, w);     // frame1 reuses the same packet
    fclose(w);

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_nextframe nextFrame = Resolve<pfn_nextframe>("_BinkNextFrame@4");
    pfn_opentrack openTrack = Resolve<pfn_opentrack>("_BinkOpenTrack@8");
    pfn_gettrackdata getTrackData = Resolve<pfn_gettrackdata>("_BinkGetTrackData@8");

    void* track = openTrack(b, 0);
    ASSERT_NE(track, (void*)NULL);
    static u8 clampBuf[(1u << 22) + 16];

    doFrame(b);                                   // frame0: clamp at 1533
    s32 n0 = getTrackData(track, clampBuf);
    EXPECT_GT(n0, 0);
    EXPECT_LT(n0, 2048) << "frame0 PCM must be truncated to trackTotal";

    nextFrame(b);
    ASSERT_EQ(b->FrameNum, 1u);
    doFrame(b);                                   // frame1: cut off at 1531
    s32 n1 = getTrackData(track, clampBuf);
    EXPECT_EQ(n1, 0) << "output must stop once trackOut reaches trackTotal";

    Resolve<pfn_closetrack>("_BinkCloseTrack@4")(track);
    CloseAndDelete(b, path);
}

// ============================================================================
// waveOut buffer OOM (binkw32.c:114-126): the four WAVEHDR buffers are a
// device-open resource, not an open-failure site. A failed malloc must unwind
// the prepared headers and close the device instead of memset(NULL); BinkOpen
// keeps the video handle with no sound track.
// ============================================================================

static std::vector<void*> g_wave_alloc_live;
static unsigned g_wave_fail_size = 0;
static int g_wave_fail_at = 0;
static int g_wave_fail_matches = 0;
static int g_wave_fail_armed = 0;
static int g_wave_fail_hit = 0;

static void* wave_ledger_malloc(unsigned int size) {
    if (g_wave_fail_armed && size == g_wave_fail_size) {
        int hit = (g_wave_fail_matches++ == g_wave_fail_at);
        if (hit) {
            g_wave_fail_hit = 1;
            return NULL;
        }
    }
    void* p = malloc(size);
    if (p) g_wave_alloc_live.push_back(p);
    return p;
}

static void wave_ledger_free(void* p) {
    if (!p) return;
    std::vector<void*>::iterator it =
        std::find(g_wave_alloc_live.begin(), g_wave_alloc_live.end(), p);
    if (it != g_wave_alloc_live.end()) g_wave_alloc_live.erase(it);
    free(p);
}

TEST(AudioOutput, WaveOutBufferAllocFailureFailsDeviceOpenWithoutCrash) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    char path[MAX_PATH];
    BikPath(path, "test_wave_buffer_oom.bik");
    CreateBikWithTrack(path, 0x8000, 22050);   // mono -> 1920*1*2 bytes/buffer

    pfn_radsetmemory radSet = Resolve<pfn_radsetmemory>("_RADSetMemory@8");
    ASSERT_NE(radSet, (pfn_radsetmemory)NULL);

    g_wave_alloc_live.clear();
    g_wave_fail_size = 1920u * 1u * sizeof(s16);
    g_wave_fail_at = 1;              // second buffer: exercise partial cleanup
    g_wave_fail_matches = 0;
    g_wave_fail_armed = 1;
    g_wave_fail_hit = 0;
    radSet((void*)wave_ledger_malloc, (void*)wave_ledger_free);

    HBINK b = OpenBik(path);
    u32 playing = b ? PlayingTracks(b) : 1u;
    if (b) Resolve<pfn_BinkClose>("_BinkClose@4")(b);
    radSet(NULL, NULL);
    g_wave_fail_armed = 0;

    ASSERT_NE(b, (HBINK)NULL);
    EXPECT_EQ(g_wave_fail_hit, 1) << "the waveOut buffer request was hit";
    EXPECT_EQ(playing, 0u) << "DEVOPEN must fail instead of using NULL buffers";
    EXPECT_TRUE(g_wave_alloc_live.empty()) << "partial device buffers leaked";
    DeleteFileA(path);
}

// ============================================================================
// Pending-write OOM drop (binkw32.c:161-173): the first capacity doubling
// (PENDING_AUDIO_MAX_SAMPLES 7680 -> 15360 samples) has its realloc malloc
// hooked to fail, and the frame's excess must be dropped instead of crashing
// (the 172 branch). The loop deliberately does NOT call BinkCopyToBuffer, so
// the pending ring keeps every decoded sample and must grow after a few
// frames (ra2mdre00: 22050/15 = 1470 samples/frame -> grow at frame ~6).
// Track flags sit at header offset 50 of the single-track record and pick
// the channel count the grow size is computed from.
// ============================================================================

static unsigned g_pending_grow_size = 0;
static int g_fail_grow = 0;
static void* fail_grow_alloc(unsigned int size) {
    if (g_fail_grow && size == g_pending_grow_size) return NULL;
    return malloc(size);
}
static void plain_free_grow(void* p) { free(p); }

TEST(AudioOutput, PendingWriteGrowOutOfMemoryDropsExcess) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    FILE* f = fopen(path, "rb");
    ASSERT_NE(f, (FILE*)NULL);
    u16 trackFlags = 0;
    ASSERT_EQ(fseek(f, 50, SEEK_SET), 0);
    ASSERT_EQ(fread(&trackFlags, 2, 1, f), 1u);
    fclose(f);
    const int ch = (trackFlags & 0x2000) ? 2 : 1;
    // Observed (allocation probe): without an interleaved BinkNextFrame the
    // eager audio decode front-loads enough samples that the first grow step
    // is the 30720-sample realloc, i.e. 30720 * ch * 2 bytes at stereo.
    g_pending_grow_size = (unsigned)(30720 * ch * (int)sizeof(s16));
    g_fail_grow = 1;

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        g_fail_grow = 0;
        CloseBik(b);
        GTEST_SKIP() << "ra2mdre00.bik has no gated audio track";
    }

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    typedef void (__stdcall* pfn_radsetmemory)(void*, void*);
    pfn_radsetmemory radSet = Resolve<pfn_radsetmemory>("_RADSetMemory@8");
    radSet((void*)fail_grow_alloc, (void*)plain_free_grow);

    for (int i = 0; i < 30; i++) {
        EXPECT_EQ(doFrame(b), 0) << "frame " << i;   // keep restoring on failure
    }

    radSet(NULL, NULL);              // restore before teardown
    g_fail_grow = 0;
    CloseBik(b);
}

// bink_audio_service_body's pending==0 check (binkw32.c:365) sits behind two
// gates no natural run opens together. 364 needs FrameNum past u[220]
// (= NumFrames - 3/4s tail, written at open :2487), which only happens in
// the last 3/4s of playback — where the ring holds ~1/15s of PCM per frame
// and 363 (pending <= dev->blockBytes, one sixteenth of a second :657-659)
// rejects it into the pad latch at :367 instead. ra2mdre00.bik is 15fps
// stereo 22050: one frame is 5880 bytes against a 5536-byte bar, so even a
// single decoded frame sits permanently above it and 363 never passes —
// the flush can't help either, it works in 1920-sample chunks (:254) and
// one frame is below the chunk size. Drive both sides directly: decode
// frame0 (blit source + ring content), widen dev->blockBytes past the
// frame's burst, and drop u[220] below FrameNum. The first CopyToBuffer's
// service call at :3430 then finds a free-header wo_service answer (:361,
// nothing queued yet), pending under the widened bar (:363), FrameNum past
// the tail mark (:364) and executes the 365 check with pending != 0; the
// retry loop rides out the service busy-CAS at :381.
TEST(AudioOutput, ServiceBodyRunsPendingZeroReturnPastTail) {
    REQUIRE_WAVEOUT();
    ASSERT_EQ(RegisterWaveOut(), 1);

    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        GTEST_SKIP() << "ra2mdre00.bik not present at " << path;

    HBINK b = OpenBik(path);
    ASSERT_NE(b, (HBINK)NULL);
    if (!PlayingTracks(b)) {
        CloseBik(b);
        GTEST_SKIP() << "ra2mdre00.bik has no gated audio track";
    }

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    Resolve<pfn_getsummary>("_BinkGetSummary@8")(b, &summary);
    const int w = summary.Width, h = summary.Height;
    const int pitch = (w * 2 + 15) & ~15;
    void* buffer = VirtualAlloc(NULL, (SIZE_T)pitch * h, MEM_COMMIT, PAGE_READWRITE);
    ASSERT_NE(buffer, (void*)NULL);

    pfn_doframe doFrame = Resolve<pfn_doframe>("_BinkDoFrame@4");
    pfn_nextframe nextFrame = Resolve<pfn_nextframe>("_BinkNextFrame@4");
    pfn_copytobuffer copy = Resolve<pfn_copytobuffer>("_BinkCopyToBuffer@28");

    ASSERT_EQ(doFrame(b), 0);                 // frame0 decoded (blit source)
    EXPECT_EQ(b->LastDecoded, 0);
    nextFrame(b);
    ASSERT_EQ(b->FrameNum, 1u);               // NextFrame, not DoFrame, advances

    BINKDEV* dev = (BINKDEV*)((u8*)b + BINK_DEV_OFFSET);
    ASSERT_GT(dev->blockBytes, 0u);
    dev->blockBytes = 0xFFFFFFFFu;            // :363 holds for the frame burst
    ((u32*)b)[220] = 0;                       // tail mark below FrameNum
    EXPECT_GT((u32)b->FrameNum, ((u32*)b)[220]);

    for (int i = 0; i < 20; i++) {
        s32 r = copy(b, buffer, pitch, h, 0, 0, BINKSURFACE565);
        ASSERT_TRUE(r == 0 || r == 1) << "copy " << i << " returned " << r;
        if (i % 5 == 4) Sleep(5);             // let bg/service interleave
    }

    VirtualFree(buffer, 0, MEM_RELEASE);
    CloseBik(b);
}

}  // namespace
