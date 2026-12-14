// ============================================================================
// make_audio_fixtures.c — regenerate the synthetic audio fixtures
//
//   make_audio_fixtures dct       tests/fixtures/bik_dct_dc.bik
//   make_audio_fixtures rdft      tests/fixtures/bik_rdft_dc.bik
//   make_audio_fixtures dctstereo tests/fixtures/bik_dct_stereo_dc.bik
//   make_audio_fixtures golden FILE.bik OUT.pcm   (expected PCM, s16le)
//   make_audio_fixtures --check FILE.bik          (kind from the file header)
//
// The fixtures are the committed files that reach decoder legs CTest could not
// otherwise cover, and each is built from one hand-written block so the
// expected PCM is known without any reference decoder:
//
//   22050 Hz -> frameLen 1024, overlap 64, blockSize 960.
//   root = 2 / sqrt(1024) = 0.0625 (applied to the transform output).
//   The block's coefficients are DC = C and zero everywhere else, so every
//   transform output sample is C * scale and the quantized s16 output is the
//   same constant everywhere. Every fixture carries two identical frames, and
//   the crossfade of a constant with itself is that constant.
//
//   numBands = 23: sampleRateHalf = 11025, the first critical frequency above
//   it is 12000 Hz, so bands 0..22 are read.
//
// Why each leg needs its own fixture:
//   dct       — the public BinkOpenTrack gate requires flags bit 0x8000 and
//               DCT tracks carry 0x1000 instead, so CTest can only reach the
//               DCT decoder through --internal.
//   rdft      — the public path does reach it, but the digest below is derived
//               from the DC coefficient rather than captured from a build, so
//               the test asserts a known waveform (every sample 12288) instead
//               of only reproducing whatever this decoder produced.
//   dctstereo — two channel coefficient sets with different DC (262144 and
//               131072), so the two channels decode to different constants
//               (16384 and 8192). Interleaving the planes the wrong way, or
//               reading one set twice, changes the samples: this is the only
//               fixture that can catch a channel-layout swap.
//
// Bit layout of the packet (bits are consumed LSB-first, as bink_bs_read_bits
// does), per block:
//   2   bits  per-block DCT prefix, DCT fixtures only (skipped by the decoder)
//   per channel:
//   29  bits  coeffs[0] = get_float: 5-bit power, 23-bit mantissa, 1-bit sign
//   29  bits  coeffs[1] = 0 (power 0, mantissa 0, sign 0)
//   23*8 bits band quantization indices, all 0 -> 1.0
//   128*5 bits RLE fill: one 0 bit ("8 coefficients") plus a 4-bit width of 0
//             ("all zero"), covering coefficients 2..1023
//   pad to the 32-bit word the decoder aligns each block to
//
// DCT mono: power 23, mantissa 2^18 -> C = 262144, and the DCT-III of a
// DC-only block is C, so the output is 262144 * 0.0625 = 16384.
//   bits: 2 + 58 + 184 + 640 = 884, padded to 896 = 112 bytes.
//
// RDFT mono: power 23, mantissa 393216 -> C = 393216. The inverse real DFT of
// a DC-only spectrum is C/2 (Ooura's IRDFT halves the DC term), so the output
// is 393216/2 * 0.0625 = 12288. 12288 is a multiple of the 64-sample overlap,
// so the RDFT path's truncating crossfade blend (i*cur/N + prv*(N-i)/N) also
// yields exactly 12288 and the whole track is that constant.
//   bits: 58 + 184 + 640 = 882, padded to 896 = 112 bytes.
//
// DCT stereo: same two channel blocks, DC = 262144 and 131072, so the
// interleaved output is (16384, 8192) per frame.
//   bits: 2 + 2*(58 + 184 + 640) = 1766, padded to 1792 = 224 bytes.
//   Track flags gain 0x2000 (stereo).
//
// Container: [u32 audioSize = 4 + streamBytes][u32 packet header = 0]
// [streamBytes bytes] is one audio chunk per frame; 2 frames; 64x64, 15 fps;
// one track with maxDecoded = 960 * 2 * channels * frames bytes, rate 22050,
// flags 0x5000 (DCT | 16-bit), 0x4000 (16-bit, which leaves the open gate
// clear for RDFT) or 0x7000 (DCT | stereo | 16-bit).
// LargestFrame is the audio chunk itself: there is no video, and FFmpeg's
// demuxer refuses a file whose LargestFrame exceeds the file size.
//
// --check rebuilds the fixture in memory and compares it byte for byte with
// the committed file; CTest runs that for every fixture, so no binary can
// drift away from this description.
// ============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef int16_t s16;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define NUM_FRAMES 2
#define FRAME_LEN 1024
#define OVERLAP_LEN 64
#define BLOCK_SAMPLES (FRAME_LEN - OVERLAP_LEN)
#define STREAM_MAX 224
#define CHUNK_MAX (8 + STREAM_MAX)
#define OFFSETS_AT 56                       /* 4 marker + 40 header + 12 track */
#define DATA_START (OFFSETS_AT + (NUM_FRAMES + 1) * 4)
#define FILE_MAX (DATA_START + NUM_FRAMES * CHUNK_MAX)

