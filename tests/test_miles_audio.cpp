// ============================================================================
// test_miles_audio.cpp — the decoded track must reach the Miles sample
//
// The pending ring between BinkDoFrame and the audio device feeds all three
// backends, but only ONE sound system can be installed per process:
// BinkSetSoundSystem refuses a different func once a device has opened (orig
// 10007E50, and the counter never comes down). openbinkw32_tests and
// openbinkw32_apitests both open a device, so the Miles feed path gets this
// process of its own — the sibling of openbinkw32_nolat. It installs
// BinkOpenMiles over the fake MSS32.DLL and replays the fake's record of every
// byte handed to _AIL_load_sample_buffer against the decoded frame, once for
// the fixture as shipped (16-bit), once for an 8-bit copy of it, and once for a
// mono copy followed by a stereo open on a second handle (the channel change).
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <string.h>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>
#include "../include/binkw32.h"
#include "fake_mss32.h"

namespace {

typedef s32 (__stdcall* pfn_setsoundsystem)(void*, s32);
typedef void* (__stdcall* pfn_factory)(void*);
typedef HBINK (__stdcall* pfn_open)(const char*, u32);
typedef void (__stdcall* pfn_close)(HBINK);
typedef s32 (__stdcall* pfn_doframe)(HBINK);
typedef s32 (__stdcall* pfn_copy)(HBINK, void*, s32, s32, s32, s32, s32);
typedef void (__stdcall* pfn_summary)(HBINK, BINKSUMMARY*);
typedef void* (__stdcall* pfn_opentrack)(HBINK, s32);
typedef s32 (__stdcall* pfn_trackdata)(void*, void*);
typedef void (__stdcall* pfn_closetrack)(void*);
typedef void (__stdcall* pfn_setmemory)(void*, void*);
typedef FakeMss* (__stdcall* pfn_state)(void);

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

// 16bpp surface for BinkCopyToBuffer, exactly pitch * height bytes.
std::vector<u8> AllocSurface(HBINK b, int* pitch) {
    BINKSUMMARY s;
    memset(&s, 0, sizeof(s));
    Resolve<pfn_summary>("_BinkGetSummary@8")(b, &s);
    *pitch = (s.Width * 2 + 15) & ~15;   // 16bpp, 16-byte aligned
    return std::vector<u8>((size_t)*pitch * (size_t)s.Height);
}

// First byte where two PCM blocks differ; n when they are identical. The
// scaled form is its own reference: an 8-bit sample is the s16 top byte
// biased by 128, so it never calls into the code under test.
size_t FirstPcmDiff(const u8* got, const u8* want, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (got[i] != want[i]) return i;
    return n;
}

size_t FirstScaledPcmDiff(const u8* got, const s16* pcm, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (got[i] != (u8)((pcm[i] >> 8) + 128)) return i;
    return n;
}

// The fixture staged in memory with one flag bit of the track record cleared,
// so no temp file is needed: the track block is the max-size record (size at
// 44, rate|flags at 48, id at 52), whose flag byte is image[51]. bit 0x40 is
// the 16-bit depth and bit 0x20 the stereo flag (binkw32.c:2859 reads them as
// rate|flags bits 30 and 29). Freed by the fixture after BinkClose.
u8* LoadEditedImage(const char* path, u8 clearBit) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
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
    image[51] &= (u8)~clearBit;
    return image;
}

// Same edit test_real_device.cpp makes for the DS 8-bit drain: only the depth
// DEVOPEN is told changes, the stereo bit, the sample rate and the payload stay
// as they are, so the decode is byte-identical and the 8-bit reference is that
// s16 PCM's top byte.
u8* LoadEightBitImage(const char* path) { return LoadEditedImage(path, 0x40); }

// Only the channel count changes: DEVOPEN opens the MSS sample mono while the
// payload stays the stereo the fixture ships, which is what makes the pending
// ring's stride differ from the one it was allocated with.
u8* LoadMonoImage(const char* path) { return LoadEditedImage(path, 0x20); }

