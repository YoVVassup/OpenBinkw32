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

#include <stddef.h>         // offsetof — orig-image boundary asserts
#include "bink_bitstream.h"   // BINKIO_STATE — embedded in BINKSTRUCT at +0x110

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Calling convention — Bink DLL uses __stdcall
// ============================================================================

#define BINKAPI __stdcall
// Calling convention — Bink DLL uses __stdcall (Windows API convention)
// ==========================================================================

#ifndef BINKAPI
#define __stdcall
#endif

// ============================================================================
// noinline — keeps out-of-line copies of small statics so coverage tools
// see their bodies (MSVC /O2 otherwise inlines them without usable line info)
// ============================================================================

#ifndef BINK_NOINLINE
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif
#endif

#define BINK_PLANE_FRONT 64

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
#define BINKFRAMERATE       0x00001000  // same bit as BINKIOSIZE; BinkOpen
                                        // consumes the BinkSetFrameRate
                                        // override when this is set (10008135)
#define BINKNOFRAMEBUFFERS  0x00400000
#define BINKNOTHREADEDIO    0x08000000  // RAD bink.h: no background IO thread

// ============================================================================
// Surface types (flags & 0xF for BinkCopyToBuffer)
// Official names from RAD bink.h v1.9x (via dimhotepus deps/bink/bink.h);
// values verified against original BinkCopyToBuffer switch (Hex-Rays.txt:15212
// masked, :15426 unmasked) - enum matches official header 1:1.
// ============================================================================

#define BINKSURFACEP8       0   // switch default: no blit in CopyToBuffer
#define BINKSURFACE24       1   // YUV_blit_24bpp
#define BINKSURFACE24R      2   // YUV_blit_24rbpp (reversed)
#define BINKSURFACE32       3   // 32bpp BGRx (YUV_blit_32bpp)
#define BINKSURFACE32R      4   // 32bpp RGBx (YUV_blit_32rbpp)
#define BINKSURFACE32A      5   // 32bpp BGRA (YUV_blit_32abpp when alpha)
#define BINKSURFACE32RA     6   // 32bpp RGBA (YUV_blit_32rabpp when alpha)
#define BINKSURFACE4444     7   // YUV_blit_16a4bpp when alpha
#define BINKSURFACE5551     8   // YUV_blit_16a1bpp (1555) when alpha
#define BINKSURFACE555      9   // plain 16bpp (YUV_blit_16bpp)
#define BINKSURFACE565      10  // plain 16bpp (YUV_blit_16bpp)
#define BINKSURFACE655      11  // plain 16bpp (YUV_blit_16bpp, shares case with 9/10/12)
#define BINKSURFACE664      12  // plain 16bpp (YUV_blit_16bpp, shares case with 9/10/11)
#define BINKSURFACEYUY2     13  // YUV_blit_YUY2
#define BINKSURFACEUYVY     14  // YUV_blit_UYVY
#define BINKSURFACEYV12     15  // YUV_blit_YV12
#define BINKSURFACEMASK     0x000F

/* FourCC codes seen in DDPF.dwFourCC when identifying a surface format. */
#define BINKFOURCC_YUY2     0x32595559u  /* 'YUY2' */
#define BINKFOURCC_UYVY     0x59565955u  /* 'UYVY' */
#define BINKFOURCC_YV12     0x32315659u  /* 'YV12' */

// ============================================================================
// Video flags
// ============================================================================

