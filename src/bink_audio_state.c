// ============================================================================
// bink_audio_state.c — audio track state
// ============================================================================

#include "bink_audio_state.h"
#include "bink_globals.h"
#include "bink_audio.h"
#include "bink_log.h"
#include "bink_memory.h"
#include <string.h>


// Global audio state — decoders stored here, not in BINKSTRUCT (layout mismatch)
AudioState g_audioState[MAX_BINK_HANDLES];
int g_audioStateCount = 0;

int audio_state_find(void* bink) {
    for (int i = 0; i < g_audioStateCount; i++)
        if (g_audioState[i].bink == bink) return i;
    return -1;
}

BINK_NOINLINE int audio_state_add(void* bink) {
    if (g_audioStateCount >= MAX_BINK_HANDLES) return -1;
    g_audioState[g_audioStateCount].bink = bink;
    g_audioState[g_audioStateCount].decoders = NULL;
    g_audioState[g_audioStateCount].buffers = NULL;
    g_audioState[g_audioStateCount].numTracks = 0;
    g_audioState[g_audioStateCount].bufSize = 0;
    g_audioState[g_audioStateCount].trackBytes = NULL;
    g_audioState[g_audioStateCount].trackCaps = NULL;
    g_audioState[g_audioStateCount].trackOut = NULL;
    g_audioState[g_audioStateCount].trackTotal = NULL;
    return g_audioStateCount++;
}

void audio_state_remove(void* bink) {
    int idx = audio_state_find(bink);
    if (idx < 0) return;
    if (g_audioState[idx].decoders) {
        // Walk only the slots the allocation really holds: the byte count
        // at open is u32-truncated (nt=0x84000001 -> 512MB -> 67108865
        // slots), so looping to numTracks would read past the array and
        // hand garbage pointers to bink_audio_free (div_0015 faulted here).
        u32 slots = (u32)(g_audioState[idx].numTracks * sizeof(void*)) / (u32)sizeof(void*);
        if (slots > g_audioState[idx].numTracks) slots = g_audioState[idx].numTracks;
        for (u32 i = 0; i < slots; i++) {
            if (g_audioState[idx].decoders[i]) {
                bink_audio_free((BINKAUDIO*)g_audioState[idx].decoders[i]);
                bink_free(g_audioState[idx].decoders[i]);
            }
        }
        bink_free((void*)g_audioState[idx].decoders);
    }
    if (g_audioState[idx].buffers) {
        u32 slots = (u32)(g_audioState[idx].numTracks * sizeof(void*)) / (u32)sizeof(void*);
        if (slots > g_audioState[idx].numTracks) slots = g_audioState[idx].numTracks;
        for (u32 i = 0; i < slots; i++) {
            if (g_audioState[idx].buffers[i]) bink_free(g_audioState[idx].buffers[i]);
        }
        bink_free((void*)g_audioState[idx].buffers);
    }
    if (g_audioState[idx].trackBytes) bink_free(g_audioState[idx].trackBytes);
    if (g_audioState[idx].trackCaps) bink_free(g_audioState[idx].trackCaps);
    if (g_audioState[idx].trackOut) bink_free(g_audioState[idx].trackOut);
    if (g_audioState[idx].trackTotal) bink_free(g_audioState[idx].trackTotal);
    g_audioState[idx] = g_audioState[g_audioStateCount - 1];
    g_audioStateCount--;
}

// Per-track audio setup, run lazily on first use. Orig's BinkOpen never
// walks every track — it only prepares the one selected track
// (hexrays :14561-14653) — so an eager O(nt) decoder loop at open both
// faulted (memset of a NULL 4MB buffer once malloc gave out) and spun for
// seconds on mutated NumTracks (12545 / 0x84000001). Decoders are created
// on demand instead; NULL slots stay skipped exactly as before.
void audio_state_ensure_track(int si, BINKSTRUCT* bink, u32 t) {
    if (si < 0 || t >= g_audioState[si].numTracks) return;
    if (!g_audioState[si].decoders || !g_audioState[si].buffers ||
        g_audioState[si].decoders[t]) return;
    // TrackSizes packs: upper 16 bits = sample rate, lower 16 bits = flags
    u32 packed = bink->TrackSizes ? bink->TrackSizes[t] : 0;
    u32 sampleRate = packed >> 16;
    u32 trackFlags = packed & 0xFFFF;
    if (sampleRate == 0) sampleRate = 22050;
    int useDct = (trackFlags & 0x1000) ? 1 : 0;
    int channels = (trackFlags & 0x2000) ? 2 : 1;

    if (g_binkLog) {
        BINK_LOG( "  track %u: packed=0x%08x flags=0x%x sr=%u ch=%d dct=%d\n",
            t, packed, trackFlags, sampleRate, channels, useDct);
        BINK_FFLUSH();
    }
    BINKAUDIO* audio = (BINKAUDIO*)bink_malloc(sizeof(BINKAUDIO));
    if (!audio) return;
    bink_audio_init(audio, sampleRate, channels, useDct);
    int blockSize = bink_audio_get_block_size(audio);
    // Track buffer sized by header max_decoded_size (orig [3]=maxSize);
    // one video frame may decode to many blocks (frame0 of bik_1.0m:
    // 18 blocks = 34560 bytes). Fallback: at least one block.
    u32 bufSize = (bink->TrackMaxSizes && bink->TrackMaxSizes[t]) ?
        bink->TrackMaxSizes[t] : (u32)(blockSize * channels * sizeof(s16));
    if (bufSize < (u32)(blockSize * channels * sizeof(s16)))
        bufSize = blockSize * channels * sizeof(s16);
    if (bufSize > (1u << 22)) bufSize = 1u << 22;  // sanity cap 4MB
    s16* buf = (s16*)bink_malloc(bufSize);
    if (!buf) {
        // Mutated TrackMaxSizes can exhaust memory here (the old eager
        // loop memset the NULL pointer and faulted); keep the slot NULL
        // so the track is skipped like orig's failed track setup.
        bink_audio_free(audio);
        bink_free(audio);
        return;
    }
    memset(buf, 0, bufSize);
    g_audioState[si].decoders[t] = audio;
    g_audioState[si].buffers[t] = buf;
    if (bufSize > g_audioState[si].bufSize)
        g_audioState[si].bufSize = bufSize;

    // Pre-size the decode accumulator from the track's max decoded size so
    // the first multi-block packet does not reallocate it per block.
    {
        int maxSamples = (int)(bufSize / ((u32)channels * sizeof(s16)));
        bink_audio_reserve(audio, maxSamples);
    }

    // Track duration in samples = NumFrames * FrameRateDiv * sampleRate / FrameRate.
    // Orig truncates the final block to this cap (bik_1.0m frame19:
    // 900 samples instead of 960, total exactly 44100 = 30*22050/15).
    if (bink->FrameRate > 0) {
        u32 sr = audio->sampleRate;
        int ch = audio->channels;
        int dct = audio->useDct;
        if (!dct && ch > 1) sr /= (u32)ch;
        unsigned long long total =
            ((unsigned long long)bink->NumFrames * bink->FrameRateDiv * sr) / bink->FrameRate;
        if (g_audioState[si].trackTotal)
            g_audioState[si].trackTotal[t] = (u32)total;
    }
    if (g_audioState[si].trackCaps) {
        u32 minCap = (u32)(blockSize * channels * sizeof(s16));
        u32 cap = (bink->TrackMaxSizes && bink->TrackMaxSizes[t]) ?
            bink->TrackMaxSizes[t] : minCap;
        if (cap < minCap) cap = minCap;
        g_audioState[si].trackCaps[t] = cap;
    }
}
