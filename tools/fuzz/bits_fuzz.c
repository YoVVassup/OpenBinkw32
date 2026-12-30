/* tools/fuzz/bits_fuzz.c — layer fuzzers for bink_bitstream.c and
 * bink_huffman.c.
 *
 *   fuzz --fuzz-bits    [iters] [seed]   bit reader only
 *   fuzz --fuzz-huffman [iters] [seed]   tree reader + Huffman decode only
 *
 * The container walk only reaches these layers through valid packets. The two
 * modes feed arbitrary buffers straight to one layer, with no decoder framing
 * in front of them, so a failure names the layer instead of the whole decoder.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bink_bitstream.h"
#include "bink_huffman.h"

#define BUF_MAX 512

static unsigned g_rnd;

static unsigned rnd(void) {
    g_rnd = g_rnd * 1103515245u + 12345u;
    return (g_rnd >> 16) & 0xffffu;
}

static void fill(unsigned char* buf, unsigned size) {
    unsigned i;
    for (i = 0; i < size; i++) buf[i] = (unsigned char)(rnd() & 0xffu);
}

static void reader_pass(unsigned char* buf, unsigned size) {
    BINKBITSTREAM bs;
    int i;

    memset(&bs, 0, sizeof(bs));
    bs.buffer = buf;
    bs.bufferRemaining = (int)size;
    bs.totalBits = (int)size * 8;

    for (i = 0; i < 64 && !bs.error; i++) {
        switch (rnd() % 7) {
        case 0: bink_bs_read_bit(&bs); break;
        case 1: bink_bs_read_bits_fast(&bs, 1 + (int)(rnd() % 32)); break;
        case 2: bink_bs_read_signed(&bs, 1 + (int)(rnd() % 32)); break;
        case 3: bink_bs_peek_bits(&bs, 1 + (int)(rnd() % 32)); break;
        case 4: bink_bs_skip(&bs, (int)(rnd() % 40)); break;
        case 5: switch (rnd() % 3) {
                case 0: bink_bs_read_byte(&bs); break;
                case 1: bink_bs_read_u16(&bs); break;
                default: bink_bs_read_u32(&bs); break;
                }
                break;
        default:
            bink_bs_align(&bs);
            if (rnd() & 1u)
                bink_bs_seek(&bs, (uint32_t)rnd() % (size + 8u));
            break;
        }
    }
    /* Cover the two readers that only the callers use for logging/meters. */
    bink_bs_bits_left(&bs);
    bink_bs_bits_read(&bs);
}

/* Slow signed read used as the reference for bink_bs_read_signed. */
static int32_t read_signed_slow(BINKBITSTREAM* bs, int count) {
    uint32_t val;
    if (count <= 0) return 0;
    if (count > 32) count = 32;
    val = bink_bs_read_bits(bs, count);
    if (count < 32 && (val & (1u << (count - 1))))
        val |= ~((1u << count) - 1u);
    return (int32_t)val;
}

/* Differential check: same bytes and state, fast inline helpers vs slow
   functions. Audio reads mostly 5/23-bit fields, 8-bit quantizers, 4-bit
   widths and single sign bits; the random tail covers all 1..32-bit counts,
   accumulator boundaries and the error path. */
static int fastpath_pass(const unsigned char* buf, unsigned size, int iter) {
    BINKBITSTREAM f, s;
    int step;

    memset(&f, 0, sizeof(f));
    memset(&s, 0, sizeof(s));
    f.buffer = s.buffer = (uint8_t*)buf;
    f.bufferRemaining = s.bufferRemaining = (int)size;
    f.totalBits = s.totalBits = (int)size * 8;
    f.bits = s.bits = (uint32_t)(((unsigned)rnd() << 16) | rnd());
    f.bitCount = s.bitCount = (int)(rnd() % 33u);
    f.error = s.error = (rnd() % 17u) == 0u;

    for (step = 0; step < 96; step++) {
        uint32_t rf, rs;
        unsigned op = rnd() % 3u;
        if (op == 0) {
            rf = (uint32_t)bink_bs_read_bit_fast(&f);
            rs = (uint32_t)bink_bs_read_bit(&s);
        } else {
            static const int audio_counts[] = { 1, 4, 5, 8, 15, 23, 32 };
            int count = (rnd() & 1u)
                ? audio_counts[rnd() % (sizeof(audio_counts) / sizeof(audio_counts[0]))]
                : 1 + (int)(rnd() % 32u);
            if (op == 1) {
                rf = bink_bs_read_bits_fast(&f, count);
                rs = bink_bs_read_bits(&s, count);
            } else {
                rf = (uint32_t)bink_bs_read_signed(&f, count);
                rs = (uint32_t)read_signed_slow(&s, count);
            }
        }
        if (rf != rs || memcmp(&f, &s, sizeof(f)) != 0) {
            printf("fuzz-bits: fast/slow mismatch at iteration %d step %d"
                   " ret=%08X/%08X balance=%08X/%08X bitCount=%d/%d"
                   " error=%d/%d\n",
                   iter, step, rf, rs, f.bits, s.bits,
                   f.bitCount, s.bitCount, f.error, s.error);
            return 1;
        }
    }
    return 0;
}

static void huffman_pass(unsigned char* buf, unsigned size) {
    BINKHUFFCONTEXT ctx;
    BINKBITSTREAM bs;
    int i, idx;

    bink_huff_init(&ctx);
    memset(&bs, 0, sizeof(bs));
    bs.buffer = buf;
    bs.bufferRemaining = (int)size;
    bs.totalBits = (int)size * 8;

    for (idx = 0; idx < 9 && !bs.error; idx++) {
        bink_huff_build_table(&ctx, idx, &bs,
                              1 + (int)(rnd() % 64),   /* symbols */
                              1 + (int)(rnd() % 16),   /* code bits */
                              (int)(rnd() & 1u));
    }
    for (i = 0; i < 32; i++) {
        int cls = bink_huff_read_class(&bs);
        if (cls < 0 || cls >= 9) cls = 0;
        if (bink_bs_bits_left(&bs) <= 0) break;
        bink_huff_decode(&bs, &ctx.tables[cls]);
    }
}

/* Small sizes first: every retry-after-empty path runs in the first
   iterations, the random tail then explores the rest. */
static const unsigned g_sizes[] = { 0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512 };
#define SIZES_N ((int)(sizeof(g_sizes) / sizeof(g_sizes[0])))

static unsigned size_for(int i) {
    return (i < SIZES_N) ? g_sizes[i] : rnd() % (BUF_MAX + 1u);
}

static int run_layer(int iters, unsigned seed, int huffman) {
    static unsigned char buf[BUF_MAX];
    const char* name = huffman ? "fuzz-huffman" : "fuzz-bits";
    int i;

    g_rnd = seed ? seed : 1u;
    if (iters < 1) iters = 1;

    for (i = 0; i < iters; i++) {
        unsigned size = size_for(i);
        fill(buf, size);
        if (huffman) {
            huffman_pass(buf, size);
        } else {
            reader_pass(buf, size);
            if (fastpath_pass(buf, size, i)) return 1;
        }
    }
    printf("%s: %d iterations done\n", name, iters);
    return 0;
}

int fuzz_bits(int iters, unsigned seed) { return run_layer(iters, seed, 0); }
int fuzz_huffman(int iters, unsigned seed) { return run_layer(iters, seed, 1); }