#define BINKALPHA           0x00100000
#define BINKGRAYSCALE       0x00020000  // file is grayscale; orig ExpandBink skips U/V planes
#define BINKNOSKIP          0x00080000
#define BINKOLDFRAMEFORMAT  0x00008000  // BIKf/g/h: no per-plane size prefixes
#define BINKRBINVERT        0x00010000  // BIKf/BIKg marker bit: orig blit swaps the
                                        // trv<->tbu / tgv<->tgu chroma tables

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
    // Number of frames decoded so far (0-based). orig_x.dll keeps the very
    // same counter here but 1-based (1 right after BinkOpen, +1 per
    // BinkNextFrame); we deliberately stay 0-based because FrameNum feeds
    // dozens of index computations (FrameOffsets[b->FrameNum] etc.). No API
    // exposes the raw value, so the off-by-one is invisible to callers.
    u32 FrameNum;
    u32 LastFrameNum;

    // Offset 0x14: Timing
    u32 FrameRate;
    u32 FrameRateDiv;

    // Offset 0x1C: Error state
    s32 ReadError;

    // Offset 0x20: Open flags
    u32 OpenFlags;

    // Offset 0x24: File header Flags (scaling/alpha/grayscale bits;
    // 0x100000 = alpha). Orig keeps hdr.Flags at handle+32 — kept here so
    // the RE'd offsets in the struct layout stay stable.
    u32 BinkType;

    // Offset 0x28: File size info
    // NOTE: we keep hdr.Size+8 here while orig keeps hdr.Size. The extra +8
    // is the .bik magic dword BinkOpen skips before reading the header, and
    // bink_read_frame() relies on it (frameEnd = b->FileSize). Orig's
    // AverageDataRate compensates, so no API output differs.
    u32 FileSize;
    u32 LargestFrameSize;   // kept 0 here: orig stores the header LFS at +0xE8

    // Offset 0x30: Audio info
    u32 SoundSize;

    // +0x34 .. +0xB3 — BinkGetRects emitted-rect area (up to 8 rects,
    // x/y/w/h = 16 bytes each; count in RectCountCache at +0xB4). orig writes sorted
    // rects here (GetRects :16391-16449: min-key x+(y<<16) selection, scale
    // via Scale&0x70000000, clamp against unpadded W/H). Hex-Rays: ONLY
    // BinkGetRects touches handle[13..44]; seqprobe: orig decode CRCs stay
    // identical with/without the stomp, so orig keeps no live state here.
    // Our former named fields relocated to +0x2D4 below.
    u8 _rectArea[128];      // +0x34 .. +0xB3 (u[13..44])

    // Padding to match real Bink DLL struct (928 bytes total).
    // +0xB4 (RectCountCache) = GetRects count cache (-1 = recompute): init at open
    // (bink_container.c), cleared on every video decode (orig :15812).
    // NOTE: orig_x.dll keeps its track count at +0xF0 (see u[60] in the
    // container reader). orig also has unmodeled timing state at
    // +0xB8..+0xEF (u46..u49, RAD-timestamp-ish, run-dependent).
    s32 RectCountCache;     // +0xB4  RectCountCache GetRects rect-count cache (-1 = recompute)
    u32 ReservedB8;         // +0xB8  ReservedB8 (orig-raw timing state, unused)
    u32 YUVBlock;           // +0xBC  YUVBlock +0xBC Y|U|V block base (freed in BinkClose)
    u32 ReservedC0;         // +0xC0  ReservedC0 (unused)
    u32 ReservedC4;         // +0xC4  ReservedC4 (unused)
    u32 ReservedC8;         // +0xC8  ReservedC8 (unused)
    u32 PadW;               // +0xCC  PadW padded width
    u32 PadH;               // +0xD0  PadH padded height
    u32 PadW2;              // +0xD4  PadW2 padded width/2
    u32 PadH2;              // +0xD8  PadH2 padded height/2
    u32 DirtyMap;           // +0xDC  DirtyMap dirty-map pointer
    u32 DirtyMapStride;     // +0xE0  DirtyMapStride dirty-map stride (cw/8)
    u32 DirtyMapBytes;      // +0xE4  DirtyMapBytes dirty-map byte count
    u32 LargestFrame;       // +0xE8  LargestFrame largest frame size (orig stores LFS here)
    u32 NumFrames2;         // +0xEC  NumFrames2 duplicate frame count (hdr.NumFrames2)
    u32 NumTracks;          // +0xF0  orig's track count slot
    u32 Highest1SecRate;    // +0xF4  u[61] 1-sec rate stat
    u32 Highest1SecFrame;   // +0xF8  u[62] 1-sec frame stat
    s32 Paused;             // +0xFC  orig BinkPause slot (:16144 a1+252)
    u8  _padB0b0[4];        // +0x100  u[64] (unused)
    u32 StagingPtr;         // +0x104  StagingPtr staging buffer pointer
    u32 PreloadPtr;         // +0x108  PreloadPtr preload buffer pointer
    u8  _padB0b1[4];        // +0x10C  u[67] (unused)
    // Orig embeds the whole I/O state (0xCC bytes, sub_100011B0) at bink+0x110
    // and the ring pointer/size right after it (+476/+480). Carving the same
    // window here makes the summary/realtime slots we already read (u[77]
    // +308 prefetchedBytes .. io.unread +344 unread) alias onto the live io
    // counters exactly like orig — no copy/sync anywhere.
    BINKIO_STATE io;        // +0x110 (272) .. +0x1DC (476)
    // 476..892: orig-raw slots (rings RingPtr/RingSize, stats, playtime seeds
    // +528/532/536, counters u[141..159]) AND the audio-device block the
    // devopen handlers own: BINK_DEV_OFFSET +0x2A8 = 680..868 — wo/miles
    // devopen do memset(dev, 0, 0xBC) (orig 1002B3FC/1002920A) and write
    // their payload past +0x20, so this window must stay plain pad: no
    // named fields may live here (a field at 724..840 got wiped by open).
        u32 RingPtr;            // +0x1DC  RingPtr ring buffer pointer (freed in close)
    u32 RingSize;           // +0x1E0  RingSize io ring size
    u8  _padB1w[8];         // +0x1E4 .. +0x1EB  u[121]/u[122] (unused, write-only copies removed)
    u8  _padB1a[20];        // +0x1EC .. +0x1FF  u[123..127] (unused)
    u32 PlayedFrames;       // +0x200  PlayedFrames
    u32 FirstFrameTime;     // +0x204  FirstFrameTime
    u32 StatSample;         // +0x208  StatSample
    u32 StartBlitTime;      // +0x20C  StartBlitTime
    u8  _padB1a5[12];       // +0x210  u[132..134] (unused)
    u32 ArmedTime;          // +0x21C  ArmedTime
    u32 SlowestFrameTime;   // +0x220  SlowestFrameTime
    u32 SlowestFrameNum;    // +0x224  SlowestFrameNum
    u32 Slowest2FrameTime;  // +0x228  Slowest2FrameTime
    u32 Slowest2FrameNum;   // +0x22C  Slowest2FrameNum slowest 2nd frame number
    u32 SoundOn;            // +0x230  SoundOn sound on/off flag
    u32 VideoOn;            // +0x234  VideoOn video on/off flag
    u32 HighestMemAmountRaw;// +0x238  u[142] HighestMemAmount raw accumulator
    u32 VideoDecompTime;    // +0x23C  VideoDecompTime video decomp time accumulator
    u32 AudioDecompTime;    // +0x240  AudioDecompTime
    u32 BlitTime;           // +0x244  BlitTime
    u8  _padB1b0[4];        // +0x248  u[146] (unused)
    u32 FileFrameRate;      // +0x24C  FileFrameRate
    u32 FileFrameRateDiv;   // +0x250  FileFrameRateDiv
    u32 LoopFlag;           // +0x254  LoopFlag
    u32 RingCount;          // +0x258  RingCount
    u32 RingShiftBytes;     // +0x25C  RingShiftBytes
    u32 StatRingPtrs[7];    // +0x260  u[152..158]
    u32 Scale;              // +0x27C  Scale
    u32 LastSkipTime;       // +0x280  bink_video_should_skip last time (per-handle)
    u8  _padB1b1[224];      // +0x284 .. +0x363
    u32 SkippedStatus;      // +0x364  SkippedStatus skipped-status gate
    u8  _padB1c0[4];        // +0x368  u[218] (unused)
    u32 AudioPendingCount;  // +0x36C  AudioPendingCount
    u32 AudioPendingPad;    // +0x370  AudioPendingPad
    u32 AudioPendingPadSize;// +0x374  AudioPendingPadSize
    u32 AudioPendingDeadline;// +0x378  AudioPendingDeadline

    // --- Orig playtime / pacing state (was inside _padding) ---
    // Mirrors BinkWait / shouldskip / BinkNextFrame machinery. These are
    // addressed via the orig byte offsets, NOT the named fields below.
    // NOTE: binkw32_1.0q keeps startsynctime/startsyncframe/twoframestime at
    // +528/+532/+536 and skipped_status at +868 (all inside _padding, left
    // untouched here); it has NO skipped_in_a_row field at all, so
    // playSkipInRow is retained only as layout filler and is never used.
    u32 playSyncTime;     // +892  startsynctime (0 => re-init on next use)
    u32 playSyncFrame;    // +896  startsyncframe
    u32 playTwoFramesTime;// +900  twoframestime (2 frames worth of ms)
    u32 playSkipStatus;   // +904  skipped_status_this_frame (0/1/2)
    u32 playVeryDelayed;  // +908  very_delayed (>725 ms late)
    u32 playSkipInRow;    // +912  unused (binary has no such counter)
    u32 playPausedDiff;   // +916  paused_sync_diff
    u32 playLastResync;   // +920  lastresynctime

    // Last frame actually decoded (0-based), -1 = nothing decoded yet.
    // Appended after _padding so orig-RE'd offsets (<928) stay untouched.
    s32 LastDecoded;          // +924 .. +928  — end of the orig handle image

    // ======================================================================
    // Private tail PAST the orig 0x3A0-byte handle image. malloc uses
    // sizeof(BINKSTRUCT) = 0x41C; the reported handle size stays 928:
    // u[142] (HighestMemAmount) and bink_compute_mem's site1 both use the
    // raw 0x3A0 like orig. These 29 fields used to live at +0x34..+0xAF;
    // the rects moved into that window, and the vacated 724..868 span is
    // the dev block (devopen memsets 680..868) — only memory beyond 928
    // is safe. Probes never read past 0x3A0; seqprobe shows orig keeps
    // 724..867 zero, which our pad now matches byte-for-byte.
    // ======================================================================
    s32 BackgroundThread;

    // Frame index table (follows in memory after this struct)
    u32* FrameOffsets;

    // Frame currently held in the +260 staging buffer (orig sub_10008AF0
    // keeps this implicit — staged frame == FrameNum); -1 = nothing staged.
    s32 stagedFrame;

    // Track sizes
    u32* TrackSizes;
    u32* TrackTypes;
    u32* TrackIDs;
    u32* TrackMaxSizes;   // per-track max decoded PCM size (trackInfo[0-3])

    // Audio decoders (one per track)
    void** AudioDecoders;    // BINKAUDIO* array (opaque to avoid header dependency)
    u8** AudioBuffers;       // Decoded PCM buffers (one per track)
    u32 AudioBufferSize;     // Size of each audio buffer
    s32 AudioTrackOpened;    // Currently opened track for BinkGetTrackData (-1 = none)

    // Video decoder state
    void* VideoDecoder;
    int useFFmpeg;  // ABI-reserved slot (original field); always 0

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
    // Usable extent of the +0xBC Y|U|V block: min(planeFb, malloc request)
    // from BinkOpen, so BinkClose bounds the block by what was allocated.
    u32 PlaneBlockBytes;     // tail ends at +1052 (0x41C)
} BINKSTRUCT;

