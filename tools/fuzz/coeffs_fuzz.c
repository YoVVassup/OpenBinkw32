/* tools/fuzz/coeffs_fuzz.c — layer fuzzer for the audio coefficient reader.
 *
 *   fuzz --fuzz-audio-coeffs [iters] [seed]
 *
 * bink_audio_decode does three things: it walks packets, it reads one
 * channel's coefficient set, and it transforms. --fuzz-audio-decode covers all
 * three at once. This mode calls bink_audio_fuzz_coeffs, so a failure lands in
 * the coefficient reader alone: get_float, the band quantizer table, and the
 * RLE run length / width / sign logic.
 *
 * The buffers are biased: real blocks are dense, so most input is zeros and
 * ones with a few random bytes, which reaches the run-length arithmetic far
 * more often than uniform noise does.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bink_audio.h"

#define COEFF_BUF_MAX 512

static unsigned g_rnd;

static unsigned rnd(void) {
    g_rnd = g_rnd * 1103515245u + 12345u;
    return (g_rnd >> 16) & 0x7fffu;
}

/* Zeros and ones are the dense-looking inputs; uniform bytes are the rest. */
static void fill(unsigned char* buf, unsigned size) {
    unsigned i;
    unsigned mode = rnd() % 3;
    for (i = 0; i < size; i++) {
        switch (mode) {
        case 0: buf[i] = 0; break;
        case 1: buf[i] = (unsigned char)(rnd() & 1u); break;
        default: buf[i] = (unsigned char)(rnd() & 0xffu); break;
        }
    }
}

int fuzz_audio_coeffs(int iters, unsigned seed) {
    static const int rates[] = { 11025, 22050, 44100, 48000 };
    static const int channels[] = { 1, 2 };
    static const int dcts[] = { 0, 1 };
    static unsigned char buf[COEFF_BUF_MAX];
    int i, r, c, d;

    if (iters < 1) iters = 1;
    g_rnd = seed ? seed : 1u;

    for (i = 0; i < iters; i++) {
        for (r = 0; r < 4; r++)
        for (c = 0; c < 2; c++)
        for (d = 0; d < 2; d++) {
            BINKAUDIO au;
            int k;
            memset(&au, 0, sizeof(au));
            if (!bink_audio_init(&au, rates[r], channels[c], dcts[d]))
                continue;
            /* 0 aborts on the 58-bit guard, 1..8 hits shift/width edges, the
               rest is the random body. */
            for (k = 0; k <= 8; k++) {
                memset(buf, 0, (size_t)k);
                bink_audio_fuzz_coeffs(&au, buf, k);
            }
            for (k = 0; k < 24; k++) {
                unsigned size = 1 + rnd() % COEFF_BUF_MAX;
                fill(buf, size);
                bink_audio_fuzz_coeffs(&au, buf, (int)size);
            }
            bink_audio_free(&au);
        }
    }
    printf("fuzz-audio-coeffs: %d iterations done\n", iters);
    return 0;
}
