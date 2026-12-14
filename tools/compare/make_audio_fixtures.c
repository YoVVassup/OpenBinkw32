// ============================================================================
// make_audio_fixtures.c — regenerate the synthetic audio fixtures
//
//   make_audio_fixtures dct|rdft|dctstereo|rdftstereo OUT.bik
//   make_audio_fixtures golden FILE.bik OUT.pcm   (expected PCM, s16le)
//   make_audio_fixtures --check FILE.bik          (kind from the file header)
//
// The fixtures are the committed files that reach decoder legs CTest could not
// otherwise cover, and each is built from one hand-written block so the
// expected PCM is known without any reference decoder. The layout below (frame
// length, band count, packet size) is derived from the track flags with the
// same rules bink_audio_init uses, so the numbers are not hand-copied.
//
//   22050 Hz mono -> frameLen 1024, overlap 64, blockSize 960.
//   22050 Hz stereo RDFT -> init doubles frameLenBits, so frameLen 2048,
//   overlap 128, blockSize 960 per channel, root = 2/sqrt(2048).
//   root = 2 / sqrt(frameLen), applied to the transform output.
//   The block's coefficients are DC (and, for RDFT stereo, a Nyquist term)
//   with zeros everywhere else. A constant spectrum gives a constant waveform,
//   and the crossfade of a constant with itself is that constant.
//
//   numBands comes from the same critical-frequency table: half of the rate is
//   11025 (mono, 23 bands) or 22050 (RDFT stereo, 25 bands).
//
// Why each leg needs its own fixture:
//   dct       — the public BinkOpenTrack gate requires flags bit 0x8000 and
//               DCT tracks carry 0x1000 instead, so CTest can only reach the
//               DCT decoder through --internal.
//   rdft      — the public path does reach it, but the expected PCM is derived
//               from the DC coefficient rather than captured from a build, so
//               the test asserts a known waveform instead of reproducing
//               whatever this decoder produced.
//   dctstereo — two channel coefficient sets with different DC, so the two
//               channels decode to different constants (16384 and 8192).
//               Interleaving the planes the wrong way, or reading one set
//               twice, changes the samples.
//   rdftstereo — one coefficient set, two output channels: the Nyquist term
//               alternates sign over the interleaved samples, so the
//               deinterleaved planes carry DC+Nyquist and DC-Nyquist
//               (11585 and 5793). Only this fixture has the two channels come
//               from one set, so it is the one that can catch a wrong split of
//               the interleaved RDFT output. The container holds one frame:
//               with no second block there is no crossfade, and every sample
//               stays the exact constant above.
//
// Bit layout of the packet (bits are consumed LSB-first, as bink_bs_read_bits
// does), per block:
//   2   bits  per-block DCT prefix, DCT fixtures only (skipped by the decoder)
//   per coefficient set:
//   29  bits  coeffs[0] = get_float: 5-bit power, 23-bit mantissa, 1-bit sign
//   29  bits  coeffs[1] (Nyquist; zero unless the fixture sets it)
//   numBands*8 bits band quantization indices, all 0 -> 1.0
//   ceil((frameLen-2)/8) * 5 bits RLE fill: one 0 bit ("8 coefficients") plus
//             a 4-bit width of 0 ("all zero"), covering coefficients 2..end
//   pad to the 32-bit word the decoder aligns each block to
//
// Container: [u32 audioSize = 4 + streamBytes][u32 packet header = 0]
// [streamBytes bytes] is one audio chunk per frame; one 12-byte track record
// with maxDecoded = blockSize * 2 * channels * frames bytes, rate 22050,
// flags 0x5000 (DCT | 16-bit), 0x4000 (16-bit only), 0x7000 (DCT | stereo |
// 16-bit) or 0x6000 (stereo | 16-bit). LargestFrame is the audio chunk itself:
// there is no video, and FFmpeg's demuxer refuses a file whose LargestFrame
// exceeds the file size.
//
// --check rebuilds the fixture in memory and compares it byte for byte with
// the committed file; CTest runs that for every fixture, so no binary can
// drift away from this description.
// ============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

typedef int16_t s16;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define STREAM_MAX 256
#define CHUNK_MAX (8 + STREAM_MAX)
#define OFFSETS_AT 56                       /* 4 marker + 40 header + 12 track */
#define MAX_FRAMES 2
#define FILE_MAX (OFFSETS_AT + (MAX_FRAMES + 1) * 4 + MAX_FRAMES * CHUNK_MAX)

#define TRACK_DCT    0x1000
#define TRACK_STEREO 0x2000
#define TRACK_16BIT  0x4000