// ---------------------------------------------------------------------------
// Allocation hook for the channel-change test. RADSetMemory (the 1.0q name
// for BinkSetMemory, ordinal 56) feeds every internal bink_malloc/bink_free,
// so the pending ring is reachable from outside the DLL:
//   - every block gets a 16-byte tail canary behind 16 KiB of slack. A stride
//     change that is NOT followed by a rebuild writes the new frame over the
//     old mono-sized block: the slack keeps that overrun inside the block we
//     own, so the canary reports it instead of the neighbouring heap dying;
//   - every block remembers whether it was allocated while the mono handle was
//     the only one, so a block tagged that way and freed during the stereo
//     write is the ring itself, and its size says which ring was thrown away.
// The hooks run on the app thread and on the background IO thread, hence the
// mutex; they only record, they never call into gtest.
// ---------------------------------------------------------------------------
const size_t kCanary = 16;
const size_t kSlack = 16 * 1024;
const u8 kCanaryByte = 0xA5;

struct BlockRec {
    size_t size;
    bool mono;          // allocated while only the mono handle was decoding
};

std::mutex g_memLock;
std::map<void*, BlockRec> g_memBlocks;
std::atomic<bool> g_monoBlocks(false); // tags the blocks allocated right now
std::atomic<bool> g_inSwitch(false);   // the stereo write is running
size_t g_ringFreedBytes = 0;           // mono block freed during that write

bool CanaryDead(const u8* block, size_t size) {
    const u8* tail = block + size;
    for (size_t i = 0; i < kCanary; i++)
        if (tail[i] != kCanaryByte) return true;
    return false;
}

void* HookMalloc(unsigned int size) {
    u8* p = (u8*)malloc((size_t)size + kCanary + kSlack);
    if (!p) return NULL;
    memset(p + size, kCanaryByte, kCanary);
    std::lock_guard<std::mutex> lock(g_memLock);
    BlockRec rec;
    rec.size = size;
    rec.mono = g_monoBlocks;
    g_memBlocks[p] = rec;
    return p;
}

void HookFree(void* ptr) {
    if (!ptr) return;
    {
        std::lock_guard<std::mutex> lock(g_memLock);
        std::map<void*, BlockRec>::iterator it = g_memBlocks.find(ptr);
        if (it != g_memBlocks.end()) {
            if (g_inSwitch && it->second.mono) g_ringFreedBytes = it->second.size;
            g_memBlocks.erase(it);
        }
    }
    free(ptr);
}

// Scanned while everything is still allocated: the overrun happens inside
// BinkDoFrame and the ring it hits is live at that point in both code paths.
int CorruptCanaries() {
    std::lock_guard<std::mutex> lock(g_memLock);
    int dead = 0;
    for (std::map<void*, BlockRec>::iterator it = g_memBlocks.begin();
         it != g_memBlocks.end(); ++it) {
        if (CanaryDead((const u8*)it->first, it->second.size)) dead++;
    }
    return dead;
}

} // namespace

// One Miles run over the fixture: fake MSS32 primed, BinkOpenMiles installed,
// one handle opened and frame 0 decoded + pumped through the drain. The first
// two tests below differ only in the expected encoding.
class MilesAudio : public ::testing::Test {
protected:
    void SetUp() override {
        path = BINK_TEST_DATA_DIR "/yuri_movie.bik";
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
            GTEST_SKIP() << path << " not present";

        HMODULE mss = LoadLibraryA("MSS32.DLL");
        pfn_state getState =
            mss ? (pfn_state)GetProcAddress(mss, "_fake_mss_getState@0") : NULL;
        st = getState ? getState() : NULL;
        ASSERT_NE(st, (FakeMss*)NULL) << "fake MSS32.DLL fixture not built";
        memset(st, 0, sizeof(*st));
        st->minBufRet = 4096;   // 4 KiB halves, 16-byte aligned already
        st->bufReadyRet = 0;    // a free half on every ask

        // The HDIGDRIVER is opaque: the fixture never dereferences it.
        void* driver = (void*)(uintptr_t)0x5EED;
        pfn_factory openMiles =
            (pfn_factory)GetProcAddress(LoadBinkDll(), "_BinkOpenMiles@4");
        ASSERT_NE(openMiles, (pfn_factory)NULL) << "missing export _BinkOpenMiles@4";
        ASSERT_EQ(Resolve<pfn_setsoundsystem>("_BinkSetSoundSystem@8")(
                      (void*)openMiles, (s32)(intptr_t)driver), 1)
            << "installing BinkOpenMiles over the fake MSS32 must succeed";
    }

    void TearDown() override {
        if (b) Resolve<pfn_close>("_BinkClose@4")(b);
        if (image) VirtualFree(image, 0, MEM_RELEASE);
    }

