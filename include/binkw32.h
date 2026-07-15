#pragma once
// ============================================================================
// binkw32.h — Bink 1.x API definitions (clean-room reimplementation)
//
// Based on publicly available information:
// - wiki.multimedia.cx/index.php/Bink_Container
// - Bink 1.0p SDK headers (github.com/CMR2Decomp/bink-sdk-1.0p)
// - Reverse engineering of binkplay.exe and binkw32_1.0q.dll
//
// This header defines the public API that the DLL exports.
// ============================================================================

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Calling convention — Bink DLL uses __stdcall
// ============================================================================

#define BINKAPI __stdcall
// Calling convention — Bink DLL uses __stdcall (Windows API convention)
// ============================================================================

#ifndef BINKAPI
#define __stdcall
#endif

// ============================================================================
// Basic types
// ============================================================================

typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef short s16;
typedef unsigned char u8;

// ============================================================================
// Bink handle (opaque pointer to internal state)
// ============================================================================

typedef struct BINK* HBINK;

// ============================================================================
// Bink file header (44 bytes, on disk)
// ============================================================================

#pragma pack(push, 1)
typedef struct {
    u32 Size;           // File size - 8
    u32 NumFrames;      // Number of frames
    u32 LargestFrame;   // Largest frame size in bytes
    u32 NumFrames2;     // Number of frames (duplicate)
    u32 Width;          // Video width (<=32767)
    u32 Height;         // Video height (<=32767)
    u32 FrameRate;      // FPS dividend
    u32 FrameRateDiv;   // FPS divider
    u32 Flags;          // Video flags (scaling, alpha, grayscale)
    u32 NumTracks;      // Number of audio tracks (<=256)
} BINKHDR;
#pragma pack(pop)

// ============================================================================
// Bink summary structure
// ============================================================================

typedef struct {
    s32 Width;
    s32 Height;
    s32 TotalTime;
    s32 FileFrameRate;
    s32 FileFrameRateDiv;
    s32 FrameRate;
    s32 FrameRateDiv;
    s32 TotalOpenTime;
    s32 TotalFrames;
    s32 TotalPlayedFrames;
    s32 SkippedFrames;
    s32 SkippedBlits;
    s32 SoundSkips;
    s32 TotalBlitTime;
    s32 TotalReadTime;
    s32 TotalVideoDecompTime;
    s32 TotalAudioDecompTime;
    s32 TotalIdleReadTime;
    s32 TotalBackReadTime;
    s32 TotalReadSpeed;
    s32 SlowestFrameTime;
    s32 Slowest2FrameTime;
    s32 SlowestFrameNum;
    s32 Slowest2FrameNum;
    s32 AverageDataRate;
    s32 AverageFrameSize;
    s32 HighestMemAmount;
    s32 TotalIOMemory;
    s32 HighestIOUsed;
    s32 Highest1SecRate;
    s32 Highest1SecFrame;
} BINKSUMMARY;

// ============================================================================
// Open flags
// ============================================================================

#define BINKFILEHANDLE      0x00800000
#define BINKFROMMEMORY      0x04000000
#define BINKPRELOADALL      0x00002000
#define BINKIOSIZE          0x00001000
#define BINKNOFRAMEBUFFERS  0x00400000

// ============================================================================
// Surface types (flags & 7 for BinkCopyToBuffer)
// ============================================================================

#define BINKSURFACE8P       0
#define BINKSURFACE24       1
#define BINKSURFACE24R      2
#define BINKSURFACE32       3
#define BINKSURFACE32A      4
#define BINKSURFACE4444     5
#define BINKSURFACE565      10
#define BINKSURFACE555      11
#define BINKSURFACE5551     12
#define BINKSURFACEYV12     15
#define BINKSURFACEUYVY     16
#define BINKSURFACEYUY2     17
#define BINKSURFACEMASK     0x000F

// ============================================================================
// Video flags
// ============================================================================

#define BINKALPHA           0x00100000
#define BINKGRAYSCALE       0x00020000
#define BINKNOSKIP          0x00000080

// Scaling flags (bits 28-31)
#define BINKVIDEODOUBLING   0x10000000
#define BINKVIDEOINTERLACE  0x20000000
#define BINKWIDTHDOUBLING   0x40000000

