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

    // Quantization table (96 entries, exp-based)
    float quantTable[96];

    // Previous block data (for overlap-add) — heap-allocated
    float* previous;

    // Work buffers — heap-allocated
    float* coeffs;
    float* output;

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