// The orig_x.dll BinkOpen copies exactly 0x3A0 bytes into the handle
// (push 3A0h / rep movs with ecx=0E8h at 10008393-100083C0): that image
// ends at LastDecoded and must stay byte-stable — rects, dev window and
// orig-raw slots all live inside it. Our private fields sit in the tail
// right after (malloc 0x41C; reported handle size stays 0x3A0).
static_assert(offsetof(BINKSTRUCT, BackgroundThread) == 0x3A0,
              "orig handle image must end at 0x3A0; private tail starts right after");
static_assert(sizeof(BINKSTRUCT) == 0x41C,
              "BINKSTRUCT = orig 928-byte image + 124-byte private tail");

/* 16bpp blit surface field layout (555/655/664/5551/4444); shared with the
   unit tests that verify the blit_row_16_* kernels. */
typedef struct {
    int rShift, rBits;
    int gShift, gBits;
    int bShift, bBits;
    int aShift, aBits;
} BLIT16FMT;

static inline u32 bink_scale_open_mode(u32 openFlags) {
    u32 m = (openFlags >> 28) & 7u;
    return (m == 7u) ? 0u : m;
}

static inline u32 bink_scale_blit_mode(const BINKSTRUCT* b, u32 copyFlags) {
    return bink_scale_open_mode(b->OpenFlags) | ((copyFlags >> 28) & 7u);
}