#define TRACK_DCT    0x1000
#define TRACK_STEREO 0x2000
#define TRACK_16BIT  0x4000

typedef struct {
    const char* name;
    u16 flags;                              /* track flags */
    int channels;                           /* channel coefficient sets */
    int streamBytes;                        /* one block's packet bytes */
    int constant[2];                        /* decoded sample per channel */
} FIXTURE;

static const FIXTURE fixt_dct  = { "dct",  TRACK_16BIT | TRACK_DCT, 1, 112,
                                   { 16384, 0 } };
static const FIXTURE fixt_rdft = { "rdft", TRACK_16BIT,             1, 112,
                                   { 12288, 0 } };
static const FIXTURE fixt_stereo = { "dctstereo",
                                   TRACK_16BIT | TRACK_DCT | TRACK_STEREO, 2,
                                   224, { 16384, 8192 } };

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

/* One channel's coefficient set: DC = power/mantissa, every other coefficient
   0 through the band table and the 8-coefficient RLE runs. */
static void put_channel_dc(int power, u32 mantissa, u8* stream) {
    put_bits((u32)power, 5, stream);
    put_bits(mantissa, 23, stream);
    put_bits(0, 1, stream);                 /* positive */
    put_bits(0, 5, stream);                 /* coeffs[1] = 0 */
    put_bits(0, 23, stream);
    put_bits(0, 1, stream);
    for (int i = 0; i < 23; i++)
        put_bits(0, 8, stream);             /* band exponents */
    for (int i = 2; i < FRAME_LEN; i += 8) {
        put_bits(0, 1, stream);             /* short run */
        put_bits(0, 4, stream);             /* width 0 = all zeros */
    }
}

/* One block: per-block DCT prefix, then one coefficient set per channel, then
   the 32-bit alignment the decoder applies at the end of every block. */
static void put_block(const FIXTURE* f, u8* stream) {
    /* DC = constant / root, doubled for RDFT (the IRDFT halves the DC term). */
    int scale = (f->flags & TRACK_DCT) ? 16 : 32;
    if (f->flags & TRACK_DCT)
        put_bits(0, 2, stream);             /* per-block DCT prefix */
    for (int ch = 0; ch < f->channels; ch++)
        put_channel_dc(23, (u32)f->constant[ch] * (u32)scale, stream);
    while (g_bits % 32)
        put_bits(0, 1, stream);             /* 32-bit block alignment */
}

static size_t file_bytes(const FIXTURE* f) {
    return (size_t)DATA_START + (size_t)NUM_FRAMES * (8 + (size_t)f->streamBytes);
}

static void build(const FIXTURE* f, u8* image) {
    u8 stream[STREAM_MAX];
    size_t bytes = file_bytes(f);
    int chunkBytes = 8 + f->streamBytes;
    u32 maxDecoded;
    int i;

    memset(image, 0, FILE_MAX);
    memset(stream, 0, sizeof(stream));
    g_bits = 0;

    put_block(f, stream);
    if (g_bits != f->streamBytes * 8) {
        fprintf(stderr, "make_audio_fixtures: %s block is %d bits, expected %d\n",
                f->name, g_bits, f->streamBytes * 8);
        exit(1);
    }

    /* marker 4 + header 40 + one 12-byte track record (NumTracks == 1, so the
       interleaved and column-major layouts coincide) */
    memcpy(image, "BIKi", 4);
    put_u32(image + 4, (u32)(bytes - 8));       /* Size */
    put_u32(image + 8, NUM_FRAMES);             /* NumFrames */
    put_u32(image + 12, (u32)chunkBytes);       /* LargestFrame: see header */
    put_u32(image + 16, NUM_FRAMES);            /* NumFrames2 */
    put_u32(image + 20, 64);                    /* Width */
    put_u32(image + 24, 64);                    /* Height */
    put_u32(image + 28, 15);                    /* FrameRate */
    put_u32(image + 32, 1);                     /* FrameRateDiv */
    put_u32(image + 36, 0);                     /* Flags */
    put_u32(image + 40, 1);                     /* NumTracks */
    maxDecoded = (u32)BLOCK_SAMPLES * 2u * (u32)f->channels * NUM_FRAMES;
    put_u32(image + 44, maxDecoded);            /* max decoded bytes */
    put_u16(image + 48, 22050);                 /* sample rate */
    put_u16(image + 50, f->flags);              /* DCT/stereo/16-bit */
    put_u32(image + 52, 0);                     /* track id */

    for (i = 0; i < NUM_FRAMES; i++) {
        u8* chunk = image + DATA_START + i * chunkBytes;
        put_u32(image + OFFSETS_AT + i * 4,
                ((u32)(DATA_START + i * chunkBytes)) | 1u);  /* keyframe bit */
        put_u32(chunk, (u32)(4 + f->streamBytes));  /* audioSize */
        /* chunk + 4 is the 4-byte packet header (zero) the decoder skips */
        memcpy(chunk + 8, stream, (size_t)f->streamBytes);
    }
    put_u32(image + OFFSETS_AT + NUM_FRAMES * 4,
            (u32)(DATA_START + NUM_FRAMES * chunkBytes));     /* sentinel */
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
        return &fixt_stereo;
    return (flags & TRACK_DCT) ? &fixt_dct : &fixt_rdft;
}

