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

// Round-to-nearest-even float/double -> long. CVTSS2SI/CVTSD2SI honor the
// MXCSR rounding mode (default = nearest-even), so values are identical to
// lrintf/lrint — just without the CRT call, its FP-exception bookkeeping
// (nothing observes the flags) and its ~5-10 cycles of overhead. The hot
// audio path converts every output/crossfade sample through these.
// SSE2 is baseline on every MSVC x86/x64 and MinGW __SSE2__ target;
// other compilers fall back to the C library (correct, just slower).
#if defined(_MSC_VER) || defined(__SSE2__)
#include <emmintrin.h>
// _mm_set_ss/_mm_set_sd on an already-computed XMM value folds to a register
// rename (0 cycles), so this is mulss/mulsd + cvtss2si/cvtsd2si.
#define BINK_RNE_F(x) ((long)_mm_cvtss_si32(_mm_set_ss(x)))
#define BINK_RNE_D(x) ((long)_mm_cvtsd_si32(_mm_set_sd(x)))
#else
#include <math.h>
#define BINK_RNE_F(x) lrintf(x)
#define BINK_RNE_D(x) lrint(x)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define BINK_AUDIO_MAX_CHANNELS 6

// Upper bound on blocks decoded from one packet; also caps the pre-sized
// accumulator.
#define BINK_AUDIO_MAX_BLOCKS 256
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

    // Quantization table: 256 entries, (float)pow(10, i*0.0664), no root.
    // (DCT instead indexes the 96-entry bink_Undecibel_table, clamped to 95,
    //  see binkacd.cpp read_channel_data — identical values.)
    float quantTable[256];

    // Previous block data (for overlap-add) — heap-allocated.
    // Both paths crossfade in the s16 domain, so the previous tail is kept
    // as clamped int16. Sized overlapLen * channels (DCT stereo stores the
    // interleaved window, i.e. 2 * overlapLen samples).
    int16_t* prevS16;

    // Work buffers — heap-allocated
    float* coeffs;
    float* output;

    // DCT-III (radfft_idct) work state — heap-allocated, DCT only.
    //   dctTwiddle: frameLen complex, exp(i*pi*m/(2*frameLen))
    //   dctScratch: 2*frameLen complex (the 2N-point inverse DFT workspace)
    float* dctTwiddle;
    float* dctScratch;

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

// Pre-size the accumulator for a packet of up to `samples` per channel.
// Optional: decode still grows the accumulator lazily when needed.
void bink_audio_reserve(BINKAUDIO* audio, int samples);

// Fuzz hook: run the coefficient reader (initial coefficients, band
// quantizers, RLE tail) on a raw buffer, with no packet framing in front of
// it. Returns 0 when the buffer is too short for a block. Used by
// `fuzz --fuzz-audio-coeffs`.
int bink_audio_fuzz_coeffs(BINKAUDIO* audio, const uint8_t* data, int dataSize);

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
