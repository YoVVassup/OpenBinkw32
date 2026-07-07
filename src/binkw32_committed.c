// ============================================================================
// binkw32.c — Main DLL entry point and API dispatch
//
// This is the DLL entry point that:
// 1. Handles DllMain attach/detach
// 2. Provides all exported Bink API functions
// 3. Routes calls to the appropriate implementation modules
// ============================================================================

#include "binkw32.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Forward declarations from implementation modules
// ============================================================================

// bink_container.c
int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags);
void bink_container_close(BINKSTRUCT* bink);

// bink_video.c
int bink_video_decode_frame(BINKSTRUCT* bink);
int bink_video_decode_plane(BINKSTRUCT* bink, int plane);
void bink_video_goto(BINKSTRUCT* bink, int frame);
int bink_video_should_skip(BINKSTRUCT* bink);

// bink_audio.c
int bink_audio_init(BINKSTRUCT* bink);
void bink_audio_decode(BINKSTRUCT* bink);
void bink_audio_close(BINKSTRUCT* bink);

// bink_blit.c
void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);

// ============================================================================
// DLL state
// ============================================================================

static HMODULE g_hModule = NULL;
static char g_errorString[256] = "";
static void* (*g_mallocFunc)(unsigned int) = NULL;
static void (*g_freeFunc)(void*) = NULL;

// ============================================================================
// Memory management
// ============================================================================

static void* bink_malloc(u32 size) {
    if (g_mallocFunc) return g_mallocFunc(size);
    return malloc(size);
}

static void bink_free(void* ptr) {
    if (g_freeFunc) g_freeFunc(ptr);
    else free(ptr);
}

// ============================================================================
// DLL entry point
// ============================================================================

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        break;
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}

// ============================================================================
// Error handling
// ============================================================================

s32 BinkGetError(void) {
    return (s32)g_errorString;
}

void BinkSetError(const char* error) {
    if (error) {
        strncpy_s(g_errorString, sizeof(g_errorString), error, _TRUNCATE);
    } else {
        g_errorString[0] = '\0';
    }
}

const char* BinkGetErrorString(void) {
    return g_errorString;
}

// ============================================================================
// Core API: Open/Close
// ============================================================================

HBINK BinkOpen(const char* filename, u32 flags) {
    BINKSTRUCT* bink;

    if (!filename || filename[0] == '\0') {
        BinkSetError("No filename specified");
        return NULL;
    }

    bink = (BINKSTRUCT*)bink_malloc(sizeof(BINKSTRUCT));
    if (!bink) {
        BinkSetError("Out of memory");
        return NULL;
    }
    memset(bink, 0, sizeof(BINKSTRUCT));

    if (!bink_container_open(bink, filename, flags)) {
        bink_free(bink);
        return NULL;
    }

    // Initialize audio
    if (bink->NumTracks > 0) {
        bink_audio_init(bink);
    }

    return bink;
}

HBINK BinkOpenWithOptions(const char* filename, u32 flags, void* unused) {
    (void)unused;
    return BinkOpen(filename, flags);
}

void BinkClose(HBINK bink) {
    if (!bink) return;
    bink_audio_close(bink);
    bink_container_close(bink);
    bink_free(bink);
}

// ============================================================================
// Core API: Video decoding
// ============================================================================

s32 BinkDoFrame(HBINK bink) {
    if (!bink) return 0;
    return bink_video_decode_frame(bink);
}

s32 BinkDoFramePlane(HBINK bink, s32 plane) {
    if (!bink) return 0;
    return bink_video_decode_plane(bink, plane);
}

void BinkNextFrame(HBINK bink) {
    if (!bink) return;
    bink->FrameNum++;
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        bink->FrameNum = 0;
    }
}

s32 BinkWait(HBINK bink) {
    if (!bink) return 0;
    // Simple timing-based wait
    return bink_video_should_skip(bink);
}

void BinkGoto(HBINK bink, s32 frame, s32 flags) {
    if (!bink) return;
    (void)flags;
    bink_video_goto(bink, frame);
}

s32 BinkGetKeyFrame(HBINK bink, s32 frame, s32 flags) {
    if (!bink) return 0;
    (void)flags;
    // Scan backwards for keyframe
    for (int i = frame; i >= 0; i--) {
        if (bink->FrameOffsets && (bink->FrameOffsets[i] & 1)) {
            return i;
        }
    }
    return 0;
}

// ============================================================================
// Core API: Copy to buffer
// ============================================================================

s32 BinkCopyToBuffer(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 flags) {
    if (!bink || !buffer) return 0;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    return 1;
}

s32 BinkCopyToBufferRect(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 srcX, s32 srcY,
    s32 srcWidth, s32 srcHeight, s32 flags) {
    if (!bink || !buffer) return 0;
    (void)srcX; (void)srcY; (void)srcWidth; (void)srcHeight;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    return 1;
}

s32 BinkGetRects(HBINK bink, s32 flags) {
    if (!bink) return 0;
    (void)flags;
    return 0;
}