static inline u32 bink_native_w(const BINKSTRUCT* b) {
    u32 m = bink_scale_open_mode(b->OpenFlags);
    return (m == 3u || m == 4u || m == 5u) ? (b->Width / 2u) : b->Width;
}

static inline u32 bink_native_h(const BINKSTRUCT* b) {
    u32 m = bink_scale_open_mode(b->OpenFlags);
    return (m == 1u || m == 2u || m == 4u || m == 5u) ? (b->Height / 2u) : b->Height;
}

// Frame-index record capacity: align16((NumFrames2+1)*4) plus the 0..992 byte
// 32-grid pad orig's sub_10007D50 record appends. One formula, two users:
// bink_container_open() allocates the table with it and BinkOpen() re-derives
// it when moving the table into the bundle pool.
static inline u32 bink_index_cap(u32 numFrames2) {
    if (numFrames2 > (1u << 20)) numFrames2 = (1u << 20);
    u32 indexSize = (numFrames2 + 1u) * 4u;
    return ((indexSize + 15u) & ~15u) + 992u;
}

// Number of u32 slots the allocated frame-index block holds: the
// NumFrames2+1 entries plus the 992-byte pad. NumFrames is a separate header
// field and can be larger than NumFrames2, so every FrameOffsets[] read is
// bounded by this, not by NumFrames (a mutated header would otherwise walk
// the table off its allocation).
static inline u32 bink_index_slots(const BINKSTRUCT* b) {
    return bink_index_cap(b->NumFrames2) / 4u;
}