static int check_file(const char* path) {
    u8 buf[FILE_MAX];
    FILE* f = fopen(path, "rb");
    const FIXTURE* fx;
    size_t got;
    if (!f) { fprintf(stderr, "make_audio_fixtures: cannot read %s\n", path); return 1; }
    got = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    fx = fixture_of(buf, got);
    if (!fx) {
        fprintf(stderr, "make_audio_fixtures: %s is not a generated fixture\n", path);
        return 1;
    }
    build(fx, g_image);
    if (got != file_bytes(fx) || memcmp(buf, g_image, got) != 0) {
        fprintf(stderr, "make_audio_fixtures: %s does not match the %s generator\n",
                path, fx->name);
        return 1;
    }
    printf("%s matches the %s generator (%zu bytes, samples %d/%d)\n",
           path, fx->name, file_bytes(fx), fx->constant[0], fx->constant[1]);
    return 0;
}

/* Expected PCM: every frame decodes to the fixture's constants, so the file is
   NUM_FRAMES * blockSize frames of interleaved channel constants. This is
   derived from the coefficients, not captured from a decoder. */
static int golden_file(const char* bikPath, const char* pcmPath) {
    u8 header[FILE_MAX];
    FILE* f = fopen(bikPath, "rb");
    const FIXTURE* fx;
    size_t got;
    int frame, ch, n = 0;
    s16 buf[NUM_FRAMES * BLOCK_SAMPLES * 2];

    if (!f) { fprintf(stderr, "make_audio_fixtures: cannot read %s\n", bikPath); return 1; }
    got = fread(header, 1, sizeof(header), f);
    fclose(f);
    fx = fixture_of(header, got);
    if (!fx) {
        fprintf(stderr, "make_audio_fixtures: %s is not a generated fixture\n", bikPath);
        return 1;
    }
    f = fopen(pcmPath, "wb");
    if (!f) { fprintf(stderr, "make_audio_fixtures: cannot write %s\n", pcmPath); return 1; }
    for (frame = 0; frame < NUM_FRAMES; frame++) {
        for (ch = 0; ch < BLOCK_SAMPLES; ch++) {
            for (int c = 0; c < fx->channels; c++)
                buf[n++] = (s16)fx->constant[c];
        }
    }
    if (fwrite(buf, sizeof(s16), (size_t)n, f) != (size_t)n) {
        fclose(f);
        fprintf(stderr, "make_audio_fixtures: short write\n");
        return 1;
    }
    fclose(f);
    printf("wrote %s (%d frames x %d ch, %d samples)\n",
           pcmPath, NUM_FRAMES * BLOCK_SAMPLES, fx->channels, n);
    return 0;
}

int main(int argc, char** argv) {
    const FIXTURE* fx = NULL;

    if (argc == 3 && strcmp(argv[1], "--check") == 0)
        return check_file(argv[2]);
    if (argc == 4 && strcmp(argv[1], "golden") == 0)
        return golden_file(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "dct") == 0) fx = &fixt_dct;
    if (argc == 3 && strcmp(argv[1], "rdft") == 0) fx = &fixt_rdft;
    if (argc == 3 && strcmp(argv[1], "dctstereo") == 0) fx = &fixt_stereo;
    if (fx) {
        build(fx, g_image);
        if (!write_file(argv[2], g_image, file_bytes(fx))) return 1;
        printf("wrote %s (%zu bytes, samples %d/%d)\n",
               argv[2], file_bytes(fx), fx->constant[0], fx->constant[1]);
        return 0;
    }
    fprintf(stderr, "usage: make_audio_fixtures dct|rdft|dctstereo OUT.bik\n"
                    "       make_audio_fixtures golden FILE.bik OUT.pcm\n"
                    "       make_audio_fixtures --check FILE.bik\n");
    return 2;
}