// ============================================================================
// Info API
// ============================================================================

void BinkGetSummary(HBINK bink, BINKSUMMARY* summary) {
    if (!bink || !summary) return;
    memset(summary, 0, sizeof(BINKSUMMARY));
    summary->Width = (s32)bink->Width;
    summary->Height = (s32)bink->Height;
    summary->FileFrameRate = (s32)bink->FrameRate;
    summary->FileFrameRateDiv = (s32)bink->FrameRateDiv;
    summary->FrameRate = (s32)bink->FrameRate;
    summary->FrameRateDiv = (s32)bink->FrameRateDiv;
    summary->TotalFrames = (s32)bink->NumFrames;
}

void BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran) {
    if (!bink || !summary) return;
    (void)gran;
    BinkGetSummary(bink, summary);
}

void BinkGetPalette(HBINK bink, void* palette) {
    if (!bink || !palette) return;
    memset(palette, 0, 768); // 256 * 3 bytes
}

s32 BinkGetFrameBuffersInfo(HBINK bink, void* info) {
    if (!bink || !info) return 0;
    memset(info, 0, 64);
    return 1;
}

s32 BinkRegisterFrameBuffers(HBINK bink, void* buffers) {
    if (!bink) return 0;
    (void)buffers;
    return 1;
}

// ============================================================================
// Stubs — functions we implement minimally or not yet
// ============================================================================

s32 BinkLogoAddress(void) { return 0; }

void BinkFreeGlobals(void) { }

void BinkGetPlatformInfo(void* info) {
    if (info) memset(info, 0, 32);
}

void BinkSetSoundSystem(void* func, s32 param) {
    (void)func; (void)param;
}

void BinkOpenDirectSound(void* param) { (void)param; }
void BinkOpenWaveOut(void* param) { (void)param; }
void BinkOpenMiles(void* param) { (void)param; }

s32 BinkOpenTrack(HBINK bink, s32 track) {
    (void)bink; (void)track;
    return 0;
}

void BinkCloseTrack(HBINK bink, s32 track) {
    (void)bink; (void)track;
}

s32 BinkGetTrackData(HBINK bink, s32 track) {
    (void)bink; (void)track;
    return 0;
}

s32 BinkGetTrackType(HBINK bink, s32 track) {
    (void)bink; (void)track;
    return 0;
}

s32 BinkGetTrackMaxSize(HBINK bink, s32 track) {
    (void)bink; (void)track;
    return 0;
}

s32 BinkGetTrackID(HBINK bink, s32 track) {
    (void)bink; (void)track;
    return 0;
}

void BinkSetVolume(HBINK bink, s32 volume) { (void)bink; (void)volume; }
void BinkSetPan(HBINK bink, s32 left, s32 right) { (void)bink; (void)left; (void)right; }
void BinkSetSpeakerVolumes(HBINK bink, s32* volumes, s32 num) { (void)bink; (void)volumes; (void)num; }
void BinkSetSoundTrack8(HBINK bink, s32 track) { (void)bink; (void)track; }
void BinkSetSoundTrack4(HBINK bink) { (void)bink; }
void BinkSetSoundOnOff(HBINK bink, s32 on) { (void)bink; (void)on; }
void BinkSetVideoOnOff(HBINK bink, s32 on) { (void)bink; (void)on; }
void BinkPause(HBINK bink, s32 pause) { (void)bink; (void)pause; }
void BinkSetWillLoop(HBINK bink, s32 loop) { (void)bink; (void)loop; }
void BinkService(HBINK bink) { (void)bink; }
s32 BinkShouldSkip(HBINK bink) { (void)bink; return 0; }

void BinkSetIO(void* func) { (void)func; }
void BinkSetFrameRate(HBINK bink, s32 rate) { (void)bink; (void)rate; }
void BinkSetSimulate(HBINK bink, s32 speed) { (void)bink; (void)speed; }
void BinkSetIOSize(HBINK bink, s32 size) { (void)bink; (void)size; }
void BinkSetFileOffset(HBINK bink, s32 offset) { (void)bink; (void)offset; }
void BinkSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
}

s32 BinkDDSurfaceType(void* param) { (void)param; return 0; }
s32 BinkDX8SurfaceType(void* param) { (void)param; return 0; }
s32 BinkDX9SurfaceType(void* param) { (void)param; return 0; }
s32 BinkBufferOpen(void* param, s32 w, s32 h, s32 flags) { (void)param; (void)w; (void)h; (void)flags; return 0; }
void BinkBufferSetHWND(void* param) { (void)param; }
s32 BinkBufferClose(void* param) { (void)param; return 0; }
void BinkBufferLock(void* param) { (void)param; }
void BinkBufferUnlock(void* param) { (void)param; }
void BinkBufferSetResolution(void* param, s32 w, s32 h) { (void)param; (void)w; (void)h; }
void BinkBufferCheckWinPos(void* param, s32* x, s32* y) { (void)param; (void)x; (void)y; }
void BinkBufferSetOffset(void* param, s32 x, s32 y) { (void)param; (void)x; (void)y; }
void BinkBufferBlit(void* param, void* buf, s32* rect) { (void)param; (void)buf; (void)rect; }
void BinkBufferSetScale(void* param, s32 w, s32 h) { (void)param; (void)w; (void)h; }
s32 BinkBufferGetDescription(void* param) { (void)param; return 0; }
s32 BinkBufferGetError(void) { return 0; }
void BinkBufferClear(void* param, s32 color) { (void)param; (void)color; }
s32 BinkIsSoftwareCursor(void* param, s32* rect) { (void)param; (void)rect; return 0; }
void BinkCheckCursor(void* param, s32* rect) { (void)param; (void)rect; }
void BinkBufferSetDirectDraw(void* param, void* dd) { (void)param; (void)dd; }
s32 BinkRestoreCursor(void* param) { (void)param; return 0; }

