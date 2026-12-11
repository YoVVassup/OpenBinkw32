#pragma once
#ifndef BINK_AUDIO_STATE_H
#define BINK_AUDIO_STATE_H

#include "binkw32.h"
#include "bink_audio.h"

#define MAX_BINK_HANDLES 16

typedef struct {
    void* bink;
    void** decoders;
    void** buffers;
    u32 numTracks;
    u32 bufSize;
    u32* trackBytes;
    u32* trackCaps;
    u32* trackOut;
    u32* trackTotal;
} AudioState;

#ifdef __cplusplus
extern "C" {
#endif

extern AudioState g_audioState[MAX_BINK_HANDLES];
extern int g_audioStateCount;

int audio_state_find(void* bink);
int audio_state_add(void* bink);
void audio_state_remove(void* bink);
void audio_state_ensure_track(int si, HBINK bink, u32 t);

#ifdef __cplusplus
}
#endif

#endif /* BINK_AUDIO_STATE_H */
