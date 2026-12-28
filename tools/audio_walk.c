// ============================================================================
// audio_walk.c — see audio_walk.h
//
// The walk mirrors the container layout binkw32.c itself uses: per frame, one
// [u32 audioSize][audioSize bytes] block per track, in track order. Inside a
// block the first 4 bytes are the packet header the decoder skips, and the
// bitstream starts right after it.
// ============================================================================
#include "audio_walk.h"
#include "bink_audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>

// Sanity bound for one packet's decoded sample count (256 blocks * frameLen).
#define AUDIO_WALK_MAX_SAMPLES (1u << 20)

static void digest_meta(AUDIO_WALK_TRACK* t, u32 packed) {
    memset(t, 0, sizeof(*t));
    t->rate = (int)(packed >> 16);
    if (t->rate == 0) t->rate = 22050;
    t->channels = (packed & 0x2000) ? 2 : 1;
    t->dct = (packed & 0x1000) != 0;
}

static int grow_pcm(s16** buf, unsigned* cap, unsigned need) {
    if (*cap >= need) return 1;
    {
        unsigned n = *cap ? *cap : 4096;
        s16* p;
        while (n < need) n *= 2;
        p = (s16*)realloc(*buf, (size_t)n * sizeof(s16));
        if (!p) return 0;
        *buf = p;
        *cap = n;
    }
    return 1;
}

int audio_walk(const char* path, int maxFrames, int track,
               AUDIO_WALK_READY on_ready, AUDIO_WALK_PCM on_pcm,
               void* user, AUDIO_WALK_RESULT* res) {
    HBINK b;
    BINKAUDIO au[AUDIO_WALK_MAX_TRACKS];
    int selected[AUDIO_WALK_MAX_TRACKS];
    int selectedCount = 0;
    u32 nt, frames, t, i;
    u8* frameBuf = NULL;
    u32 frameCap = 0;
    s16* pcm = NULL;
    unsigned pcmCap = 0;
    HANDLE hFile;
    int rc = 0;

    memset(res, 0, sizeof(*res));

    b = BinkOpen(path, 0);
    if (!b) {
        fprintf(stderr, "audio_walk: BinkOpen failed: %s\n", path);
        return 1;
    }

    nt = b->NumTracks;
    if (nt == 0) {
        /* No audio tracks: nothing to decode, treat as success. */
        BinkClose(b);
        return 0;
    }
    if (nt > AUDIO_WALK_MAX_TRACKS || !b->TrackSizes || !b->FrameOffsets) {
        fprintf(stderr, "audio_walk: no readable audio tracks in %s (NumTracks=%u)\n",
                path, nt);
        BinkClose(b);
        return 1;
    }
    res->numTracks = (int)nt;

    for (t = 0; t < nt; t++) {
        selected[t] = (track < 0 || (int)t == track);
        selectedCount += selected[t];
        digest_meta(&res->track[t], b->TrackSizes[t]);
    }
    if (track >= 0 && selectedCount == 0) {
        fprintf(stderr, "audio_walk: no track %d in %s (NumTracks=%u)\n", track, path, nt);
        BinkClose(b);
        return 2;
    }

    for (t = 0; t < nt; t++) {
        if (!selected[t]) continue;
        res->track[t].ready =
            bink_audio_init(&au[t], res->track[t].rate,
                            res->track[t].channels, res->track[t].dct);
        if (!res->track[t].ready)
            fprintf(stderr, "audio_walk: bink_audio_init failed for track %u\n", t);
    }
    if (on_ready) on_ready(user, res);

    frames = b->NumFrames;
    if (maxFrames > 0 && (u32)maxFrames < frames)
        frames = (u32)maxFrames;

    // Our own handle, not b->FileHandle: BinkOpen preloads small files and
    // releases the io state, and the frame table is absolute anyway.
    hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "audio_walk: cannot open %s\n", path);
        rc = 1;
        goto done;
    }
    {
        LARGE_INTEGER sz;
        if (GetFileSizeEx(hFile, &sz)) {
            if (sz.QuadPart > 0 && sz.QuadPart < (LONGLONG)b->FileSize)
                b->FileSize = (u32)sz.QuadPart;
        }
    }
    for (i = 0; i < frames && rc == 0; i++) {
        u32 nextIdx;
        u32 absOffset;
        u32 frameEnd;
        if ((b->FrameOffsets[i] & 0xFFFFFFFE) == 0) continue;
        absOffset = (b->FrameOffsets[i] & 0xFFFFFFFE) + b->HandleBaseOffset;
        nextIdx = (i + 1 < b->NumFrames) ? (b->FrameOffsets[i + 1] & 0xFFFFFFFE) : 0;
        frameEnd = (nextIdx != 0) ? (nextIdx + b->HandleBaseOffset) : b->FileSize;
        if (frameEnd > b->FileSize) frameEnd = b->FileSize;
        u32 rem;
        u8* p;
        DWORD got = 0;
        LARGE_INTEGER li;

        if (frameEnd <= absOffset) continue;
        if (frameEnd - absOffset > frameCap) {
            u32 grownCap = frameEnd - absOffset;
            u8* grown = (u8*)realloc(frameBuf, grownCap);
            if (!grown) { rc = 1; break; }
            frameBuf = grown;
            frameCap = grownCap;
        }
        li.QuadPart = absOffset;
        if (!SetFilePointerEx(hFile, li, NULL, FILE_BEGIN) ||
            !ReadFile(hFile, frameBuf, frameEnd - absOffset, &got, NULL) ||
            got != frameEnd - absOffset) {
            fprintf(stderr, "audio_walk: frame %u read failed (err=%lu)\n", i, GetLastError());
            rc = 1;
            break;
        }

        p = frameBuf;
        rem = frameEnd - absOffset;
        for (t = 0; t < nt && rem >= 4; t++) {
            u32 audioSize = *(u32*)p;
            p += 4;
            rem -= 4;
            if (audioSize < 4 || audioSize > rem) break;
            if (selected[t] && res->track[t].ready && audioSize >= 8) {
                int decoded = bink_audio_decode(&au[t], p + 4, (int)audioSize - 4);
                if (decoded <= 0 || (unsigned)decoded > AUDIO_WALK_MAX_SAMPLES) {
                    fprintf(stderr, "audio_walk: track %u frame %u: decoded=%d\n",
                            t, i, decoded);
                    rc = 1;
                    break;
                }
                res->samples += (unsigned)decoded;
                if (on_pcm) {
                    int planes = res->track[t].channels;
                    int ch, s;
                    if (!grow_pcm(&pcm, &pcmCap, (unsigned)decoded * (unsigned)planes)) {
                        rc = 1;
                        break;
                    }
                    for (s = 0; s < decoded; s++) {
                        for (ch = 0; ch < planes; ch++) {
                            float* plane = bink_audio_get_output(&au[t], ch);
                            float sample = plane[s] * 32768.0f;
                            long r = lrintf(sample);
                            if (r > 32767) r = 32767;
                            if (r < -32768) r = -32768;
                            pcm[s * planes + ch] = (s16)r;
                        }
                    }
                    on_pcm(user, (int)t, decoded, pcm);
                }
            }
            p += audioSize;
            rem -= audioSize;
        }
    }
    CloseHandle(hFile);

done:
    for (t = 0; t < nt; t++)
        if (selected[t] && res->track[t].ready) bink_audio_free(&au[t]);
    free(pcm);
    free(frameBuf);
    BinkClose(b);
    res->framesWalked = i < frames ? i : frames;
    return rc;
}
