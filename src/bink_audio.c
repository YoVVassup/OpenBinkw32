// ============================================================================
// bink_audio.c — Bink audio decoder (stub)
//
// Bink Audio uses either DCT or FFT-based compression.
// Track flags bit 12: 0=FFT, 1=DCT
// Track flags bit 13: stereo flag
// ============================================================================

#include "binkw32.h"
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Audio initialization
// ============================================================================

int bink_audio_init(BINKSTRUCT* bink) {
    if (!bink || bink->NumTracks == 0) return 0;
    // TODO: Initialize audio tracks
    return 1;
}

// ============================================================================
// Audio decode (called after video decode)
// ============================================================================

void bink_audio_decode(BINKSTRUCT* bink) {
    if (!bink) return;
    // TODO: Decode audio data for current frame
}

// ============================================================================
// Audio cleanup
// ============================================================================

void bink_audio_close(BINKSTRUCT* bink) {
    if (!bink) return;
    // TODO: Free audio resources
}