    // Open `filename` (an in-memory image when flags carries BINKFROMMEMORY),
    // decode frame 0 and hand the ring to the device with one
    // BinkCopyToBuffer — the app's per-frame pump, which drains it in a single
    // pass; the 10 ms background tick may have taken part of it already, which
    // only moves bytes into the fake's record earlier. Leaves the decoded s16
    // track PCM in `decoded` and its byte count in `bytes`.
    void DecodeFrame0(const char* filename, u32 flags) {
        b = Resolve<pfn_open>("_BinkOpen@8")(filename, flags);
        ASSERT_NE(b, (HBINK)NULL);
        ASSERT_NE(((u32*)b)[560 / 4], 0u)
            << "playingtracks: BinkOpen must have run DEVOPEN for the gated track";

        int pitch = 0;
        std::vector<u8> surface = AllocSurface(b, &pitch);
        const int height = (int)(surface.size() / (size_t)pitch);

        void* track = Resolve<pfn_opentrack>("_BinkOpenTrack@8")(b, 0);
        ASSERT_NE(track, (void*)NULL);
        ASSERT_EQ(Resolve<pfn_doframe>("_BinkDoFrame@4")(b), 0);
        bytes = Resolve<pfn_trackdata>("_BinkGetTrackData@8")(track, decoded);
        Resolve<pfn_closetrack>("_BinkCloseTrack@4")(track);
        ASSERT_GT(bytes, 0) << "frame 0 produced no PCM";

        s32 copied = Resolve<pfn_copy>("_BinkCopyToBuffer@28")(
            b, surface.data(), pitch, height, 0, 0, BINKSURFACE565);
        ASSERT_TRUE(copied == 0 || copied == 1) << "BinkCopyToBuffer returned " << copied;
        ASSERT_NE(st->loadCalls, 0) << "no PCM ever reached _AIL_load_sample_buffer";
    }

    const char* path = NULL;
    FakeMss* st = NULL;
    HBINK b = NULL;
    u8* image = NULL;
    u8 decoded[256 * 1024];   // frame 0 of this fixture is ~68 KiB
    s32 bytes = 0;
};

TEST_F(MilesAudio, DecodedPcmReachesAilLoadSampleBuffer) {
    DecodeFrame0(path, 0);

    ASSERT_LE(bytes, (s32)sizeof(st->loadSnap));
    ASSERT_EQ(st->loadSnapTotal, bytes) << "bytes handed to Miles != decoded frame";
    EXPECT_EQ(FirstPcmDiff(st->loadSnap, decoded, (size_t)bytes), (size_t)bytes)
        << "Miles got PCM that differs from the decoded track";
}

// The pending ring is s16 no matter what the track says, but DEVOPEN opens the
// MSS sample with the TRACK's bit depth: an 8-bit track needs one converted u8
// per ring sample, so the drain has to hand half as many bytes at twice the
// frame count. Copying the ring raw puts 16-bit data in an 8-bit sample — the
// audible garble this pins. The device really did come up 8-bit (+0x34) with
// the stereo bit intact (+0x38), which is what makes frameBytes == 2 and the
// halving below the right expectation.
TEST_F(MilesAudio, EightBitTrackReachesMilesAsScaledPcm) {
    image = LoadEightBitImage(path);
    ASSERT_NE(image, (u8*)NULL) << "could not stage an in-memory 8-bit copy of " << path;
    DecodeFrame0((const char*)image, BINKFROMMEMORY);

    const u8* dev = (const u8*)b + BINK_DEV_OFFSET;
    ASSERT_EQ(*(const u32*)(dev + 0x34), 8u) << "device did not open at 8 bits (+0x34)";
    ASSERT_EQ(*(const u32*)(dev + 0x38), 2u) << "stereo bit must survive the header edit (+0x38)";

    ASSERT_EQ(bytes % 2, 0) << "decoded PCM is interleaved s16";
    ASSERT_LE(bytes / 2, (s32)sizeof(st->loadSnap));
    ASSERT_EQ(st->loadSnapTotal, bytes / 2)
        << "an 8-bit drain hands one u8 per ring sample; a raw s16 copy would hand "
           "twice as many bytes";
    EXPECT_EQ(FirstScaledPcmDiff(st->loadSnap, (const s16*)decoded, (size_t)(bytes / 2)),
              (size_t)(bytes / 2))
        << "8-bit samples are not the s16 PCM's top byte";
}

