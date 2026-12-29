// ============================================================================
// bink_audio.c — Bink audio decoder
//
// Implements both DCT and RDFT audio variants.
// Algorithm based on public Bink audio specification.
// ============================================================================

#include "bink_audio.h"
#include "bink_bitstream.h"
#include "bink_rdft.h"
#include "bink_rdft_orig.h"
#include "bink_log.h"
#include "bink_memory.h"

#ifndef BINK_NOINLINE
#if defined(_MSC_VER)
#define BINK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define BINK_NOINLINE __attribute__((noinline))
#else
#define BINK_NOINLINE
#endif
#endif
#include <stdlib.h>
#include <string.h>
#include <math.h>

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

// Debug: BINK_QDBG=1 dumps the exact pre-rounding product of the RDFT
// float->s16 quantisation, so boundary-rounding differences vs orig can
// be localised. Off by default (one getenv, once).
static int qdbg = -1;
static unsigned qpkt = 0;

// ============================================================================
// Helper: read a float from bitstream (non-version-b)
// 5-bit power + 23-bit mantissa + sign
// ============================================================================

static inline uint32_t audio_bs_read_bits(BINKBITSTREAM* bs, int count) {
    if (count <= 0) return 0;
    if (!bs->error && count < 32 && bs->bitCount >= count) {
        uint32_t r = bs->bits & ((1u << count) - 1);
        bs->bits >>= count;
        bs->bitCount -= count;
        bs->totalBitsRead += count;
        return r;
    }
    return bink_bs_read_bits(bs, count);
}

static inline int audio_bs_read_bit(BINKBITSTREAM* bs) {
    if (bs->error) return 0;
    if (bs->bitCount <= 0) return bink_bs_read_bit(bs);
    {
        int bit = bs->bits & 1;
        bs->bits >>= 1;
        bs->bitCount--;
        bs->totalBitsRead++;
        return bit;
    }
}

