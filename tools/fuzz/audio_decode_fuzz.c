/* tools/fuzz/audio_decode_fuzz.c
 *
 * Focused fuzzer for bink_audio_decode: feeds structured bitstreams (edge-case
 * sizes, truncated packets, random bytes) directly to the decoder under ASan.
 * The container walk only exercises framing, so this reaches the bit reader,
 * RLE and band logic with arbitrary input.
 *
 *   fuzz --fuzz-audio-decode [iters] [seed]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bink_audio.h"

static unsigned rnd_state;
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 16) & 0x7fffu; }

int fuzz_audio_decode(int iters, unsigned seed) {
    static const int rates[] = { 11025, 22050, 44100 };
    static const int channels[] = { 1, 2 };
    static const int dcts[] = { 0, 1 };
    unsigned char buf[512];
    int r, c, d, i, k, sz;

    if (iters < 1) iters = 1;
    if (!seed) seed = 1;
    rnd_state = seed;

    for (i = 0; i < iters; i++) {
        for (r = 0; r < 3; r++)
        for (c = 0; c < 2; c++)
        for (d = 0; d < 2; d++) {
            BINKAUDIO au;
            memset(&au, 0, sizeof(au));
            if (!bink_audio_init(&au, rates[r], channels[c], dcts[d])) continue;

            /* edge-case sizes (0..8) plus random packets up to 512 bytes */
            for (sz = 0; sz <= 8; sz++) {
                for (int j = 0; j < sz; j++) buf[j] = 0;
                bink_audio_decode(&au, buf, sz);
            }
            for (k = 0; k < 33; k++) {
                sz = (int)(rnd() % 513);
                for (int j = 0; j < sz; j++) buf[j] = (unsigned char)(rnd() & 0xff);
                bink_audio_decode(&au, buf, sz);
            }

            bink_audio_free(&au);
        }
    }
    printf("fuzz-audio-decode: %d iterations done\\n", iters);
    return 0;
}