// ---------------------------------------------------------------------------
// Miles closes through bink_miles_close, never through the waveOut/
// DirectSound ring teardown in bink_audio_output_close, so the close has to
// drain what the device will still take and free the ring itself. Before the
// fix the ring (and the decoded tail still in it) outlived every handle for the
// rest of the process.
// ---------------------------------------------------------------------------
TEST_F(MilesAudio, CloseDrainsAndFreesThePendingRing) {
    pfn_setmemory setMemory = Resolve<pfn_setmemory>("_RADSetMemory@8");
    ASSERT_NE(setMemory, (pfn_setmemory)NULL) << "missing export _RADSetMemory@8";
    setMemory((void*)HookMalloc, (void*)HookFree);

    b = Resolve<pfn_open>("_BinkOpen@8")(path, 0);
    ASSERT_NE(b, (HBINK)NULL);

    // Everything allocated so far belongs to the handle/device; the ring is an
    // added block, and the biggest one frame 0 creates.
    std::map<void*, BlockRec> opened;
    {
        std::lock_guard<std::mutex> lock(g_memLock);
        opened = g_memBlocks;
    }

    void* track = Resolve<pfn_opentrack>("_BinkOpenTrack@8")(b, 0);
    ASSERT_NE(track, (void*)NULL);
    ASSERT_EQ(Resolve<pfn_doframe>("_BinkDoFrame@4")(b), 0);
    bytes = Resolve<pfn_trackdata>("_BinkGetTrackData@8")(track, decoded);
    Resolve<pfn_closetrack>("_BinkCloseTrack@4")(track);
    ASSERT_GT(bytes, 0) << "frame 0 produced no PCM";

    // The background 10 ms tick may already have moved the frame out through
    // the drain, so the ring can be empty by now — it is still allocated, and
    // freeing it is what this test pins. Its contents are checked below only
    // through the total the device was handed.
    void* ring = NULL;
    size_t ringSize = 0;
    {
        std::lock_guard<std::mutex> lock(g_memLock);
        for (std::map<void*, BlockRec>::iterator it = g_memBlocks.begin();
             it != g_memBlocks.end(); ++it) {
            if (opened.count(it->first)) continue;
            if (it->second.size > ringSize) { ringSize = it->second.size; ring = it->first; }
        }
    }
    ASSERT_NE(ring, (void*)NULL) << "frame 0 allocated no pending ring";
    ASSERT_GE(ringSize, (size_t)bytes) << "the ring must be able to hold the whole frame";

    // No BinkCopyToBuffer: whatever the tick left behind is this close's tail.
    Resolve<pfn_close>("_BinkClose@4")(b);
    b = NULL;
    setMemory(NULL, NULL);

    bool ringAlive;
    {
        std::lock_guard<std::mutex> lock(g_memLock);
        ringAlive = g_memBlocks.count(ring) != 0;
    }
    EXPECT_FALSE(ringAlive) << "BinkClose left the pending ring allocated";
    EXPECT_EQ(st->loadSnapTotal, bytes)
        << "every decoded byte must reach _AIL_load_sample_buffer, including the "
           "close-time tail";
}