static float get_float(BINKBITSTREAM* bs) {
    int power = audio_bs_read_bits(bs, 5);
    uint32_t mantissa = audio_bs_read_bits(bs, 23);
    float f = ldexpf((float)mantissa, power - 23);
    if (audio_bs_read_bit(bs))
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

static BINK_NOINLINE void fft_radix2(cmplx_f* data, int n, int inverse) {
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
//   in[0]=DC, in[1]=0, in[2k]=R[k], in[2k+1]=I[k] (in[N]=Nyquist, in[N+1]=0)
//
// Replaces the old self-made radix-2 FFT with the Ooura rdft(n,-1) kernel —
// the exact transform orig binkw32 uses (sub_100241E0). The stored imaginary
// parts already carry the sign Ooura's packed input wants, so the pack is a
// straight copy: the caller's odd-coefficient negation and this routine's old
// negation cancelled (verified bit-identical on n=1024..4096). The copy lands
// directly in out[] — no scratch plane, no trailing memcpy.
//
// Ooura IRDFT output = 1/2 * full IFFT sum = same scale the old code produced
// via fft(N)*N/2, so downstream overlap-add/conversion is unchanged.
// ============================================================================

static BINK_NOINLINE void inverse_rdft(BINKAUDIO* audio, float* out, const float* in, int N) {
    out[0] = in[0];
    out[1] = in[N];
    memcpy(out + 2, in + 2, (size_t)(N - 2) * sizeof(float));
    bink_rdft_orig(N, -1, out, audio->rdftIp, audio->rdftW);
}

// ============================================================================
// Bink "Undecibel" table (binkacd.cpp / undeci.inc) - 96 entries.
// read_channel_data uses it for BOTH the RDFT and the DCT variant; the index
// is clamped to 95 (j > 95 is the inaudible range).
// ============================================================================

static const float bink_undecibel[96] = {
  1.000000000000000000F, 1.165198683738708500F, 1.357688069343566900F, 1.581976413726806600F,
  1.843316912651062000F, 2.147830486297607400F, 2.502649307250976600F, 2.916083812713623000F,
  3.397817134857177700F, 3.959132194519043000F, 4.613175868988037100F, 5.375266551971435500F,
  6.263253688812255900F, 7.297935009002685500F, 8.503544807434082000F, 9.908319473266601600F,
  11.54516124725341800F, 13.45240688323974600F, 15.67472743988037100F, 18.26417160034179700F,
  21.28139114379882800F, 24.79704856872558600F, 28.89348983764648400F, 33.66665649414062500F,
  39.22834777832031200F, 45.70882034301757800F, 53.25985717773437500F, 62.05831909179687500F,
  72.31027221679687500F, 84.25583648681640600F, 98.17479705810546900F, 114.3931427001953100F,
  133.2907409667968700F, 155.3102111816406200F, 180.9672546386718700F, 210.8628082275390600F,
  245.6970825195312500F, 286.2859191894531200F, 333.5799865722656200F, 388.6869812011718700F,
  452.8975830078125000F, 527.7156982421875000F, 614.8936157226562500F, 716.4732666015625000F,
  834.8337402343750000F, 972.7472534179687500F, 1133.443847656250000F, 1320.687255859375000F,
  1538.863159179687500F, 1793.081420898437500F, 2089.296142578125000F, 2434.445068359375000F,
  2836.612304687500000F, 3305.217285156250000F, 3851.234863281250000F, 4487.454101562500000F,
  5228.775390625000000F, 6092.562500000000000F, 7099.046386718750000F, 8271.799804687500000F,
  9638.290039062500000F, 11230.52343750000000F, 13085.79199218750000F, 15247.54785156250000F,
  17766.42382812500000F, 20701.41406250000000F, 24121.25976562500000F, 28106.06250000000000F,
  32749.14843750000000F, 38159.26562500000000F, 44463.12500000000000F, 51808.37890625000000F,
  60367.05468750000000F, 70339.61718750000000F, 81959.63281250000000F, 95499.25781250000000F,
  111275.617187500000F, 129658.203125000000F, 151077.578125000000F, 176035.390625000000F,
  205116.218750000000F, 239001.156250000000F, 278483.843750000000F, 324489.031250000000F,
  378094.187500000000F, 440554.875000000000F, 513333.968750000000F, 598136.062500000000F,
  696947.375000000000F, 812082.187500000000F, 946237.187500000000F, 1102554.3750000000F,
  1284694.8750000000F, 1496924.8750000000F, 1744214.8750000000F, 2032357.0000000000F
};

// ============================================================================
// DCT-III (radfft_idct) - the Bink DCT variant transform
//
//   out[k] = sum_{n=0}^{N-1} in[n] * cos(pi * n * (k + 0.5) / N)
//
// radfft.h: "DCT-III ... note that this is using the standard normalization
// which means it's only *almost* an inverse of dct".  Coefficient 0 carries
// FULL weight here, so the decoder must NOT pre-scale it (radfft's dct3_mod
// doubles it only to undo rifft's own 0.5 factor on the DC bin).
//
// Evaluated as the real part of a 2N-point inverse complex DFT, because
//   cos(pi*n*(k+0.5)/N) = Re( exp(i*pi*n/(2N)) * exp(i*2*pi*n*k/(2N)) ):
//   a[n] = in[n] * exp(i*pi*n/(2N))  for n < N,  0 otherwise
//   out[k] = Re( sum_n a[n] * exp(i*2*pi*n*k/(2N)) )
//
// The pre-twiddles live in audio->dctTwiddle (built once in bink_audio_init);
// the 2N-point scratch buffer is audio->dctScratch. No per-call malloc.
// ============================================================================

static BINK_NOINLINE void idct3(BINKAUDIO* audio, float* out, const float* in, int n) {
    cmplx_f* a = (cmplx_f*)audio->dctScratch;
    const cmplx_f* tw = (const cmplx_f*)audio->dctTwiddle;
    int m;

    for (m = 0; m < n; m++) {
        a[m].re = in[m] * tw[m].re;
        a[m].im = in[m] * tw[m].im;
    }
    memset(a + n, 0, (size_t)n * sizeof(cmplx_f));

    // Unnormalized inverse DFT of length 2N.  fft_radix2(inverse=1) divides by
    // 2N, a power of two, so the rescale below is exact (no extra rounding).
    fft_radix2(a, 2 * n, 1);
    {
        float scale = (float)(2 * n);
        for (m = 0; m < n; m++)
            out[m] = a[m].re * scale;
    }
}

// ============================================================================
// Initialize audio decoder
// ============================================================================

int bink_audio_init(BINKAUDIO* audio, int sampleRate, int channels, int useDct) {
    if (!audio || sampleRate <= 0 || sampleRate > 192000 ||
        channels < 1 || channels > BINK_AUDIO_MAX_CHANNELS) return 0;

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
    // binkacd.cpp: transform_size_root = 2/sqrt(transform_size) for BOTH the
    // DCT variant (radfft_idct_to_S16) and the RDFT variant (rifft +
    // ClampToS16).  The quantization tables carry NO root factor — it is
    // applied once, in double precision, to the transform output right before
    // the float->s16 conversion (orig sub_10028EB0 / scalar_dct_merge_s16).
    audio->root = (float)(2.0 / sqrt((double)audio->frameLen));
    BINK_LOG("  AUDIO init: sr=%d ch=%d useDct=%d frameLenBits=%d frameLen=%d overlap=%d blockSize=%d root=%.9g\n",
             sampleRate, channels, useDct, frameLenBits, audio->frameLen,
             audio->overlapLen, audio->blockSize, (double)audio->root);

#define BAND_STEP 0.066399999f
    if (useDct) {
        for (int i = 0; i < 96; i++) {
            audio->quantTable[i] = (float)pow(10.0, (double)i * (double)BAND_STEP);
        }
    } else {
        for (int i = 0; i < 256; i++) {
            audio->quantTable[i] = (float)pow(10.0, (double)i * (double)BAND_STEP);
        }
    }
#undef BAND_STEP

    // Calculate number of frequency bands
    int sampleRateHalf = (sampleRate + 1) / 2;
    if (sampleRateHalf <= 0) sampleRateHalf = 1;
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
    int coeffsSize = audio->frameLen + 2;
    int outputSize = audio->channels * BINK_AUDIO_MAX_FRAME_LEN;
    // The s16 overlap window is buffer_size/16 bytes = frameLen/16 samples
    // per decoded channel (DCT stereo blends the interleaved stream, i.e.
    // 2*frameLen/16 samples stored across the channels).
    int prevS16Size = BINK_AUDIO_MAX_CHANNELS * audio->overlapLen;
    audio->prevS16 = (int16_t*)bink_malloc(prevS16Size * sizeof(int16_t));
    audio->coeffs = (float*)bink_malloc(coeffsSize * sizeof(float));
    audio->output = (float*)bink_malloc(outputSize * sizeof(float));
    if (useDct) {
        audio->dctTwiddle = (float*)bink_malloc(2 * audio->frameLen * sizeof(float));
        audio->dctScratch = (float*)bink_malloc(4 * audio->frameLen * sizeof(float));
    }
    if (!audio->prevS16 || !audio->coeffs || !audio->output ||
        (useDct && (!audio->dctTwiddle || !audio->dctScratch))) {
        bink_audio_free(audio);
        return 0;
    }
    memset(audio->prevS16, 0, prevS16Size * sizeof(int16_t));
    memset(audio->coeffs, 0, coeffsSize * sizeof(float));
    memset(audio->output, 0, outputSize * sizeof(float));

    if (useDct) {
        // Pre-twiddles for idct3: exp(i*pi*m/(2*frameLen))
        cmplx_f* tw = (cmplx_f*)audio->dctTwiddle;
        for (int m = 0; m < audio->frameLen; m++) {
            double ang = 3.14159265358979323846 * (double)m / (2.0 * (double)audio->frameLen);
            tw[m].re = (float)cos(ang);
            tw[m].im = (float)sin(ang);
        }
        memset(audio->dctScratch, 0, 4 * audio->frameLen * sizeof(float));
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

static int acc_resize(BINKAUDIO* audio, int cap) {
    float* fresh[BINK_AUDIO_MAX_CHANNELS] = { NULL };
    int channels = audio->channels;
    for (int ch = 0; ch < channels; ch++) {
        fresh[ch] = (float*)bink_malloc(cap * sizeof(float));
        if (!fresh[ch]) {
            for (int j = 0; j < ch; j++) bink_free(fresh[j]);
            return 0;
        }
    }
    for (int ch = 0; ch < channels; ch++) {
        if (audio->acc[ch] && audio->accLen > 0)
            memcpy(fresh[ch], audio->acc[ch], audio->accLen * sizeof(float));
        bink_free(audio->acc[ch]);
        audio->acc[ch] = fresh[ch];
    }
    audio->accCap = cap;
    return 1;
}

static BINK_NOINLINE int acc_ensure(BINKAUDIO* audio, int need) {
    if (audio->accCap >= need) return 1;
    int cap = audio->accCap ? audio->accCap : audio->frameLen;
    while (cap < need) cap *= 2;
    return acc_resize(audio, cap);
}

// Pre-size the accumulator when the container's max decoded packet size is
// known. One allocation per used channel replaces the per-block growth in
// acc_ensure on the first packet (frame 0 has many blocks). Failure is not
// fatal: decode falls back to acc_ensure.
void bink_audio_reserve(BINKAUDIO* audio, int samples) {
    if (!audio || samples <= 0) return;
    int maxSamples = BINK_AUDIO_MAX_BLOCKS * audio->blockSize;
    if (samples > maxSamples) samples = maxSamples;
    if (samples <= audio->accCap) return;
    (void)acc_resize(audio, samples);
}

/* Read one channel's coefficient set: the two initial coefficients, the band
   quantizers and the RLE-coded tail. Split out of bink_audio_decode so the
   fuzzer can drive this layer on raw bytes; see bink_audio_fuzz_coeffs. */
static void bs_init(BINKBITSTREAM* bs, const uint8_t* data, int dataSize) {
    memset(bs, 0, sizeof(*bs));
    bs->buffer = (uint8_t*)data;
    bs->bufferRemaining = dataSize;
    bs->totalBits = dataSize * 8;
}

static int read_channel_coeffs(BINKAUDIO* audio, BINKBITSTREAM* bs, float* coeffs) {
    int useDct = audio->useDct;
    int frameLen = audio->frameLen;
    int numBands = audio->numBands;
    float quant[25] = { 0 };

    if (bink_bs_bits_left(bs) < (audio->version == 'b' ? 64 : 58)) {
        bs->error = 1;
        return 0;
    }

    // Read first 2 coefficients.
    // binkacd.cpp read_channel_data: these come in unscaled (fxptof /
    // raw float); root is applied to the transform output, not here.
    if (audio->version == 'b') {
        uint32_t raw0 = bink_bs_read_u32(bs);
        uint32_t raw1 = bink_bs_read_u32(bs);
        coeffs[0] = *(float*)&raw0;
        coeffs[1] = *(float*)&raw1;
    } else {
        coeffs[0] = get_float(bs);
        coeffs[1] = get_float(bs);
    }

    // Read quantization values for each band
    for (int i = 0; i < numBands; i++) {
        int value = audio_bs_read_bits(bs, 8);
        // DCT: bink_Undecibel_table (96 entries), index clamped to 95.
        // RDFT: orig indexes the 256-entry table directly with the
        // raw byte (no clamp).
        if (useDct)
            quant[i] = bink_undecibel[value < 96 ? value : 95];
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
            int v = audio_bs_read_bit(bs);
            if (v) {
                v = audio_bs_read_bits(bs, 4);
                j = i + rle_length_tab[v] * 8;
            } else {
                j = i + 8;
            }
        }

        if (j > frameLen) j = frameLen;

        int width = audio_bs_read_bits(bs, 4);
        if (width == 0) {
            // Fill with zeros
            memset(coeffs + i, 0, (j - i) * sizeof(float));
            i = j;
            while (k < numBands && audio->bands[k] < (unsigned int)i)
                q = quant[k++];
        } else {
            while (i < j) {
                if (k < numBands && audio->bands[k] == i)
                    q = quant[k++];

                int coeff = audio_bs_read_bits(bs, width);
                if (coeff) {
                    int sign = audio_bs_read_bit(bs);
                    coeffs[i] = sign ? -(q * (float)coeff) : (q * (float)coeff);
                } else {
                    coeffs[i] = 0.0f;
                }
                i++;
            }
        }
    }

    return 1;
}

/* Fuzzer hook: run the real coefficient reader on a raw buffer. Returns what
   read_channel_coeffs returns (0 when the buffer is too short for a block). */
int bink_audio_fuzz_coeffs(BINKAUDIO* audio, const uint8_t* data, int dataSize) {
    BINKBITSTREAM bs;
    if (!audio || !data || dataSize < 1) return 0;
    bs_init(&bs, data, dataSize);
    return read_channel_coeffs(audio, &bs, audio->coeffs);
}

int bink_audio_decode(BINKAUDIO* audio, const uint8_t* data, int dataSize) {
    if (!audio || !data || dataSize < 4) return 0;

    BINKBITSTREAM bs;
    bs_init(&bs, data, dataSize);

    int useDct = audio->useDct;
    int frameLen = audio->frameLen;
    int channelsToDecode;

    if (useDct) {
        channelsToDecode = audio->channels;
    } else {
        // RDFT: always 1 virtual channel (output is interleaved stereo)
        channelsToDecode = 1;
    }

    audio->accLen = 0;

    if (qdbg < 0) qdbg = getenv("BINK_QDBG") != NULL;
    unsigned qPkt = qpkt++;

    int maxBlocks = BINK_AUDIO_MAX_BLOCKS;
    int block;
    for (block = 0; block < maxBlocks; block++) {
        if (useDct) {
            bink_bs_skip(&bs, 2);  // skip 2 bits per block for DCT variant
        }

        float* coeffs = audio->coeffs;

        for (int ch = 0; ch < channelsToDecode; ch++) {
            // FFmpeg decode_block: refuse blocks with too few bits left.
            if (!read_channel_coeffs(audio, &bs, coeffs)) {
                bs.error = 1;
                break;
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
            float* outp = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
            if (useDct) {
                // binkacd.cpp: radfft_idct_to_S16(buf, transform_size_root,
                // f, decoded_coeffs, transform_size) — a plain DCT-III with
                // full weight on coefficient 0 (no pre-scaling of coeffs[0]).
                idct3(audio, outp, coeffs, frameLen);
            } else {
                // RDFT: relocate Nyquist from the coeffs[1] slot to coeffs[N],
                // zero the vacated slot, then pack+transform straight into
                // outp (inverse_rdft).
                coeffs[frameLen] = coeffs[1];
                coeffs[frameLen + 1] = 0.0f;
                coeffs[1] = 0.0f;
                inverse_rdft(audio, outp, coeffs, frameLen);
            }

            // Transform output -> root -> clamped s16 -> float.
            // The s16 is stored back as float (/32768) so the downstream
            // lrintf(*32768) and the s16 crossfade operate on the exact
            // quantized values.
            //   RDFT: orig sub_10028EB0 does (int)((double)out * root) — one
            //         double multiply, x87 fistp RNE, then clamp.
            //   DCT : radfft scalar_dct_merge_s16 / sse_dct_merge_s16 do
            //         out*scale, _mm_cvtps_epi32 (RNE), packs_epi32 saturate.
            // SSE2 fast path is bit-exact with the scalar RNE+clamp chain:
            //   _mm_cvtpd_epi32 == _mm_cvtsd_si32 (RNE, overflow -> INT_MIN),
            //   _mm_packs_epi32 == the two clamp compares (sat to int16),
            //   int16->float * 2^-15 == (float)r / 32768.0f (exact power of 2).
            if (!qdbg) {
                const __m128d root2 = _mm_set1_pd((double)audio->root);
                const __m128 scale = _mm_set1_ps(1.0f / 32768.0f);
                int x = 0;
                for (; x + 1 < frameLen; x += 2) {
                    __m128 fload = _mm_loadu_ps(outp + x);
                    __m128d d0 = _mm_cvtps_pd(fload);
                    __m128d prod = _mm_mul_pd(d0, root2);
                    __m128i i32 = _mm_cvtpd_epi32(prod);
                    __m128i i16 = _mm_packs_epi32(i32, i32);
                    __m128i se = _mm_srai_epi32(_mm_unpacklo_epi16(i16, i16), 16);
                    __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(se), scale);
                    _mm_storel_epi64((__m128i*)(void*)(outp + x), _mm_castps_si128(f));  // NOLINT(bugprone-casting-through-void) -- SSE intrinsic requires void* cast in C
                }
                for (; x < frameLen; x++) {
                    double prod = (double)outp[x] * (double)audio->root;
                    long r = BINK_RNE_D(prod);
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    outp[x] = (float)r / 32768.0f;
                }
            } else {
                for (int x = 0; x < frameLen; x++) {
                    double prod = (double)outp[x] * (double)audio->root;
                    long r = BINK_RNE_D(prod);
                    union { float f; unsigned u; } bits;
                    bits.f = outp[x];
                    BINK_LOG("QDBG p%u b%d x%d in=%08X prod=%.17g r=%ld\n",
                        qPkt, block, x, bits.u, prod, r);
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

        // Overlap-add with previous block — BOTH paths blend in the s16
        // domain and store the previous tail as clamped int16.
        //
        // RDFT path (orig sub_100289B0): orig 1.0q uses two truncating
        // divisions of the two's-complement products (xor edx,edx; div ecx):
        //   out[i] = i * out[i] / N + prev[i] * (N - i) / N
        // Indices walk interleaved samples (stereo L/R of one frame get
        // weights i/N and (i+1)/N). The tail is saved unconditionally
        // (also after the first block, whose blend is skipped).
        //
        // DCT path — no orig reference exists (orig 1.0q cannot decode DCT at
        // all, see trk_orig_graydct), so follow the official crsfade.inl
        // CrossFadeSSE2/CrossFadeMMX:
        //   out = ((out - overlap) * i >> window_shift) + overlap
        // with i the INTERLEAVED index (channel ch of frame i -> ch + i*chans),
        // window_shift = log2(count), count = overlapLen * chans, and the
        // result saturated to int16 (_mm_packs_epi32).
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
                    long r = BINK_RNE_F(audio->output[i] * 32768.0f);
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
                long r = BINK_RNE_F(audio->output[frameLen - overlap + i] * 32768.0f);
                if (r > 32767) r = 32767;
                if (r < -32768) r = -32768;
                prev[i] = (int16_t)r;
            }
        } else {
            int overlap = audio->overlapLen;
            int chans = channelsToDecode;
            int count = overlap * chans;
            int shift = 0;
            while ((1 << shift) < count) shift++;
            int pow2 = ((count & (count - 1)) == 0);
            int16_t* prev = audio->prevS16;

            if (!audio->first) {
                for (int ch = 0; ch < chans; ch++) {
                    float* p = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
                    int j = ch;
                    for (int i = 0; i < overlap; i++, j += chans) {
                        long r = BINK_RNE_F(p[i] * 32768.0f);
                        if (r > 32767) r = 32767;
                        if (r < -32768) r = -32768;
                        int cur = (int)r;
                        int prv = prev[ch * overlap + i];
                        int blended;
                        if (pow2)
                            blended = ((cur - prv) * j >> shift) + prv;  // SSE sra = floor
                        else
                            blended = (int)((((long)cur - prv) * j) / count) + prv;
                        if (blended > 32767) blended = 32767;
                        if (blended < -32768) blended = -32768;
                        p[i] = (float)blended / 32768.0f;
                    }
                }
            }
            for (int ch = 0; ch < chans; ch++) {
                float* p = audio->output + ch * BINK_AUDIO_MAX_FRAME_LEN;
                for (int i = 0; i < overlap; i++) {
                    long r = BINK_RNE_F(p[frameLen - overlap + i] * 32768.0f);
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    prev[ch * overlap + i] = (int16_t)r;
                }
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

    BINK_LOG("  AUDIO pkt: size=%d blocks=%d err=%d bitsRead=%d bitsLeft=%d accLen=%d\n",
             dataSize, block, bs.error, bink_bs_bits_read(&bs),
             bink_bs_bits_left(&bs), audio->accLen);
    return audio->accLen;
}

// ============================================================================
// Free audio decoder
// ============================================================================

void bink_audio_free(BINKAUDIO* audio) {
    if (!audio) return;
    bink_free(audio->prevS16);
    bink_free(audio->coeffs);
    bink_free(audio->output);
    bink_free(audio->dctTwiddle);
    bink_free(audio->dctScratch);
    for (int ch = 0; ch < BINK_AUDIO_MAX_CHANNELS; ch++) {
        bink_free(audio->acc[ch]);
        audio->acc[ch] = NULL;
    }
    audio->prevS16 = NULL;
    audio->coeffs = NULL;
    audio->output = NULL;
    audio->dctTwiddle = NULL;
    audio->dctScratch = NULL;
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
