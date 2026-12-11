#pragma once
#ifndef BINK_AUDIO_PENDING_H
#define BINK_AUDIO_PENDING_H

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pending audio ring state is owned by binkw32.c; access it through these
   small accessors instead of touching the globals directly. */
s16* bink_pending_audio_get(void);
void bink_pending_audio_set(s16* p);
int  bink_pending_audio_cap_get(void);
void bink_pending_audio_cap_set(int v);
int  bink_pending_audio_channels_get(void);
void bink_pending_audio_channels_set(int v);
u32  bink_pending_audio_write_get(void);
void bink_pending_audio_write_set(u32 v);
u32  bink_pending_audio_read_get(void);
void bink_pending_audio_read_set(u32 v);

/* Pending ring operations. */
void bink_pending_ring_close(void);
void bink_audio_pending_write(const s16* samples, int numSamples);
void bink_audio_pending_flush(void);
void bink_audio_pending_reset(void);
void bink_audio_pending_pad(u32 targetBytes);

#ifdef __cplusplus
}
#endif

#endif /* BINK_AUDIO_PENDING_H */
