// ============================================================================
// audio_walk.h — container audio walk shared by audio_correctness and fuzz
//
// Reads a Bink 1 file's per-frame audio packets straight out of the container
// and drives bink_audio_decode on them, so tracks the public BinkOpenTrack gate
// rejects (DCT, flags bit 0x1000 without 0x8000) are reachable too.
//
// The walk is deliberately self-contained: it parses the frame table itself and
// never trusts packet sizes beyond the bytes actually read, which is exactly
// the behaviour an ASan build needs to fuzz.
// ============================================================================
#ifndef AUDIO_WALK_H
#define AUDIO_WALK_H

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_WALK_MAX_TRACKS 32

/* FNV-1a (32-bit) over raw bytes. One definition for the digest
   audio_correctness prints and the digest the golden tests pin, so a
   recomputed value can never disagree through a copy-paste drift. */
static inline u32 audio_walk_fnv1a(u32 h, const void* data, size_t n) {
    const u8* p = (const u8*)data;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

typedef struct {
    int rate;
    int channels;
    int dct;
    int ready;                              /* bink_audio_init succeeded */
} AUDIO_WALK_TRACK;

typedef struct {
    int numTracks;
    unsigned framesWalked;
    unsigned long long samples;             /* per-channel samples decoded */
    AUDIO_WALK_TRACK track[AUDIO_WALK_MAX_TRACKS];
} AUDIO_WALK_RESULT;

/* Called once after the container is open and `res->track[]` is filled, before
   any packet is decoded: the place to size buffers from track metadata. */
typedef void (*AUDIO_WALK_READY)(void* user, const AUDIO_WALK_RESULT* res);

/* Called once per decoded block with interleaved s16le PCM. `samples` is per
   channel; the buffer is valid only for the duration of the call. */
typedef void (*AUDIO_WALK_PCM)(void* user, int track, int samples,
                               const s16* pcm);

/* Walks and decodes the file's audio.
   maxFrames 0 walks every frame; track < 0 decodes every track.
   Returns 0 on success, 1 on open/read/decode failure, 2 for an unknown track. */
int audio_walk(const char* path, int maxFrames, int track,
               AUDIO_WALK_READY on_ready, AUDIO_WALK_PCM on_pcm,
               void* user, AUDIO_WALK_RESULT* res);

#ifdef __cplusplus
}
#endif

#endif
