#pragma once
// ============================================================================
// bink_audio.h — Bink audio decoder
//
// Supports both DCT and RDFT variants:
//   - BINKAUDIO_DCT:  up to 6 channels, uses DCT transform
//   - BINKAUDIO_RDFT: up to 2 channels, uses RDFT (interleaved)
//
// Frame structure (per channel):
//   1. Read 2 initial coefficients (DC + first AC)
//   2. Read quantization table (num_bands × 8 bits → exp lookup)
//   3. Read coefficients with RLE + variable-width coding
//   4. Apply DCT/RDFT transform
//   5. Overlap-add with previous block
//
// Based on Bink audio specification and public reference implementations.
// ============================================================================

#ifndef BINK_AUDIO_H
#define BINK_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BINK_AUDIO_MAX_CHANNELS 6
#define BINK_AUDIO_MAX_FRAME_LEN 4096

typedef struct {
    // Config
    int sampleRate;
    int channels;
    int useDct;         // 1 = DCT variant, 0 = RDFT variant
    int version;        // 'b' or 'i'/'k'

    // Transform parameters
    int frameLen;       // transform size (512, 1024, or 2048)
    int overlapLen;     // frameLen / 16
    int blockSize;      // (frameLen - overlapLen) * channels
    int numBands;       // number of frequency bands (up to 25)
    float root;         // normalization factor

    // Band boundaries
    unsigned int bands[26];

    // Quantization table (RDFT: 256 entries, (float)pow(10, i*0.0664) —
    // orig builds it per-band without root; DCT: 96 entries expf()*root)
    float quantTable[256];

    // Previous block data (for overlap-add) — heap-allocated
    float* previous;
    // RDFT path: orig crossfades in s16 domain (sub_100289B0) — previous
    // block tail stored as clamped int16 (a1+9348 in orig context).
    int16_t* prevS16;

    // Work buffers — heap-allocated
    float* coeffs;
    float* output;

    // Accumulated output of all blocks decoded in the last decode call
    // (one packet may contain many blocks; see bink_audio_decode)
    float* acc[BINK_AUDIO_MAX_CHANNELS];  // per-channel sample planes
    int accCap;                           // per-channel capacity (samples)
    int accLen;                           // per-channel samples (last call)

    // Ooura RDFT state (bink_rdft.c). Tables built lazily (ip[0]==0).
    // Sized for the max RDFT transform: frameLen <= 4096
    // (w needs n/2+1 = 2049 floats, ip needs 2+sqrt(n/2) ~ 34 ints).
    int rdftIp[48];
    float rdftW[2056];
    float rdftA[BINK_AUDIO_MAX_FRAME_LEN + 2];

    // State
    int first;
} BINKAUDIO;

// Initialize audio decoder
// sampleRate: audio sample rate (e.g. 22050, 44100)
// channels: number of channels (1-6 for DCT, 1-2 for RDFT)
// useDct: 1 = DCT variant, 0 = RDFT variant
// Returns 1 on success
int bink_audio_init(BINKAUDIO* audio, int sampleRate, int channels, int useDct);

// Decode one audio block from bitstream data
// Input: compressed audio data (after skipping 4-byte size field)
// Output: PCM samples in audio->output (interleaved or planar)
// Returns number of samples decoded, 0 on error
int bink_audio_decode(BINKAUDIO* audio, const uint8_t* data, int dataSize);

// Free audio decoder resources
void bink_audio_free(BINKAUDIO* audio);

// Get block size (number of samples per decode call)
int bink_audio_get_block_size(BINKAUDIO* audio);

// Get output buffer (planar float samples)
float* bink_audio_get_output(BINKAUDIO* audio, int channel);

#ifdef __cplusplus
}
#endif

#endif // BINK_AUDIO_H