// ============================================================================
// Sound device descriptor
//
// orig BinkOpen does `lea ecx,[ebx+2A8h]` (1000891B) and passes that address
// as the `dev` argument of the registered DEVOPEN; the first eight dwords it
// fills there are stdcall entry points the API layer calls through:
//   [bink+0x2A8] service   [bink+0x2B0] commit   [bink+0x2B8] pan
//   [bink+0x2AC] getPos    [bink+0x2B4] volume   [bink+0x2BC] pause
//                                                       [bink+0x2C0] on/off
//                                                       [bink+0x2C4] close
// (BinkSetVolume 1000AFD1 reads [bink+0x2B4], BinkSetPan 1000B001 reads
// [bink+0x2B8], BinkSetSoundOnOff 1000B300 reads [bink+0x2C0].)
//
// The waveOut driver (1002B3F0) then writes its own config at fixed offsets
// past the vtable — HDUMP slots 170..196 cover exactly this region, so those
// values (freq 22050, bits 16, channels 2, volume/pan 32767, ...) are what
// the probe compares. The 0xBC-byte block lives inside BINKSTRUCT._padB
// (+0x2A8 .. +0x364) and ends right before skipped_status at +0x364.
// ============================================================================
typedef s32 (__stdcall *BINK_DEVOPEN)(void* dev, u32 freq, u32 bits, u32 channels,
                                      u32 fileFlags, void* bink);
// The `func` BinkSetSoundSystem receives takes one arg and returns the
// DEVOPEN: orig 10007E7E pushes `param` then does a single `call eax`.
typedef void* (__stdcall *BINK_SOUNDSYSFN)(void* param);