typedef struct {
    const char* name;
    u16 flags;                              /* track flags */
    int rate;                               /* sample rate from the header */
    int frames;                             /* audio chunks in the container */
    int channels;                           /* output channels in the track */
    int sets;                               /* coefficient sets in one block */
    u32 dc[2];                              /* DC mantissa per set */
    u32 nyq;                                /* Nyquist mantissa, 0 for none */
} FIXTURE;

static const FIXTURE fixt_dct  = { "dct",  TRACK_16BIT | TRACK_DCT,
                                   22050, 2, 1, 1, { 262144u, 0 }, 0 };
static const FIXTURE fixt_rdft = { "rdft", TRACK_16BIT,
                                   22050, 2, 1, 1, { 393216u, 0 }, 0 };
static const FIXTURE fixt_stereo = { "dctstereo",
                                   TRACK_16BIT | TRACK_DCT | TRACK_STEREO,
                                   22050, 2, 2, 2, { 262144u, 131072u }, 0 };
static const FIXTURE fixt_rdft_stereo = { "rdftstereo",
                                   TRACK_16BIT | TRACK_STEREO,
                                   22050, 1, 2, 1, { 393216u, 0 }, 131072u };

/* Everything bink_audio_init derives from the rate, channel count and DCT
   flag, plus the packet size that follows from it. */
typedef struct {
    const FIXTURE* f;
    int frameLen, overlap, blockSize, numBands, runs;
    int streamBytes, chunkBytes, dataStart;
    u32 bytes;
    float root;
} PLAN;

static const u16 critical_freqs[25] = {
    100, 200, 300, 400, 510, 630, 770, 920,
    1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150,
    3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500,
    24500
};

static void plan_of(PLAN* p, const FIXTURE* f) {
    int dct = (f->flags & TRACK_DCT) != 0;
    int rate = f->rate;
    int bits = rate < 22050 ? 9 : (rate < 44100 ? 10 : 11);
    int half, i, streamBits;

    /* RDFT interleaves the channels, so init doubles the frame length. */
    if (!dct && f->channels > 1) {
        bits += 1;
        rate *= f->channels;
    }

    p->f = f;
    p->frameLen = 1 << bits;
    p->overlap = p->frameLen / 16;
    p->blockSize = p->frameLen - p->overlap;
    if (!dct && f->channels > 1)
        p->blockSize /= f->channels;
    p->root = (float)(2.0 / sqrt((double)p->frameLen));

    half = (rate + 1) / 2;
    p->numBands = 1;
    for (i = 1; i < 25; i++) {
        if (half <= critical_freqs[i - 1])
            break;
        p->numBands++;
    }

    p->runs = (p->frameLen - 2 + 7) / 8;
    streamBits = (dct ? 2 : 0) +
                 f->sets * (58 + p->numBands * 8 + p->runs * 5);
    p->streamBytes = (streamBits + 31) / 32 * 4;
    p->chunkBytes = 8 + p->streamBytes;
    /* the frame offset table holds one entry per frame plus a sentinel */
    p->dataStart = OFFSETS_AT + (f->frames + 1) * 4;
    p->bytes = (u32)(p->dataStart + f->frames * p->chunkBytes);
}

/* Decoded constant of output channel ch, derived from the coefficients.
   The IRDFT halves every term, so a coefficient C becomes C * root for DCT
   and C/2 * root for RDFT. RDFT stereo carries one set whose Nyquist term
   alternates sign over the interleaved samples, so the even samples (left
   channel) get DC+Nyquist and the odd samples get DC-Nyquist. The final round
   is the decoder's own: (double)value * (double)root, then round-half-even. */
static int sample_of(const PLAN* p, int ch) {
    const FIXTURE* f = p->f;
    double v = (double)(float)f->dc[ch < f->sets ? ch : 0];
    if (!(f->flags & TRACK_DCT))
        v /= 2.0;
    if (f->nyq)
        v += (ch == 0 ? 1.0 : -1.0) * (double)(float)f->nyq / 2.0;
    return (int)llrint(v * (double)p->root);
}

static u8 g_image[FILE_MAX];
static int g_bits;                          /* stream bit cursor */

static void put_bits(u32 value, int count, u8* stream) {
    for (int i = 0; i < count; i++, g_bits++) {
        if ((value >> i) & 1)
            stream[g_bits / 8] |= (u8)(1u << (g_bits % 8));
    }
}