// ============================================================================
// Audio track info
// ============================================================================

typedef struct {
    u16 Flags;          // bit 13=stereo, bit 12=DCT vs FFT
    u16 SampleRate;
} BINKAUDIOTRACK;

// ============================================================================
// Internal BINK structure (what HBINK points to)
//
// This is the main state structure. Layout based on reverse engineering
// of binkw32_1.0q.dll. Fields at known offsets.
// ============================================================================

typedef struct BINK {
    // Offset 0x00: Video dimensions
    u32 Width;
    u32 Height;

    // Offset 0x08: Frame info
    u32 NumFrames;
    u32 FrameNum;
    u32 LastFrameNum;

    // Offset 0x14: Timing
    u32 FrameRate;
    u32 FrameRateDiv;

    // Offset 0x1C: Error state
    s32 ReadError;

    // Offset 0x20: Open flags
    u32 OpenFlags;

    // Offset 0x24: Bink type / codec revision
    u32 BinkType;

    // Offset 0x28: File size info
    u32 FileSize;
    u32 LargestFrameSize;

    // Offset 0x30: Audio info
    u32 SoundSize;
    u32 NumTracks;

    // Offset 0x38: Internal state
    s32 Paused;
    s32 BackgroundThread;

    // Frame index table (follows in memory after this struct)
    u32* FrameOffsets;

    // Track sizes
    u32* TrackSizes;
    u32* TrackTypes;
    u32* TrackIDs;

    // Audio decoders (one per track)
    void** AudioDecoders;    // BINKAUDIO* array (opaque to avoid header dependency)
    u8** AudioBuffers;       // Decoded PCM buffers (one per track)
    u32 AudioBufferSize;     // Size of each audio buffer
    s32 AudioTrackOpened;    // Currently opened track for BinkGetTrackData (-1 = none)

    // Video decoder state
    void* VideoDecoder;

    // Internal frame buffers
    u8* YPlane;
    u8* UPlane;
    u8* VPlane;
    u8* APlane;

    // Working buffers
    u8* TempBuffer;
    u32 TempBufferSize;

    // Read buffer
    u8* ReadBuffer;
    u32 ReadBufferSize;
    u32 ReadBufferPos;

    // File handle
    void* FileHandle;
    u32 FileOffset;
    int UseHandle;  // 1 if file handle was provided by caller (BINKFILEHANDLE)
    u32 HandleBaseOffset;  // File position where .bik data starts (for BINKFILEHANDLE mode)

    // Plane strides (set during decode)
    int yStride;
    int uvStride;

    // Frame data pointer
    u8* FrameData;
    u32 FrameDataSize;

    // Padding to match real Bink DLL struct (928 bytes total)
    // Named fields end at offset 168, need 928-168=760 bytes padding
    // Game accesses fields at +492/+680/+692/+868 within this range
    u8 _padding[760];
} BINKSTRUCT;

// ============================================================================
// API Functions
//
// These are the exported functions. The DLL implements each of these.
// ============================================================================

// --- Core ---
HBINK BINKAPI BinkOpen(const char* filename, u32 flags);
HBINK BINKAPI BinkOpenWithOptions(const char* filename, u32 flags, void* unused);
void BINKAPI BinkClose(HBINK bink);

// --- Video decoding ---
s32 BINKAPI BinkDoFrame(HBINK bink);
s32 BINKAPI BinkDoFramePlane(HBINK bink, s32 plane);
void BINKAPI BinkNextFrame(HBINK bink);
s32 BINKAPI BinkWait(HBINK bink);
void BINKAPI BinkGoto(HBINK bink, s32 frame, s32 flags);
s32 BINKAPI BinkGetKeyFrame(HBINK bink, s32 frame, s32 flags);

// --- Copy to buffer ---
s32 BINKAPI BinkCopyToBuffer(HBINK bink, void* buffer, s32 pitch,
                             s32 height, s32 x, s32 y, s32 surface_type);
s32 BINKAPI BinkCopyToBufferRect(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 srcX, s32 srcY,
    s32 srcWidth, s32 srcHeight, s32 flags);
s32 BINKAPI BinkGetRects(HBINK bink, s32 flags);