typedef struct BINKDEV {
    s32 (__stdcall *service)(struct BINKDEV*);          // +0x00  ret 4
    s32 (__stdcall *getPos)(struct BINKDEV*, void**, s32*); // +0x04  ret 0Ch
    s32 (__stdcall *commit)(struct BINKDEV*, s32);      // +0x08  ret 8
    s32 (__stdcall *setVolume)(struct BINKDEV*, u32);   // +0x0C  ret 8
    s32 (__stdcall *setPan)(struct BINKDEV*, u32);      // +0x10  ret 8
    s32 (__stdcall *setPause)(struct BINKDEV*, s32);    // +0x14  ret 8
    s32 (__stdcall *setOnOff)(struct BINKDEV*, s32);    // +0x18  ret 8
    s32 (__stdcall *close)(struct BINKDEV*);            // +0x1C  ret 4
    // waveOut driver state (1002B3F0 / 1002B4A0 use these exact offsets)
    u32 blockBytes;      // +0x20  blockSize, doubled for 8-bit output
    u32 rsvd024;         // +0x24
    u32 open;            // +0x28  device-open flag
    u32 rsvd02C;         // +0x2C
    u32 freq;            // +0x30  output sample rate
    u32 bits;            // +0x34  8 or 16
    u32 channels;        // +0x38  1 or 2
    u32 volume;          // +0x3C  0..0x7FFF (setVolume scales into this)
    u32 pan;             // +0x40  0..0x10000
    u32 blockCount;      // +0x44  "writing a burst" flag
    u32 paused;          // +0x48
    u32 curBlock;        // +0x4C  -1 when no block is being filled
    u32 lastBlock;       // +0x50
    u32 blockBytesDone;  // +0x54  bytes committed since the last flush
    u32 threshold;       // +0x58  blockBytesDone > threshold -> waveOutWrite
    u32 blockSize;       // +0x5C  bytes per mixer block
    u32 hwave;           // +0x60  HWAVEOUT*
    u32 hdrs;            // +0x64  WAVEHDR array
    u32 sampleBuf;       // +0x68  decoded-sample scratch
    u8  _pad[0x50];      // +0x6C .. +0xBC
} BINKDEV;

static_assert(sizeof(BINKDEV) == 0xBC, "BINKDEV must stay 188 bytes (handle +0x2A8..+0x364)");

// Handle offset of the sound device descriptor.
#define BINK_DEV_OFFSET 0x2A8

// Reports whether `bink` has a live, service-providing audio device assigned.
// A handle with no track, or with a device that exposes no service routine
// (e.g. a test stub), is treated as having no live audio device.
static inline int bink_has_live_audio_device(HBINK bink) {
    if (!bink) return 0;
    if (((s32*)bink)[492 / 4] == -1) return 0;
    return ((BINKDEV*)((u8*)bink + BINK_DEV_OFFSET))->service != NULL;
}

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
s32 BINKAPI BinkGoto(HBINK bink, s32 frame, s32 flags);
s32 BINKAPI BinkGetKeyFrame(HBINK bink, s32 frame, s32 flags);

// --- Copy to buffer ---
s32 BINKAPI BinkCopyToBuffer(HBINK bink, void* buffer, s32 pitch,
                             s32 height, s32 x, s32 y, s32 surface_type);
s32 BINKAPI BinkCopyToBufferRect(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 srcX, s32 srcY,
    s32 srcWidth, s32 srcHeight, s32 flags);
s32 BINKAPI BinkGetRects(HBINK bink, s32 flags);

// --- Audio ---
// BinkSetSoundSystem calls `func(param)` and keeps the DEVOPEN it returns;
// BinkOpenDirectSound/BinkOpenWaveOut/BinkOpenMiles are the funcs that return
// one (orig 1002A9F9 returns 1002AB00, the DirectSound DEVOPEN).
s32 BINKAPI BinkSetSoundSystem(void* func, s32 param);
void* BINKAPI BinkOpenDirectSound(void* param);
void* BINKAPI BinkOpenWaveOut(void* param);
void* BINKAPI BinkOpenMiles(void* param);
// Orig semantics: BinkOpenTrack returns an opaque track object;
// BinkGetTrackData/BinkCloseTrack consume it (not HBINK).
void* BINKAPI BinkOpenTrack(HBINK bink, s32 track);
void BINKAPI BinkCloseTrack(void* track);
s32 BINKAPI BinkGetTrackData(void* track, void* dest);
s32 BINKAPI BinkGetTrackType(HBINK bink, s32 track);
s32 BINKAPI BinkGetTrackMaxSize(HBINK bink, s32 track);
s32 BINKAPI BinkGetTrackID(HBINK bink, s32 track);

