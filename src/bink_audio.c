// ============================================================================
// bink_audio.c — Bink audio decoder
//
// Implements both DCT and RDFT audio variants.
// Algorithm based on public Bink audio specification.
// ============================================================================

#include "bink_audio.h"
#include "bink_bitstream.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

// bink_malloc and bink_free are defined in binkw32.c
extern void* bink_malloc(unsigned int size);
extern void bink_free(void* ptr);
#include <stdio.h>
extern FILE* g_binkLog;
#include <string.h>
#include <math.h>

// WMA critical frequencies for band calculation
static const uint16_t wma_critical_freqs[25] = {
    100, 200, 300, 400, 510, 630, 770, 920,
    1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150,
    3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500,
    24500
};

// RLE length table for non-version-b audio
static const uint8_t rle_length_tab[16] = {
    2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 32, 64
};

// ============================================================================
// Helper: read a float from bitstream (non-version-b)
// 5-bit power + 23-bit mantissa + sign
// ============================================================================

static float get_float(BINKBITSTREAM* bs) {
    int power = bink_bs_read_bits(bs, 5);
    uint32_t mantissa = bink_bs_read_bits(bs, 23);
    float f = ldexpf((float)mantissa, power - 23);
    if (bink_bs_read_bit(bs))
        f = -f;
    return f;
}

// ============================================================================
// Complex number type for FFT
// ============================================================================

typedef struct { float re; float im; } cmplx_f;

// ============================================================================
// Radix-2 FFT (in-place, decimation-in-time)
// Input: n complex samples in data[]
// Output: n complex DFT coefficients in data[]
// ============================================================================

static void fft_radix2(cmplx_f* data, int n, int inverse) {
    // Bit-reversal permutation
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            cmplx_f tmp = data[i];
            data[i] = data[j];
            data[j] = tmp;
        }
    }

    // Butterfly stages
    for (int len = 2; len <= n; len <<= 1) {
        float angle = (inverse ? 1.0f : -1.0f) * 2.0f * 3.14159265358979323846f / len;
        cmplx_f wn = { cosf(angle), sinf(angle) };

        for (int i = 0; i < n; i += len) {
            cmplx_f w = { 1.0f, 0.0f };
            for (int j = 0; j < len / 2; j++) {
                cmplx_f u = data[i + j];
                cmplx_f t = {
                    w.re * data[i + j + len/2].re - w.im * data[i + j + len/2].im,
                    w.re * data[i + j + len/2].im + w.im * data[i + j + len/2].re
                };
                data[i + j].re = u.re + t.re;
                data[i + j].im = u.im + t.im;
                data[i + j + len/2].re = u.re - t.re;
                data[i + j + len/2].im = u.im - t.im;
                float new_re = w.re * wn.re - w.im * wn.im;
                float new_im = w.re * wn.im + w.im * wn.re;
                w.re = new_re;
                w.im = new_im;
            }
        }
    }

    // Scale for inverse
    if (inverse) {
        float scale = 1.0f / n;
        for (int i = 0; i < n; i++) {
            data[i].re *= scale;
            data[i].im *= scale;
        }
    }
}

// ============================================================================
// Inverse RDFT: frequency-domain to time-domain for Bink audio
//
// Bink RDFT layout (after coefficient manipulation in decode_block):
//   coeffs[0..frameLen+1] = frameLen+2 floats = (frameLen/2+1) complex values
//   [re0, im0, re1, im1, ..., re(N/2), im(N/2)]
//
// FFmpeg uses av_tx_init(AV_TX_FLOAT_RDFT, inverse=1, scale=0.5):
//   Input: N/2+1 complex values
//   Output: N real time-domain values
//   Scale: 0.5 (replaces standard 1/N normalization)
//
// Implementation: conjugate-mirror to full N-point array, inverse FFT, scale.
//   1. Copy N/2+1 positive-frequency complex values
//   2. Mirror: X[N-k] = X[k]* (conjugate symmetry for real output)
//   3. Inverse FFT (our fft_radix2 with inverse=1, divides by N)
//   4. Multiply by N/2 to apply FFmpeg's scale=0.5 factor
// ============================================================================