// --- Audio ---
s32 BINKAPI BinkSetSoundSystem(void* func, s32 param);
void BINKAPI BinkOpenDirectSound(void* param);
void BINKAPI BinkOpenWaveOut(void* param);
void BINKAPI BinkOpenMiles(void* param);
s32 BINKAPI BinkOpenTrack(HBINK bink, s32 track);
void BINKAPI BinkCloseTrack(HBINK bink);
s32 BINKAPI BinkGetTrackData(HBINK bink, s32 track);
s32 BINKAPI BinkGetTrackType(HBINK bink, s32 track);
s32 BINKAPI BinkGetTrackMaxSize(HBINK bink, s32 track);
s32 BINKAPI BinkGetTrackID(HBINK bink, s32 track);

// --- Volume/Pan ---
void BINKAPI BinkSetVolume(HBINK bink, s32 volume);
void BINKAPI BinkSetPan(HBINK bink, s32 pan);
void BINKAPI BinkSetSpeakerVolumes(HBINK bink, s32* volumes, s32 numBins, s32* volumes2, s32 numBins2);
s32 BINKAPI BinkSetSoundTrack8(HBINK bink, s32 track);
s32 BINKAPI BinkSetSoundTrack4(HBINK bink);
void BINKAPI BinkSetSoundOnOff(HBINK bink, s32 on);
void BINKAPI BinkSetVideoOnOff(HBINK bink, s32 on);

// --- Control ---
void BINKAPI BinkPause(HBINK bink, s32 pause);
void BINKAPI BinkSetWillLoop(HBINK bink, s32 loop);
void BINKAPI BinkService(HBINK bink);
s32 BINKAPI BinkShouldSkip(HBINK bink);

// --- Info ---
void BINKAPI BinkGetSummary(HBINK bink, BINKSUMMARY* summary);
void BINKAPI BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran);
void BINKAPI BinkGetPalette(HBINK bink);
s32 BINKAPI BinkGetFrameBuffersInfo(HBINK bink, void* info);
s32 BINKAPI BinkRegisterFrameBuffers(HBINK bink, void* buffers);

// --- Configuration ---
void BINKAPI BinkSetIO(void* func);
void BINKAPI BinkSetFrameRate(HBINK bink, s32 rate);
void BINKAPI BinkSetSimulate(s32 speed);
void BINKAPI BinkSetIOSize(s32 size);
void BINKAPI BinkSetFileOffset(HBINK bink, s32 offset);
void BINKAPI BinkSetMemory(void* mallocFunc, void* freeFunc);

// --- Display ---
s32 BINKAPI BinkDDSurfaceType(void* param);
s32 BINKAPI BinkDX8SurfaceType(void* param);
s32 BINKAPI BinkDX9SurfaceType(void* param);
s32 BINKAPI BinkBufferOpen(void* param, s32 w, s32 h, s32 flags);
void BINKAPI BinkBufferSetHWND(HBINK bink, void* hwnd);
s32 BINKAPI BinkBufferClose(void* param);
void BINKAPI BinkBufferLock(void* param);
void BINKAPI BinkBufferUnlock(void* param);
void BINKAPI BinkBufferSetResolution(void* param, s32 w, s32 h);
void BINKAPI BinkBufferCheckWinPos(void* param, s32* x, s32* y);
void BINKAPI BinkBufferSetOffset(void* param, s32 x, s32 y);
void BINKAPI BinkBufferBlit(void* param, void* buf, s32* rect);
void BINKAPI BinkBufferSetScale(void* param, s32 w, s32 h);
s32 BINKAPI BinkBufferGetDescription(void* param);
s32 BINKAPI BinkBufferGetError(void);
void BINKAPI BinkBufferClear(void* param, s32 color);
s32 BINKAPI BinkIsSoftwareCursor(void* param, s32* rect);
void BINKAPI BinkCheckCursor(void* a, void* b, void* c, void* d, void* e);
void BINKAPI BinkBufferSetDirectDraw(void* param, void* dd);
s32 BINKAPI BinkRestoreCursor(void* param);

