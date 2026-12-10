// ============================================================================
// bink_video.c — Bink video decode-frame fallback (gray fill)
//
// Used by BinkDoFrame on frames that do not go through the real decoder
// (dataless frames, non-key fallback). Allocates Y/U/V planes on first use
// and fills them with gray (128). No file I/O and no TODO decode path.
// ============================================================================

#include "binkw32.h"
#include "bink_memory.h"
#include <string.h>

int bink_video_decode_frame(BINKSTRUCT* bink) {
    if (!bink) return 0;

    u32 ySize = bink_native_w(bink) * bink_native_h(bink);
    u32 uvSize = (bink_native_w(bink) / 2) * (bink_native_h(bink) / 2);

    if (!bink->YPlane) {
        bink->YPlane = (u8*)bink_malloc(ySize);
        bink->UPlane = (u8*)bink_malloc(uvSize);
        bink->VPlane = (u8*)bink_malloc(uvSize);
    }

    if (bink->YPlane) memset(bink->YPlane, 128, ySize);
    if (bink->UPlane) memset(bink->UPlane, 128, uvSize);
    if (bink->VPlane) memset(bink->VPlane, 128, uvSize);

    return 1;
}

int bink_video_decode_plane(BINKSTRUCT* bink, int plane) {
    if (!bink) return 0;
    (void)plane;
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
    u32 now = (u32)RADTimerRead();
    u32 frameTime = 1000 * bink->FrameRateDiv / bink->FrameRate;
    if (frameTime == 0) frameTime = 33;
    if (now - bink->LastSkipTime < frameTime) {
        return 1;
    }
    bink->LastSkipTime = now;
    return 0;
}