// ---------------------------------------------------------------------------
// A second BinkOpen while the Miles device — and with it the pending ring — is
// still alive: mono first, stereo second. DEVOPEN swaps g_waveChannels under a
// ring that was allocated for one channel, and the ring's byte size cannot
// follow that swap, because every frame in it is s16 times the channel count.
// Before bink_audio_pending_write rebuilt the ring on the stride change, the
// stereo frame (17280 frames = 69120 bytes) landed in the mono-sized 61440-byte
// block and ran 7680 bytes past it: the canary below is that overrun, and the
// phase-tagged free is the rebuild.
// ---------------------------------------------------------------------------
TEST_F(MilesAudio, RingIsRebuiltWhenChannelCountChanges) {
    image = LoadMonoImage(path);
    ASSERT_NE(image, (u8*)NULL) << "could not stage an in-memory mono copy of " << path;
    pfn_setmemory setMemory = Resolve<pfn_setmemory>("_RADSetMemory@8");
    ASSERT_NE(setMemory, (pfn_setmemory)NULL) << "missing export _RADSetMemory@8";
    setMemory((void*)HookMalloc, (void*)HookFree);

    // The mono handle opens the device at one channel and pushes one frame
    // through the ring. That frame is 29760 mono frames, so it grows the ring
    // from its 4-frame capacity to 30720 frames (61440 bytes); the pump then
    // empties it, which leaves the write index at 0 for the stereo write.
    g_monoBlocks = true;
    b = Resolve<pfn_open>("_BinkOpen@8")((const char*)image, BINKFROMMEMORY);
    ASSERT_NE(b, (HBINK)NULL);
    ASSERT_EQ(*(const u32*)((const u8*)b + BINK_DEV_OFFSET + 0x38), 1u)
        << "the mono header edit must reach DEVOPEN (+0x38 = 1 channel)";

    int pitch = 0;
    std::vector<u8> surface = AllocSurface(b, &pitch);
    const int height = (int)(surface.size() / (size_t)pitch);

    void* track = Resolve<pfn_opentrack>("_BinkOpenTrack@8")(b, 0);
    ASSERT_NE(track, (void*)NULL);
    ASSERT_EQ(Resolve<pfn_doframe>("_BinkDoFrame@4")(b), 0);
    const s32 monoBytes = Resolve<pfn_trackdata>("_BinkGetTrackData@8")(track, decoded);
    Resolve<pfn_closetrack>("_BinkCloseTrack@4")(track);
    ASSERT_GT(monoBytes, 0) << "frame 0 produced no mono PCM";

    s32 copied = Resolve<pfn_copy>("_BinkCopyToBuffer@28")(
        b, surface.data(), pitch, height, 0, 0, BINKSURFACE565);
    ASSERT_TRUE(copied == 0 || copied == 1) << "BinkCopyToBuffer returned " << copied;
    ASSERT_EQ(st->loadSnapTotal, monoBytes)
        << "a mono drain hands one s16 per ring frame, so the whole mono frame arrives";
    st->loadSnapTotal = 0;

    // The switch: a second handle with a stereo track while handle A keeps the
    // device alive — this is the DEVOPEN that raises g_waveChannels to 2 under
    // a ring still allocated for one channel.
    g_monoBlocks = false;
    HBINK stereo = Resolve<pfn_open>("_BinkOpen@8")(path, 0);
    ASSERT_NE(stereo, (HBINK)NULL);
    ASSERT_EQ(*(const u32*)((const u8*)stereo + BINK_DEV_OFFSET + 0x38), 2u)
        << "the second DEVOPEN must come up stereo (+0x38 = 2 channels)";

    int pitch2 = 0;
    std::vector<u8> surface2 = AllocSurface(stereo, &pitch2);
    const int height2 = (int)(surface2.size() / (size_t)pitch2);
    void* track2 = Resolve<pfn_opentrack>("_BinkOpenTrack@8")(stereo, 0);
    ASSERT_NE(track2, (void*)NULL);

    // One stereo frame, not pumped yet: this is where the stale ring would be
    // overrun, and where it has to be rebuilt instead.
    g_inSwitch = true;
    ASSERT_EQ(Resolve<pfn_doframe>("_BinkDoFrame@4")(stereo), 0);
    std::vector<u8> decodedStereo(256 * 1024);   // frame 0 of this fixture is ~68 KiB
    const s32 stereoBytes =
        Resolve<pfn_trackdata>("_BinkGetTrackData@8")(track2, decodedStereo.data());
    ASSERT_GT(stereoBytes, 0) << "the stereo frame produced no PCM";
    EXPECT_EQ(CorruptCanaries(), 0)
        << "the first stereo frame ran past the pending ring's allocation";
    EXPECT_EQ(g_ringFreedBytes, (size_t)61440)
        << "the ring was not rebuilt for the new channel count (30720 mono frames x 2 bytes)";
    g_inSwitch = false;

    // The rebuilt ring still feeds Miles the whole stereo frame, one interleaved
    // s16 pair per frame.
    s32 copied2 = Resolve<pfn_copy>("_BinkCopyToBuffer@28")(
        stereo, surface2.data(), pitch2, height2, 0, 0, BINKSURFACE565);
    ASSERT_TRUE(copied2 == 0 || copied2 == 1) << "BinkCopyToBuffer returned " << copied2;
    ASSERT_EQ(st->loadSnapTotal, stereoBytes)
        << "the rebuilt ring must hand Miles every stereo byte of the frame";

    Resolve<pfn_closetrack>("_BinkCloseTrack@4")(track2);
    Resolve<pfn_close>("_BinkClose@4")(stereo);
    // The hook is transparent (raw malloc/free plus our own tail), but it is
    // process-global: hand the allocator back before the fixture closes handle A.
    setMemory(NULL, NULL);
}
