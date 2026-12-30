/* tools/fuzz/audio_decode_fuzz.c
 *
 * Focused fuzzer for bink_audio_decode: feeds structured bitstreams (edge-case
 * sizes, truncated packets, random bytes) directly to the decoder under ASan.
 * The container walk only exercises framing, so this reaches the bit reader,
 * RLE and band logic with arbitrary input.
 *
 * Each input is decoded twice: once by the normal decoder with the inlined
 * fast bit-reading helpers, and once by the slow-bit-path copy in
 * tools/fuzz/audio_slow.c. The return value, overlap state and PCM bytes must
 * match after every packet.
 *
 *   fuzz --fuzz-audio-decode [iters] [seed]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bink_audio.h"
#include "audio_slow.h"

static unsigned rnd_state;
static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 16) & 0x7fffu; }

static int check_state(BINKAUDIO* fast, BINKAUDIO* slow,
                       int iter, int packet, int rf, int rs) {
    int emitChannels;
    int ch;

    if (rf != rs || fast->accLen != slow->accLen || fast->first != slow->first ||
        memcmp(fast->prevS16, slow->prevS16,
               (size_t)BINK_AUDIO_MAX_CHANNELS * (size_t)fast->overlapLen *
               sizeof(int16_t)) != 0) {
        printf("fuzz-audio-decode: fast/slow mismatch iter=%d packet=%d"
               " sr=%d ch=%d dct=%d ret=%d/%d accLen=%d/%d first=%d/%d\n",
               iter, packet, fast->sampleRate, fast->channels, fast->useDct,
               rf, rs, fast->accLen, slow->accLen, fast->first, slow->first);
        return 1;
    }

    if (memcmp(fast->coeffs, slow->coeffs,
               (size_t)(fast->frameLen + 2) * sizeof(float)) != 0) {
        int i;
        printf("fuzz-audio-decode: fast/slow coeff mismatch iter=%d packet=%d"
               " sr=%d ch=%d dct=%d\n",
               iter, packet, fast->sampleRate, fast->channels, fast->useDct);
        for (i = 0; i < fast->frameLen + 2; i++) {
            unsigned uf, us;
            memcpy(&uf, &fast->coeffs[i], sizeof(uf));
            memcpy(&us, &slow->coeffs[i], sizeof(us));
            if (uf != us) {
                printf("  coeff[%d] fast=%08X slow=%08X\n", i, uf, us);
                break;
            }
        }
        return 1;
    }

    emitChannels = (!fast->useDct && fast->channels > 1)
        ? 2 : (fast->useDct ? fast->channels : 1);
    for (ch = 0; ch < emitChannels; ch++) {
        size_t bytes = (size_t)fast->accLen * sizeof(float);
        if (fast->acc[ch] == NULL || slow->acc[ch] == NULL) {
            if (fast->acc[ch] != slow->acc[ch]) {
                printf("fuzz-audio-decode: fast/slow acc/null mismatch iter=%d"
                       " packet=%d sr=%d ch=%d dct=%d accLen=%d ch=%d"
                       " null=%d/%d\n",
                       iter, packet, fast->sampleRate, fast->channels, fast->useDct,
                       fast->accLen, ch,
                       fast->acc[ch] == NULL, slow->acc[ch] == NULL);
                return 1;
            }
            continue;
        }
        if (memcmp(fast->acc[ch], slow->acc[ch], bytes) != 0) {
            int i;
            printf("fuzz-audio-decode: fast/slow PCM mismatch iter=%d packet=%d"
                   " sr=%d ch=%d dct=%d accLen=%d ch=%d\n",
                   iter, packet, fast->sampleRate, fast->channels, fast->useDct,
                   fast->accLen, ch);
            for (i = 0; i < fast->accLen; i++) {
                unsigned uf, us;
                memcpy(&uf, &fast->acc[ch][i], sizeof(uf));
                memcpy(&us, &slow->acc[ch][i], sizeof(us));
                if (uf != us) {
                    printf("  sample[%d] fast=%08X slow=%08X\n", i, uf, us);
                    break;
                }
            }
            return 1;
        }
    }
    return 0;
}

int fuzz_audio_decode(int iters, unsigned seed) {
    static const int rates[] = { 11025, 22050, 44100 };
    static const int channels[] = { 1, 2 };
    static const int dcts[] = { 0, 1 };
    unsigned char buf[512];
    int r, c, d, i, k, sz, packet;

    if (iters < 1) iters = 1;
    if (!seed) seed = 1;
    rnd_state = seed;

    for (i = 0; i < iters; i++) {
        for (r = 0; r < 3; r++)
        for (c = 0; c < 2; c++)
        for (d = 0; d < 2; d++) {
            BINKAUDIO fast, slow;
            packet = 0;
            memset(&fast, 0, sizeof(fast));
            memset(&slow, 0, sizeof(slow));
            if (!bink_audio_init(&fast, rates[r], channels[c], dcts[d])) continue;
            if (!bink_audio_init_slow(&slow, rates[r], channels[c], dcts[d])) {
                bink_audio_free(&fast);
                continue;
            }

            /* edge-case sizes (0..8) plus random packets up to 512 bytes */
            for (sz = 0; sz <= 8; sz++) {
                int j, rf, rs;
                for (j = 0; j < sz; j++) buf[j] = 0;
                rf = bink_audio_decode(&fast, buf, sz);
                rs = bink_audio_decode_slow(&slow, buf, sz);
                if (check_state(&fast, &slow, i, packet++, rf, rs)) {
                    bink_audio_free(&fast);
                    bink_audio_free_slow(&slow);
                    return 1;
                }
            }
            for (k = 0; k < 33; k++) {
                int j, rf, rs;
                sz = (int)(rnd() % 513);
                for (j = 0; j < sz; j++) buf[j] = (unsigned char)(rnd() & 0xff);
                rf = bink_audio_decode(&fast, buf, sz);
                rs = bink_audio_decode_slow(&slow, buf, sz);
                if (check_state(&fast, &slow, i, packet++, rf, rs)) {
                    bink_audio_free(&fast);
                    bink_audio_free_slow(&slow);
                    return 1;
                }
            }

            bink_audio_free(&fast);
            bink_audio_free_slow(&slow);
        }
    }
    printf("fuzz-audio-decode: %d iterations done\n", iters);
    return 0;
}
