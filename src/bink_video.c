// ============================================================================
// bink_video.c — Bink video decoder (stub)
//
// This is where the actual Bink video decoding algorithm will be implemented.
// Currently a stub that allocates YUV planes but doesn't decode.
//
// The Bink video codec uses:
// - Wavelet-like transforms (not standard DCT)
// - Motion compensation with custom vectors
// - Adaptive entropy coding
// - Special optimizations for game content
//
// Decoding flow:
// 1. Read frame data from file
// 2. Parse frame header (sizes, types)
// 3. Decode video planes (Y, U, V, optionally A)
// 4. Store decoded planes in BINKSTRUCT
// ============================================================================

#include "binkw32.h"
#include "bink_memory.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

// ============================================================================
// Frame timing
// ============================================================================

static u32 get_tick_ms(void) {
    extern s32 __stdcall RADTimerRead(void);
    return (u32)RADTimerRead();
}

// ============================================================================
// Decode frame (stub — allocates planes but doesn't decode data)
// ============================================================================

int bink_video_decode_frame(BINKSTRUCT* bink) {
    if (!bink) return 0;

    // Allocate YUV planes if not already allocated
    u32 ySize = bink_native_w(bink) * bink_native_h(bink);
    u32 uvSize = (bink_native_w(bink) / 2) * (bink_native_h(bink) / 2);

    if (!bink->YPlane) {
        // BinkClose releases these through bink_free, so allocate with the
        // library pair (bink_memory.h) rather than the CRT.
        bink->YPlane = (u8*)bink_malloc(ySize);
        bink->UPlane = (u8*)bink_malloc(uvSize);
        bink->VPlane = (u8*)bink_malloc(uvSize);
    }

    // Try to read frame data from file
    if (bink->FileHandle && bink->FrameOffsets && bink->FrameNum < (s32)bink->NumFrames) {
        u32 frameOffset = bink->FrameOffsets[bink->FrameNum] & 0xFFFFFFFE;
        // Calculate frame data start: 4 (marker) + 40 (header) + numTracks*12 + (numFrames+1)*4
        u32 dataStart = 4 + 40 + bink->NumTracks * 12 + (bink->NumFrames + 1) * 4;

        if (frameOffset > 0 && SetFilePointer(bink->FileHandle, dataStart + frameOffset, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER) {
            // Read frame header (sizes of audio/video packets)
            u32 frameHeader[2] = {0};
            DWORD read = 0;
            ReadFile(bink->FileHandle, frameHeader, 8, &read, NULL);

            // TODO: Parse frame header and decode video data
            // For now, fill with gray (128)
            memset(bink->YPlane, 128, ySize);
            memset(bink->UPlane, 128, uvSize);
            memset(bink->VPlane, 128, uvSize);
        } else {
            // Fallback: fill with gray
            memset(bink->YPlane, 128, ySize);
            memset(bink->UPlane, 128, uvSize);
            memset(bink->VPlane, 128, uvSize);
        }
    } else {
        // No file or no frames — fill with gray
        memset(bink->YPlane, 128, ySize);
        memset(bink->UPlane, 128, uvSize);
        memset(bink->VPlane, 128, uvSize);
    }

    return 1;
}

int bink_video_decode_plane(BINKSTRUCT* bink, int plane) {
    if (!bink) return 0;
    (void)plane;
    // TODO: Decode individual plane
    return bink_video_decode_frame(bink);
}

void bink_video_goto(BINKSTRUCT* bink, int frame) {
    if (!bink) return;
    if (frame < 0) frame = 0;
    if (frame >= (int)bink->NumFrames) frame = (int)bink->NumFrames - 1;
    bink->FrameNum = frame;
}

int bink_video_should_skip(BINKSTRUCT* bink) {
    if (!bink) return 0;
    static u32 lastTime = 0;
    u32 now = (u32)RADTimerRead();
    u32 frameTime = 1000 * bink->FrameRateDiv / bink->FrameRate;
    if (frameTime == 0) frameTime = 33;
    if (now - lastTime < frameTime) {
        return 1;
    }
    lastTime = now;
    return 0;
}