static void inverse_rdft(float* out, const float* in, int N) {
    cmplx_f* buf = (cmplx_f*)bink_malloc(N * sizeof(cmplx_f));

    for (int k = 0; k <= N / 2; k++) {
        buf[k].re = in[2 * k];
        buf[k].im = in[2 * k + 1];
    }
    for (int k = 1; k < N / 2; k++) {
        buf[N - k].re = buf[k].re;
        buf[N - k].im = -buf[k].im;
    }

    fft_radix2(buf, N, 1);

    for (int i = 0; i < N; i++) {
        out[i] = buf[i].re * ((float)N / 2.0f);
    }

    bink_free(buf);
}

// ============================================================================
// DCT-II: Type-II Discrete Cosine Transform for Bink audio
//
// DCT-II[k] = sum_{n=0}^{N-1} x[n] * cos(pi*k*(2n+1)/(2N))
//
// Implemented via FFT:
//   1. Reorder input: even-indexed samples in first half, odd in second (reversed)
//   2. Apply FFT
//   3. Multiply by twiddle factors
// ============================================================================

static void dct_ii(float* out, const float* in, int n) {
    cmplx_f* buf = (cmplx_f*)bink_malloc(n * sizeof(cmplx_f));

    // Step 1: Reorder input for DCT via FFT
    // Place even-indexed samples in first half, odd-indexed in second half (reversed)
    for (int i = 0; i < n / 2; i++) {
        buf[i].re = in[2 * i];
        buf[n / 2 + i].re = in[2 * (n / 2 - 1 - i) + 1];
    }
    // All imaginary parts are zero

    // Step 2: Forward FFT
    fft_radix2(buf, n, 0);

    // Step 3: Multiply by twiddle factors to get DCT-II
    // twiddle[k] = 2 * cos(pi * k / (2*n)) - i * 2 * sin(pi * k / (2*n))
    // = 2 * exp(-i * pi * k / (2*n))
    for (int k = 0; k < n; k++) {
        float angle = 3.14159265358979323846f * k / (2.0f * n);
        float cos_a = cosf(angle);
        float sin_a = sinf(angle);
        // Multiply: result = buf[k] * (cos_a - i*sin_a) * 2
        float re = 2.0f * (buf[k].re * cos_a + buf[k].im * sin_a);
        float im = 2.0f * (buf[k].im * cos_a - buf[k].re * sin_a);
        out[k] = re;  // DCT-II output is real
    }

    bink_free(buf);
}

// ============================================================================
// Initialize audio decoder
// ============================================================================

int bink_audio_init(BINKAUDIO* audio, int sampleRate, int channels, int useDct) {
    if (!audio) return 0;

    memset(audio, 0, sizeof(BINKAUDIO));
    audio->channels = channels;
    audio->useDct = useDct;
    audio->first = 1;

    // Determine frame length based on sample rate
    int frameLenBits;
    if (sampleRate < 22050)
        frameLenBits = 9;
    else if (sampleRate < 44100)
        frameLenBits = 10;
    else
        frameLenBits = 11;

    if (!useDct && channels > 1) {
        frameLenBits += 1;  // log2(channels) for RDFT
        sampleRate *= channels;  // Match FFmpeg: RDFT interleaves channels
    }

    audio->sampleRate = sampleRate;
    audio->frameLen = 1 << frameLenBits;
    audio->overlapLen = audio->frameLen / 16;
    audio->blockSize = (audio->frameLen - audio->overlapLen);
    if (!useDct && channels > 1)
        audio->blockSize /= channels;

    // Root normalization
    float sqrtN = sqrtf((float)audio->frameLen);
    if (useDct)
        audio->root = audio->frameLen / (sqrtN * 32768.0f);
    else
        audio->root = 2.0f / (sqrtN * 32768.0f);

    // Quantization table: exp(i * 0.15289) * root
    for (int i = 0; i < 96; i++) {
        audio->quantTable[i] = expf(i * 0.15289164787221953823f) * audio->root;
    }

    // Calculate number of frequency bands
    int sampleRateHalf = (sampleRate + 1) / 2;
    audio->numBands = 1;
    for (int i = 1; i < 25; i++) {
        if (sampleRateHalf <= wma_critical_freqs[i - 1])
            break;
        audio->numBands++;
    }

    // Populate band boundaries
    audio->bands[0] = 2;
    for (int i = 1; i < audio->numBands; i++) {
        audio->bands[i] = (wma_critical_freqs[i - 1] * audio->frameLen / sampleRateHalf) & ~1;
    }
    audio->bands[audio->numBands] = audio->frameLen;

    // Allocate heap buffers
    int prevSize = BINK_AUDIO_MAX_CHANNELS * audio->overlapLen;
    int coeffsSize = audio->frameLen + 2;
    int outputSize = BINK_AUDIO_MAX_CHANNELS * audio->frameLen;
    audio->previous = (float*)bink_malloc(prevSize * sizeof(float));
    audio->coeffs = (float*)bink_malloc(coeffsSize * sizeof(float));
    audio->output = (float*)bink_malloc(outputSize * sizeof(float));
    if (!audio->previous || !audio->coeffs || !audio->output) {
        bink_audio_free(audio);
        return 0;
    }
    memset(audio->previous, 0, prevSize * sizeof(float));
    memset(audio->coeffs, 0, coeffsSize * sizeof(float));
    memset(audio->output, 0, outputSize * sizeof(float));

    if (!audio->previous || !audio->coeffs || !audio->output) {
        bink_audio_free(audio);
        return 0;
    }

    return 1;
}