static void put_u16(u8* p, u16 v) {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

static void put_u32(u8* p, u32 v) {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

/* One coefficient set: coeffs[0] = DC, coeffs[1] = Nyquist, every other
   coefficient 0 through the band table and the 8-coefficient RLE runs. A zero
   mantissa writes a zero coefficient. */
static void put_coeff_set(const PLAN* p, u32 dc, u32 nyq, u8* stream) {
    put_bits(23, 5, stream);
    put_bits(dc, 23, stream);
    put_bits(0, 1, stream);                 /* positive */
    put_bits(nyq ? 23 : 0, 5, stream);      /* 0 power and 0 mantissa = zero */
    put_bits(nyq, 23, stream);
    put_bits(0, 1, stream);                 /* positive */
    for (int i = 0; i < p->numBands; i++)
        put_bits(0, 8, stream);             /* band exponents -> 1.0 */
    for (int i = 0; i < p->runs; i++) {
        put_bits(0, 1, stream);             /* short run */
        put_bits(0, 4, stream);             /* width 0 = all zeros */
    }
}

/* One block: per-block DCT prefix, one coefficient set per set, then the
   32-bit alignment the decoder applies at the end of every block. */
static void put_block(const PLAN* p, u8* stream) {
    if (p->f->flags & TRACK_DCT)
        put_bits(0, 2, stream);             /* per-block DCT prefix */
    for (int s = 0; s < p->f->sets; s++)
        put_coeff_set(p, p->f->dc[s], p->f->nyq, stream);
    while (g_bits % 32)
        put_bits(0, 1, stream);             /* 32-bit block alignment */
}

static void build(const PLAN* p, u8* image) {
    const FIXTURE* f = p->f;
    u8 stream[STREAM_MAX];
    int i;

    memset(image, 0, FILE_MAX);
    memset(stream, 0, sizeof(stream));
    g_bits = 0;

    put_block(p, stream);
    if (g_bits != p->streamBytes * 8) {
        fprintf(stderr, "make_audio_fixtures: %s block is %d bits, expected %d\n",
                f->name, g_bits, p->streamBytes * 8);
        exit(1);
    }

    /* marker 4 + header 40 + one 12-byte track record (NumTracks == 1, so the
       interleaved and column-major layouts coincide) */
    memcpy(image, "BIKi", 4);
    put_u32(image + 4, p->bytes - 8);           /* Size */
    put_u32(image + 8, (u32)f->frames);         /* NumFrames */
    put_u32(image + 12, (u32)p->chunkBytes);    /* LargestFrame: see header */
    put_u32(image + 16, (u32)f->frames);        /* NumFrames2 */
    put_u32(image + 20, 64);                    /* Width */
    put_u32(image + 24, 64);                    /* Height */
    put_u32(image + 28, 15);                    /* FrameRate */
    put_u32(image + 32, 1);                     /* FrameRateDiv */
    put_u32(image + 36, 0);                     /* Flags */
    put_u32(image + 40, 1);                     /* NumTracks */
    put_u32(image + 44,
            (u32)p->blockSize * 2u * (u32)f->channels * (u32)f->frames);
    put_u16(image + 48, (u16)f->rate);          /* sample rate */
    put_u16(image + 50, f->flags);              /* DCT/stereo/16-bit */
    put_u32(image + 52, 0);                     /* track id */

    for (i = 0; i < f->frames; i++) {
        u8* chunk = image + p->dataStart + i * p->chunkBytes;
        put_u32(image + OFFSETS_AT + i * 4,
                ((u32)(p->dataStart + i * p->chunkBytes)) | 1u);  /* keyframe bit */
        put_u32(chunk, (u32)(4 + p->streamBytes));  /* audioSize */
        /* chunk + 4 is the 4-byte packet header (zero) the decoder skips */
        memcpy(chunk + 8, stream, (size_t)p->streamBytes);
    }
    put_u32(image + OFFSETS_AT + f->frames * 4,
            (u32)(p->dataStart + f->frames * p->chunkBytes));     /* sentinel */
}

static int write_file(const char* path, const u8* data, size_t size) {
    FILE* f = fopen(path, "wb");
    size_t wrote;
    if (!f) { fprintf(stderr, "make_audio_fixtures: cannot write %s\n", path); return 0; }
    wrote = fwrite(data, 1, size, f);
    fclose(f);
    if (wrote != size) { fprintf(stderr, "make_audio_fixtures: short write\n"); return 0; }
    return 1;
}

/* The kind lives in the track flags, so --check and golden need no extra
   argument. */
static const FIXTURE* fixture_of(const u8* header, size_t size) {
    u16 flags;
    if (size < 56 || memcmp(header, "BIKi", 4) != 0)
        return NULL;
    flags = (u16)(header[50] | ((u16)header[51] << 8));
    if (flags & TRACK_STEREO)
        return (flags & TRACK_DCT) ? &fixt_stereo : &fixt_rdft_stereo;
    return (flags & TRACK_DCT) ? &fixt_dct : &fixt_rdft;
}

/* Reads the header of a fixture and returns its definition: NULL when the file
   cannot be read or is not one of the generated ones. */
static const FIXTURE* load_header(const char* path, u8* header, size_t* size) {
    FILE* f = fopen(path, "rb");

    if (!f) return NULL;
    *size = fread(header, 1, FILE_MAX, f);
    fclose(f);
    return fixture_of(header, *size);
}

static int check_file(const char* path) {
    u8 buf[FILE_MAX];
    const FIXTURE* fx;
    PLAN p;
    size_t got;

    fx = load_header(path, buf, &got);
    if (!fx) {
        fprintf(stderr, "make_audio_fixtures: %s is not a generated fixture\n", path);
        return 1;
    }
    plan_of(&p, fx);
    build(&p, g_image);
    if (got != p.bytes || memcmp(buf, g_image, got) != 0) {
        fprintf(stderr, "make_audio_fixtures: %s does not match the %s generator\n",
                path, fx->name);
        return 1;
    }
    printf("%s matches the %s generator (%u bytes, samples %d/%d)\n",
           path, fx->name, p.bytes, sample_of(&p, 0), sample_of(&p, 1));
    return 0;
}

/* Expected PCM: every block decodes to the fixture's channel constants, so the
   file is frames * blockSize frames of interleaved constants. This is derived
   from the coefficients, not captured from a decoder. */
static int golden_file(const char* bikPath, const char* pcmPath) {
    u8 header[FILE_MAX];
    const FIXTURE* fx;
    PLAN p;
    s16* buf;
    FILE* f;
    size_t got, samples, n = 0;
    int frame, i, c;

    fx = load_header(bikPath, header, &got);
    if (!fx) {
        fprintf(stderr, "make_audio_fixtures: %s is not a generated fixture\n", bikPath);
        return 1;
    }
    plan_of(&p, fx);
    samples = (size_t)fx->frames * p.blockSize * (size_t)fx->channels;
    buf = (s16*)malloc(samples * sizeof(s16));
    if (!buf) { fprintf(stderr, "make_audio_fixtures: out of memory\n"); return 1; }
    for (frame = 0; frame < fx->frames; frame++) {
        for (i = 0; i < p.blockSize; i++) {
            for (c = 0; c < fx->channels; c++)
                buf[n++] = (s16)sample_of(&p, c);
        }
    }
    f = fopen(pcmPath, "wb");
    if (!f) {
        fprintf(stderr, "make_audio_fixtures: cannot write %s\n", pcmPath);
        free(buf);
        return 1;
    }
    if (fwrite(buf, sizeof(s16), n, f) != n) {
        fclose(f);
        free(buf);
        fprintf(stderr, "make_audio_fixtures: short write\n");
        return 1;
    }
    fclose(f);
    free(buf);
    printf("wrote %s (%d frames x %d ch, %zu samples)\n",
           pcmPath, fx->frames * p.blockSize, fx->channels, n);
    return 0;
}

int main(int argc, char** argv) {
    const FIXTURE* fx = NULL;
    PLAN p;

    if (argc == 3 && strcmp(argv[1], "--check") == 0)
        return check_file(argv[2]);
    if (argc == 4 && strcmp(argv[1], "golden") == 0)
        return golden_file(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "dct") == 0) fx = &fixt_dct;
    if (argc == 3 && strcmp(argv[1], "rdft") == 0) fx = &fixt_rdft;
    if (argc == 3 && strcmp(argv[1], "dctstereo") == 0) fx = &fixt_stereo;
    if (argc == 3 && strcmp(argv[1], "rdftstereo") == 0) fx = &fixt_rdft_stereo;
    if (fx) {
        plan_of(&p, fx);
        build(&p, g_image);
        if (!write_file(argv[2], g_image, p.bytes)) return 1;
        printf("wrote %s (%u bytes, samples %d/%d)\n",
               argv[2], p.bytes, sample_of(&p, 0), sample_of(&p, 1));
        return 0;
    }
    fprintf(stderr, "usage: make_audio_fixtures dct|rdft|dctstereo|rdftstereo OUT.bik\n"
                    "       make_audio_fixtures golden FILE.bik OUT.pcm\n"
                    "       make_audio_fixtures --check FILE.bik\n");
    return 2;
}
