/* tools/fuzz/bits_fuzz.c — focused fuzzer for bink_bitstream.c and
 * bink_huffman.c.
 *
 *   fuzz --fuzz-bits [iters] [seed]
 *
 * The container walk only reaches the bit reader through valid packets. This
 * mode feeds arbitrary buffers straight to the reader and to the Huffman
 * decoder, with no decoder framing in front of them.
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
        case 1: bink_bs_read_bits(&bs, 1 + (int)(rnd() % 32)); break;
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

int fuzz_bits(int iters, unsigned seed) {
    /* Small sizes first: every retry-after-empty path runs in the first
       iterations, the random tail then explores the rest. */
    static const unsigned sizes[] = { 0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512 };
    static unsigned char buf[BUF_MAX];
    int i;

    seed = seed ? seed : 1u;
    g_rnd = seed;
    if (iters < 1) iters = 1;

    for (i = 0; i < iters; i++) {
        unsigned size = (i < (int)(sizeof(sizes) / sizeof(sizes[0])))
                      ? sizes[i] : rnd() % (BUF_MAX + 1u);
        fill(buf, size);
        reader_pass(buf, size);
        huffman_pass(buf, size);
    }
    printf("fuzz-bits: %d iterations done\n", iters);
    return 0;
}