// ============================================================================
// Decode one audio block
// ============================================================================

int bink_audio_decode(BINKAUDIO* audio, const uint8_t* data, int dataSize) {
    if (!audio || !data || dataSize < 4) return 0;

    BINKBITSTREAM bs = {0};
    bs.buffer = (uint8_t*)data;
    bs.bufferRemaining = dataSize;

    int useDct = audio->useDct;
    int frameLen = audio->frameLen;
    int numBands = audio->numBands;
    int channelsToDecode;

    if (useDct) {
        channelsToDecode = audio->channels;
    } else {
        // RDFT: always 1 virtual channel (output is interleaved stereo)
        channelsToDecode = 1;
    }

    if (useDct) {
        bink_bs_skip(&bs, 2);  // skip 2 bits for DCT variant
    }

    float* coeffs = audio->coeffs;
    float quant[25];

    for (int ch = 0; ch < channelsToDecode; ch++) {
        int bitsBefore = bink_bs_bits_read(&bs);

        // Read first 2 coefficients
        if (audio->version == 'b') {
            uint32_t raw0 = bink_bs_read_u32(&bs);
            uint32_t raw1 = bink_bs_read_u32(&bs);
            coeffs[0] = *(float*)&raw0 * audio->root;
            coeffs[1] = *(float*)&raw1 * audio->root;
        } else {
            coeffs[0] = get_float(&bs) * audio->root;
            coeffs[1] = get_float(&bs) * audio->root;
        }

        // Read quantization values for each band
        for (int i = 0; i < numBands; i++) {
            int value = bink_bs_read_bits(&bs, 8);
            quant[i] = audio->quantTable[value < 96 ? value : 95];
        }

        float q = quant[0];
        int k = 0;
        int i = 2;

        // Decode coefficients
        // RLE decode coefficients
        while (i < frameLen) {
            int j;

            if (audio->version == 'b') {
                j = i + 16;
            } else {
                int v = bink_bs_read_bit(&bs);
                if (v) {
                    v = bink_bs_read_bits(&bs, 4);
                    j = i + rle_length_tab[v] * 8;
                } else {
                    j = i + 8;
                }
            }

            if (j > frameLen) j = frameLen;

            int width = bink_bs_read_bits(&bs, 4);
            if (width == 0) {
                // Fill with zeros
                memset(coeffs + i, 0, (j - i) * sizeof(float));
                i = j;
                while (k < numBands && audio->bands[k] < i)
                    q = quant[k++];
            } else {
                while (i < j) {
                    if (k < numBands && audio->bands[k] == i)
                        q = quant[k++];

                    int coeff = bink_bs_read_bits(&bs, width);
                    if (coeff) {
                        int sign = bink_bs_read_bit(&bs);
                        coeffs[i] = sign ? -(q * (float)coeff) : (q * (float)coeff);
                    } else {
                        coeffs[i] = 0.0f;
                    }
                    i++;
                }
            }
        }

        if (g_binkLog && audio->first) {
            int nonzero = 0;
            for (int x = 0; x < frameLen; x++)
                if (coeffs[x] != 0.0f) nonzero++;
            fprintf(g_binkLog, "  CH%d RLE done: coeff0=%.6f coeff1=%.6f bits=%d/%d nonzero=%d/%d bs_err=%d\n",
                ch, coeffs[0], coeffs[1], bink_bs_bits_read(&bs), dataSize * 8, nonzero, frameLen, bs.error);
            fflush(g_binkLog);
        }

        // Transform
        if (useDct) {
            coeffs[0] /= 0.5f;
            dct_ii(audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN, coeffs, frameLen);
        } else {
            // RDFT: negate imaginary parts at odd positions, set special values
            for (int idx = 2; idx < frameLen; idx += 2)
                coeffs[idx + 1] *= -1.0f;
            coeffs[frameLen] = coeffs[1];
            coeffs[frameLen + 1] = 0.0f;
            coeffs[1] = 0.0f;
            inverse_rdft(audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN, coeffs, frameLen);
        }

        if (g_binkLog && audio->first) {
            float* outp = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
            int outNonzero = 0;
            float outMin = 1e30f, outMax = -1e30f;
            for (int x = 0; x < frameLen; x++) {
                if (outp[x] != 0.0f) outNonzero++;
                if (outp[x] < outMin) outMin = outp[x];
                if (outp[x] > outMax) outMax = outp[x];
            }
            fprintf(g_binkLog, "  CH%d output: nonzero=%d/%d min=%.6f max=%.6f bs_error=%d\n",
                ch, outNonzero, frameLen, outMin, outMax, bs.error);
            fflush(g_binkLog);
        }

        if (bs.error && g_binkLog) {
            fprintf(g_binkLog, "  AUDIO CH%d: bitstream exhausted at bit %d of %d (frameLen=%d)\n",
                ch, bink_bs_bits_read(&bs), dataSize * 8, frameLen);
            fflush(g_binkLog);
        }
    }

    // Overlap-add with previous block
    for (int ch = 0; ch < channelsToDecode; ch++) {
        if (!audio->first) {
            int count = audio->overlapLen * channelsToDecode;
            int j = ch;
            for (int i = 0; i < audio->overlapLen; i++, j += channelsToDecode) {
                float prev = audio->previous[ch * audio->overlapLen + i];
                float curr = audio->output[ch * BINK_AUDIO_MAX_FRAME_LEN + i];
                audio->output[ch * BINK_AUDIO_MAX_FRAME_LEN + i] = (prev * (count - j) + curr * j) / count;
            }
        }
        // Save tail for next overlap
        memcpy(audio->previous + ch * audio->overlapLen,
               audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN + frameLen - audio->overlapLen,
               audio->overlapLen * sizeof(float));
    }

    audio->first = 0;

    // For RDFT stereo: deinterleave output into planar channels
    // The inverse_rdft output is interleaved stereo [L0,R0,L1,R1,...]
    // We need to split into plane[0]=L, plane[1]=R for waveOut output code
    if (!useDct && audio->channels > 1) {
        int usableLen = frameLen - audio->overlapLen;
        // Use coeffs as scratch (no longer needed)
        memcpy(audio->coeffs, audio->output, usableLen * sizeof(float));
        for (int i = 0; i < usableLen / 2; i++) {
            audio->output[i] = audio->coeffs[2 * i];
            audio->output[BINK_AUDIO_MAX_FRAME_LEN + i] = audio->coeffs[2 * i + 1];
        }
    }

    // Align to 32-bit boundary
    int bitsRead = bink_bs_bits_read(&bs);
    if (bitsRead & 0x1F)
        bink_bs_skip(&bs, 32 - (bitsRead & 0x1F));

    return audio->blockSize;
}

// ============================================================================
// Free audio decoder
// ============================================================================

void bink_audio_free(BINKAUDIO* audio) {
    if (!audio) return;
    bink_free(audio->previous);
    bink_free(audio->coeffs);
    bink_free(audio->output);
    audio->previous = NULL;
    audio->coeffs = NULL;
    audio->output = NULL;
}

// ============================================================================
// Helper functions for integration
// ============================================================================

int bink_audio_get_block_size(BINKAUDIO* audio) {
    if (!audio) return 0;
    return audio->blockSize;
}

float* bink_audio_get_output(BINKAUDIO* audio, int channel) {
    if (!audio || channel < 0 || channel >= BINK_AUDIO_MAX_CHANNELS) return NULL;
    return audio->output + channel * BINK_AUDIO_MAX_FRAME_LEN;
}

// ============================================================================
// Legacy compatibility stubs (called from binkw32.c BinkOpen/BinkClose)
// ============================================================================

int bink_audio_init_legacy(void* bink) {
    (void)bink;
    return 1;
}

void bink_audio_decode_legacy(void* bink) {
    (void)bink;
}

void bink_audio_close_legacy(void* bink) {
    (void)bink;
}