s32 BinkStartAsyncThread(HBINK bink, s32 thread) { (void)bink; (void)thread; return 0; }
void BinkDoFrameAsync(HBINK bink, void* callback, void* user) { (void)bink; (void)callback; (void)user; }
s32 BinkDoFrameAsyncWait(HBINK bink, s32 wait) { (void)bink; (void)wait; return 0; }
void BinkRequestStopAsyncThread(HBINK bink) { (void)bink; }
s32 BinkWaitStopAsyncThread(HBINK bink) { (void)bink; return 0; }
s32 BinkDoFrameAsyncMulti(HBINK* binks, s32 count, void* callback, void* user) {
    (void)binks; (void)count; (void)callback; (void)user; return 0;
}

void BinkSetMixBins(HBINK bink, s32 track, s32* bins, s32 numBins) { (void)bink; (void)track; (void)bins; (void)numBins; }
void BinkSetMixBinVolumes(HBINK bink, s32 track, s32* bins, s32* volumes, s32 numBins) { (void)bink; (void)track; (void)bins; (void)volumes; (void)numBins; }

void ExpandBink(u8* data, u32 size, u32* offsets, s32 numFrames,
    u32 largestFrame, u32* frameSizes, u32* compressedSizes,
    u32 totalCompressed, u32 numAudioTracks, u32* trackSizes,
    u32 flags, void* unused1, void* unused2, void* unused3) {
    (void)data; (void)size; (void)offsets; (void)numFrames;
    (void)largestFrame; (void)frameSizes; (void)compressedSizes;
    (void)totalCompressed; (void)numAudioTracks; (void)trackSizes;
    (void)flags; (void)unused1; (void)unused2; (void)unused3;
}

void ExpandBundleSizes(u8* data, u32* sizes) { (void)data; (void)sizes; }

void RADSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
}

s32 RADTimerRead(void) { return (s32)GetTickCount(); }
void* radmalloc(u32 size) { return bink_malloc(size); }
void radfree(void* ptr) { bink_free(ptr); }

// YUV blit stubs
void YUV_init(void* func) { (void)func; }
void YUV_blit_16a1bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_16a1bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_16a4bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_16a4bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_16bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_16bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_24bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_24bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_24rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_24rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_32abpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_32abpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_32bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_32bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_32rabpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_32rabpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void YUV_blit_32rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_32rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_UYVY(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_UYVY_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_YUY2(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_YUY2_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void YUV_blit_YV12(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }

void BinkUseTelemetry(void* param) { (void)param; }
void BinkUseTmLite(void* param) { (void)param; }
void BinkSetSoundTrack(HBINK bink, s32 track) { (void)bink; (void)track; }
s32 BinkAllocateFrameBuffers(HBINK bink, void* info, s32 count) { (void)bink; (void)info; (void)count; return 0; }
s32 BinkGetGPUDataBuffersInfo(HBINK bink, void* info) { (void)bink; (void)info; return 0; }
s32 BinkRegisterGPUDataBuffers(HBINK bink, void* buffers) { (void)bink; (void)buffers; return 0; }
void BinkSetOSFileCallbacks(void* callbacks) { (void)callbacks; }
void BinkSetLowLevelFileCallbacks(void* callbacks) { (void)callbacks; }
void BinkSetSoundSystem2(void* func, s32 param) { (void)func; (void)param; }
s32 BinkUtilCPUs(void) { return 1; }
void BinkUtilFree(void* ptr) { bink_free(ptr); }
void* BinkUtilMalloc(u32 size) { return bink_malloc(size); }
void* BinkUtilMutexCreate(void) { return CreateMutexA(NULL, FALSE, NULL); }
void BinkUtilMutexDestroy(void* mutex) { if (mutex) CloseHandle(mutex); }
void BinkUtilMutexLock(void* mutex) { if (mutex) WaitForSingleObject(mutex, INFINITE); }
void BinkUtilMutexLockTimeOut(void* mutex, u32 timeout) { if (mutex) WaitForSingleObject(mutex, timeout); }
void BinkUtilMutexUnlock(void* mutex) { if (mutex) ReleaseMutex(mutex); }
