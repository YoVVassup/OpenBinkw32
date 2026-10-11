// ============================================================================
// bink_audio.c — Bink audio decoder
//
// Implements both DCT and RDFT audio variants.
// Algorithm based on public Bink audio specification.
// ============================================================================

#include "bink_audio.h"
#include "bink_bitstream.h"
#include "bink_rdft.h"
#include "bink_log.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

// bink_malloc and bink_free are defined in binkw32.c
extern void* bink_malloc(unsigned int size);
extern void bink_free(void* ptr);
#include <stdio.h>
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
// Bink RDFT layout after decode_block glue (av_tx-style, see call site):
//   in[0]=DC, in[1]=0, in[2k]=R[k], in[2k+1]=I[k] (already sign-flipped),
//   in[N]=Nyquist, in[N+1]=0
//
// Replaces the old self-made radix-2 FFT with the Ooura rdft(n,-1) kernel —
// the exact transform orig binkw32 uses (sub_100241E0). Ooura packed input:
//   a[0]=R0, a[1]=R[N/2], a[2k]=R[k], a[2k+1]=-I[k]
// Ooura IRDFT output = 1/2 * full IFFT sum = same scale the old code produced
// via fft(N)*N/2, so downstream overlap-add/conversion is unchanged.
// ============================================================================

