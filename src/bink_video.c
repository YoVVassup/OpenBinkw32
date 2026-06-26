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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Frame timing
// ============================================================================

static u32 get_tick_ms(void) {
    return GetTickCount();
}

// ============================================================================
// Decode frame (stub — allocates planes but doesn't decode data)
// ============================================================================

int bink_video_decode_frame(BINKSTRUCT* bink) {
    if (!bink) return 0;

    // Allocate YUV planes if not already allocated
    u32 ySize = bink->Width * bink->Height;
    u32 uvSize = (bink->Width / 2) * (bink->Height / 2);

    if (!bink->YPlane) {
        bink->YPlane = (u8*)calloc(1, ySize);
        bink->UPlane = (u8*)calloc(1, uvSize);
        bink->VPlane = (u8*)calloc(1, uvSize);
    }

    // TODO: Read frame data from file
    // TODO: Parse frame header
    // TODO: Decode video planes using Bink codec
    // TODO: Store decoded planes

    // For now, fill with gray (128) so we can test the pipeline
    if (bink->YPlane) memset(bink->YPlane, 128, ySize);
    if (bink->UPlane) memset(bink->UPlane, 128, uvSize);
    if (bink->VPlane) memset(bink->VPlane, 128, uvSize);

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
    // Simple frame timing
    static u32 lastTime = 0;
    u32 now = get_tick_ms();
    u32 frameTime = 1000 * bink->FrameRateDiv / bink->FrameRate;
    if (now - lastTime < frameTime) {
        return 1; // skip
    }
    lastTime = now;
    return 0;
}