// --- Async ---
s32 BINKAPI BinkStartAsyncThread(HBINK bink, s32 thread);
void BINKAPI BinkDoFrameAsync(HBINK bink, void* callback, void* user);
s32 BINKAPI BinkDoFrameAsyncWait(HBINK bink, s32 wait);
void BINKAPI BinkRequestStopAsyncThread(HBINK bink);
s32 BINKAPI BinkWaitStopAsyncThread(HBINK bink);
s32 BINKAPI BinkDoFrameAsyncMulti(HBINK* binks, s32 count, void* callback, void* user);

// --- Misc ---
void BINKAPI BinkFreeGlobals(void);
void BINKAPI BinkGetPlatformInfo(void* info);
s32 BINKAPI BinkLogoAddress(void);
s32 BINKAPI BinkGetError(void);
void BINKAPI BinkSetError(const char* error);
const char* BINKAPI BinkGetErrorString(void);

// --- Mix bins ---
void BINKAPI BinkSetMixBins(HBINK bink, s32 track, s32* bins, s32 numBins);
void BINKAPI BinkSetMixBinVolumes(HBINK bink, s32 track, s32* bins, s32* volumes, s32 numBins);

// --- Expand (compressed data) ---
void BINKAPI ExpandBink(u8* data, u32 size, u32* offsets, s32 numFrames,
    u32 largestFrame, u32* frameSizes, u32* compressedSizes,
    u32 totalCompressed, u32 numAudioTracks, u32* trackSizes,
    u32 flags, void* unused1, void* unused2, void* unused3);
void BINKAPI ExpandBundleSizes(u8* data, u32* sizes);

// --- RAD memory ---
void BINKAPI RADSetMemory(void* mallocFunc, void* freeFunc);
s32 BINKAPI RADTimerRead(void);
void* BINKAPI radmalloc(u32 size);
void BINKAPI radfree(void* ptr);

// --- YUV blit functions ---
void BINKAPI YUV_init(void* func);
void BINKAPI YUV_blit_16a1bpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* unused);
void BINKAPI YUV_blit_16a1bpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* mask);
void BINKAPI YUV_blit_16a4bpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* unused);
void BINKAPI YUV_blit_16a4bpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* mask);
void BINKAPI YUV_blit_16bpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_16bpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_24bpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_24bpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_24rbpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_24rbpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_32abpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* unused);
void BINKAPI YUV_blit_32abpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* mask);
void BINKAPI YUV_blit_32bpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_32bpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_32rabpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* unused);
void BINKAPI YUV_blit_32rabpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* mask);
void BINKAPI YUV_blit_32rbpp(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_32rbpp_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_UYVY(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_UYVY_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_YUY2(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_YUY2_mask(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags);
void BINKAPI YUV_blit_YV12(void* dst, s32 dp, s32 dw, s32 dh, void* src, s32 sp, s32 sw, s32 sh, s32 x, s32 y, s32 flags, s32 sflags, void* unused);

// --- Telemetry/TmLite ---
void BINKAPI BinkUseTelemetry(void* param);
void BINKAPI BinkUseTmLite(void* param);

// --- Misc extras ---
s32 BINKAPI BinkSetSoundTrack(HBINK bink);
s32 BINKAPI BinkAllocateFrameBuffers(HBINK bink, void* info, s32 count);
s32 BINKAPI BinkGetGPUDataBuffersInfo(HBINK bink, void* info);
s32 BINKAPI BinkRegisterGPUDataBuffers(HBINK bink, void* buffers);
void BINKAPI BinkSetOSFileCallbacks(void* callbacks);
void BINKAPI BinkSetLowLevelFileCallbacks(void* callbacks);
void BINKAPI BinkSetSoundSystem2(void* func, s32 param);
s32 BINKAPI BinkUtilCPUs(void);
void BINKAPI BinkUtilFree(void* ptr);
void* BINKAPI BinkUtilMalloc(u32 size);
void* BINKAPI BinkUtilMutexCreate(void);
void BINKAPI BinkUtilMutexDestroy(void* mutex);
void BINKAPI BinkUtilMutexLock(void* mutex);
void BINKAPI BinkUtilMutexLockTimeOut(void* mutex, u32 timeout);
void BINKAPI BinkUtilMutexUnlock(void* mutex);

#ifdef __cplusplus
}
#endif