static void inverse_rdft(BINKAUDIO* audio, float* out, const float* in, int N) {
    float* a = audio->rdftA;
    int k;

    a[0] = in[0];
    a[1] = in[N];
    for (k = 1; k < N / 2; k++) {
        a[2 * k] = in[2 * k];
        a[2 * k + 1] = -in[2 * k + 1];
    }
    bink_rdft(N, -1, a, audio->rdftIp, audio->rdftW);
    memcpy(out, a, N * sizeof(float));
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

    // Root normalization.
    // DCT: root folded into coeffs/quant as before.
    // RDFT: orig (sub_10028890/sub_10028EB0) keeps quant/root unscaled and
    // applies root = (float)(2.0/sqrt(N)) to the RDFT output in DOUBLE
    // precision right before the int conversion — replicate that exactly.
    float sqrtN = sqrtf((float)audio->frameLen);
    if (useDct) {
        audio->root = audio->frameLen / (sqrtN * 32768.0f);
        for (int i = 0; i < 96; i++) {
            audio->quantTable[i] = expf(i * 0.15289164787221953823f) * audio->root;
        }
    } else {
        audio->root = (float)(2.0 / sqrt((double)audio->frameLen));
        // Orig: (float)pow(10.0, (double)i * 0.066399999), computed in
        // double then stored to float (no root factor).
        for (int i = 0; i < 256; i++) {
            audio->quantTable[i] = (float)pow(10.0, (double)i * 0.066399999);
        }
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
    audio->prevS16 = (int16_t*)bink_malloc(audio->overlapLen * sizeof(int16_t));
    audio->coeffs = (float*)bink_malloc(coeffsSize * sizeof(float));
    audio->output = (float*)bink_malloc(outputSize * sizeof(float));
    if (!audio->previous || !audio->prevS16 || !audio->coeffs || !audio->output) {
        bink_audio_free(audio);
        return 0;
    }
    memset(audio->previous, 0, prevSize * sizeof(float));
    memset(audio->prevS16, 0, audio->overlapLen * sizeof(int16_t));
    memset(audio->coeffs, 0, coeffsSize * sizeof(float));
    memset(audio->output, 0, outputSize * sizeof(float));

    if (!audio->previous || !audio->prevS16 || !audio->coeffs || !audio->output) {
        bink_audio_free(audio);
        return 0;
    }

    return 1;
}

// ============================================================================
// Decode one audio block
// ============================================================================

// ============================================================================
// Decode all audio blocks contained in one packet
//
// A packet holds N whole blocks (orig emits e.g. 18 blocks in the first
// frame, 1-2 afterwards; FFmpeg loops decode_block until bits exhausted).
// Each block: per-channel coeff read + transform + overlap-add, then
// align32. New samples (blockSize per channel) are appended to acc[].
// Returns samples per channel accumulated (0 on failure).
// ============================================================================

static int acc_ensure(BINKAUDIO* audio, int need) {
    if (audio->accCap >= need) return 1;
    int cap = audio->accCap ? audio->accCap : audio->frameLen;
    while (cap < need) cap *= 2;
    for (int ch = 0; ch < BINK_AUDIO_MAX_CHANNELS; ch++) {
        float* p = (float*)bink_malloc(cap * sizeof(float));
        if (!p) return 0;
        memcpy(p, audio->acc[ch], audio->accLen * sizeof(float));
        bink_free(audio->acc[ch]);
        audio->acc[ch] = p;
    }
    audio->accCap = cap;
    return 1;
}

int bink_audio_decode(BINKAUDIO* audio, const uint8_t* data, int dataSize) {
    if (!audio || !data || dataSize < 4) return 0;

    BINKBITSTREAM bs = {0};
    bs.buffer = (uint8_t*)data;
    bs.bufferRemaining = dataSize;
    bs.totalBits = dataSize * 8;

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

    audio->accLen = 0;

    int maxBlocks = 256;
    for (int block = 0; block < maxBlocks; block++) {
        if (useDct) {
            bink_bs_skip(&bs, 2);  // skip 2 bits per block for DCT variant
        }

        float* coeffs = audio->coeffs;
        float quant[25];

        for (int ch = 0; ch < channelsToDecode; ch++) {
            // FFmpeg decode_block: refuse blocks with too few bits left
            if (bink_bs_bits_left(&bs) < (audio->version == 'b' ? 64 : 58)) {
                bs.error = 1;
                break;
            }

            // Read first 2 coefficients
            if (audio->version == 'b') {
                uint32_t raw0 = bink_bs_read_u32(&bs);
                uint32_t raw1 = bink_bs_read_u32(&bs);
                coeffs[0] = *(float*)&raw0;
                coeffs[1] = *(float*)&raw1;
                if (useDct) {
                    coeffs[0] *= audio->root;
                    coeffs[1] *= audio->root;
                }
            } else {
                coeffs[0] = get_float(&bs);
                coeffs[1] = get_float(&bs);
                if (useDct) {
                    coeffs[0] *= audio->root;
                    coeffs[1] *= audio->root;
                }
            }

            // Read quantization values for each band
            for (int i = 0; i < numBands; i++) {
                int value = bink_bs_read_bits(&bs, 8);
                // RDFT: orig indexes the 256-entry table directly with the
                // raw byte (no clamp). DCT: legacy 96-entry expf table.
                if (useDct)
                    quant[i] = audio->quantTable[value < 96 ? value : 95];
                else
                    quant[i] = audio->quantTable[value];
            }

            float q = quant[0];
            int k = 0;
            int i = 2;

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

            if (g_binkLog && audio->first && block == 0) {
                int nonzero = 0;
                for (int x = 0; x < frameLen; x++)
                    if (coeffs[x] != 0.0f) nonzero++;
                BINK_LOG( "  CH%d RLE done: coeff0=%.6f coeff1=%.6f bits=%d/%d nonzero=%d/%d bs_err=%d\n",
                    ch, coeffs[0], coeffs[1], bink_bs_bits_read(&bs), dataSize * 8, nonzero, frameLen, bs.error);
                BINK_FFLUSH();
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
                inverse_rdft(audio, audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN, coeffs, frameLen);
                // Orig sub_10028EB0: (int)((double)out * root) — one double
                // multiply, x87 fistp RNE, clamp to int16 — then the s16 is
                // scaled back to float (/32768) so the downstream lrintf(*32768)
                // and the s16 crossfade operate on the exact quantized values.
                float* outp = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
                for (int x = 0; x < frameLen; x++) {
                    long r = lrint((double)outp[x] * (double)audio->root);
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    outp[x] = (float)r / 32768.0f;
                }
            }

            if (g_binkLog && audio->first && block == 0) {
                float* outp = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
                int outNonzero = 0;
                float outMin = 1e30f, outMax = -1e30f;
                for (int x = 0; x < frameLen; x++) {
                    if (outp[x] != 0.0f) outNonzero++;
                    if (outp[x] < outMin) outMin = outp[x];
                    if (outp[x] > outMax) outMax = outp[x];
                }
                BINK_LOG( "  CH%d output: nonzero=%d/%d min=%.6f max=%.6f bs_error=%d\n",
                    ch, outNonzero, frameLen, outMin, outMax, bs.error);
                BINK_FFLUSH();
            }
        }

        if (bs.error && block == 0) {
            // First block failed entirely — nothing usable
            if (g_binkLog) {
                BINK_LOG( "  AUDIO: first block bitstream error (bits=%d/%d)\n",
                    bink_bs_bits_read(&bs), dataSize * 8);
                BINK_FFLUSH();
            }
            return 0;
        }
        if (bs.error) break;  // keep blocks decoded so far

        // Overlap-add with previous block
        //
        // RDFT path (orig sub_100289B0): the crossfade runs in the s16
        // domain AFTER float->s16 conversion, with integer truncating
        // division; the previous tail is stored as clamped int16:
        //   out[i] = i * out[i] / N + prev[i] * (N - i) / N
        // Indices walk interleaved samples (stereo L/R of one frame get
        // weights i/N and (i+1)/N). The tail is saved unconditionally
        // (also after the first block, whose blend is skipped).
        //
        // DCT path: no matching orig reference (no corpus files) — keep
        // the float blend.
        if (!useDct) {
            int overlap = audio->overlapLen;
            int16_t* prev = audio->prevS16;
            if (!audio->first) {
                // Orig asm (sub_100289B0+0x4E..): imul + UNSIGNED div
                // (xor edx,edx; div ecx) on the two's-complement 32-bit
                // products, then the sum is stored truncated to 16 bits.
                // For negative products this yields signed_result-{0,1,2}
                // (mod 2^16) — plain signed C division does not reproduce it.
                unsigned int N = (unsigned int)overlap;
                for (int i = 0; i < overlap; i++) {
                    long r = lrintf(audio->output[i] * 32768.0f);
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    unsigned int cur = (unsigned int)(int)r;
                    unsigned int prv = (unsigned int)(int)prev[i];
                    unsigned int ii = (unsigned int)i;
                    unsigned int sum = (ii * cur) / N + (prv * (N - ii)) / N;
                    audio->output[i] = (float)(int16_t)(unsigned short)sum / 32768.0f;
                }
            }
            for (int i = 0; i < overlap; i++) {
                long r = lrintf(audio->output[frameLen - overlap + i] * 32768.0f);
                if (r > 32767) r = 32767;
                if (r < -32768) r = -32768;
                prev[i] = (int16_t)r;
            }
        } else {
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

        // Append this block's new samples to the accumulator
        // (RDFT stereo: one virtual decode channel deinterleaves into 2 planes)
        int emitChannels = (!useDct && audio->channels > 1) ? 2 : channelsToDecode;
        if (!acc_ensure(audio, audio->accLen + audio->blockSize)) return audio->accLen;
        for (int ch = 0; ch < emitChannels; ch++) {
            memcpy(audio->acc[ch] + audio->accLen,
                   audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN,
                   audio->blockSize * sizeof(float));
        }
        audio->accLen += audio->blockSize;

        // Align to 32-bit boundary (per block, FFmpeg get_bits_align32)
        int bitsRead = bink_bs_bits_read(&bs);
        if (bitsRead & 0x1F)
            bink_bs_skip(&bs, 32 - (bitsRead & 0x1F));

        // More blocks in this packet?
        if (bink_bs_bits_left(&bs) <= 0) break;
    }

    return audio->accLen;
}

// ============================================================================
// Free audio decoder
// ============================================================================

void bink_audio_free(BINKAUDIO* audio) {
    if (!audio) return;
    bink_free(audio->previous);
    bink_free(audio->prevS16);
    bink_free(audio->coeffs);
    bink_free(audio->output);
    for (int ch = 0; ch < BINK_AUDIO_MAX_CHANNELS; ch++) {
        bink_free(audio->acc[ch]);
        audio->acc[ch] = NULL;
    }
    audio->previous = NULL;
    audio->prevS16 = NULL;
    audio->coeffs = NULL;
    audio->output = NULL;
    audio->accCap = 0;
    audio->accLen = 0;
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
    if (audio->accLen > 0 && audio->acc[channel])
        return audio->acc[channel];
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