// --- Volume/Pan ---
void BINKAPI BinkSetVolume(HBINK bink, s32 volume);
void BINKAPI BinkSetPan(HBINK bink, s32 pan);
void BINKAPI BinkSetSpeakerVolumes(HBINK bink, s32* volumes, s32 numBins, s32* volumes2, s32 numBins2);
s32 BINKAPI BinkSetSoundTrack8(HBINK bink, s32 track);
s32 BINKAPI BinkSetSoundTrack4(HBINK bink);
// orig 10007EF0: takes a track *id* (not an index / not a handle) and stashes
// it in a one-shot global that the next BinkOpen matches against TrackIDs.
// The parameter is declared HBINK only because the export is stdcall @4 — the
// value is a u32 id.
s32 BINKAPI BinkSetSoundTrack(HBINK bink);
s32 BINKAPI BinkSetSoundOnOff(HBINK bink, s32 on);
s32 BINKAPI BinkSetVideoOnOff(HBINK bink, s32 on);

// --- Control ---
void BINKAPI BinkPause(HBINK bink, s32 pause);
void BINKAPI BinkSetWillLoop(HBINK bink, s32 loop);
void BINKAPI BinkService(HBINK bink);
s32 BINKAPI BinkShouldSkip(HBINK bink);

// --- Info ---
void BINKAPI BinkGetSummary(HBINK bink, BINKSUMMARY* summary);
// orig A7E0 (:16212) returns int — the oldest BackRead sample of the window;
// the export is stdcall @12 so the wider return does not change the ABI.
s32 BINKAPI BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran);
void BINKAPI BinkGetPalette(HBINK bink);
s32 BINKAPI BinkGetFrameBuffersInfo(HBINK bink, void* info);
s32 BINKAPI BinkRegisterFrameBuffers(HBINK bink, void* buffers);

// --- Configuration ---
void BINKAPI BinkSetIO(void* func);
// orig 10007EA0: writes the BINKFRAMERATE override globals
// ([1003A070]=rate, [10041A7C]=div). Consumed one-shot by the next
// BinkOpen whose OpenFlags carry 0x1000 (BINKFRAMERATE).
void BINKAPI BinkSetFrameRate(void* rate, void* div);
void BINKAPI BinkSetSimulate(s32 speed);
void BINKAPI BinkSetIOSize(s32 size);
void BINKAPI BinkSetFileOffset(HBINK bink, s32 offset);
void BINKAPI BinkSetMemory(void* mallocFunc, void* freeFunc);

// --- Display ---
s32 BINKAPI BinkDDSurfaceType(void* param);
s32 BINKAPI BinkDX8SurfaceType(void* param);
s32 BINKAPI BinkDX9SurfaceType(void* param);
s32 BINKAPI BinkBufferOpen(void* window, s32 w, s32 h, s32 flags);
s32 BINKAPI BinkBufferSetHWND(void* buff, void* window);
s32 BINKAPI BinkBufferClose(void* param);
s32 BINKAPI BinkBufferLock(void* param);
s32 BINKAPI BinkBufferUnlock(void* param);
s32 BINKAPI BinkBufferSetResolution(s32 x, s32 y, s32 bpp);
void BINKAPI BinkBufferCheckWinPos(void* param, s32* x, s32* y);
s32 BINKAPI BinkBufferSetOffset(void* param, s32 x, s32 y);
void BINKAPI BinkBufferBlit(void* param, void* rect, s32 count);
s32 BINKAPI BinkBufferSetScale(void* param, s32 w, s32 h);
s32 BINKAPI BinkBufferGetDescription(void* param);
s32 BINKAPI BinkBufferGetError(void);
s32 BINKAPI BinkBufferClear(void* param, s32 color);
s32 BINKAPI BinkIsSoftwareCursor(void* surface, void* hbrBackground);
s32 BINKAPI BinkCheckCursor(void* buff, s32 x, s32 y, s32 w, s32 h);
s32 BINKAPI BinkBufferSetDirectDraw(void* param, void* dd);
s32 BINKAPI BinkRestoreCursor(s32 count);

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
