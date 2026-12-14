#pragma once
#ifndef BINK_PACING_H
#define BINK_PACING_H

#include "binkw32.h"
#include "bink_audio_state.h"

#ifdef __cplusplus
extern "C" {
#endif

u32 bink_mult64anddiv(u32 a, u32 b, u32 c);
void bink_timeblitframe(HBINK bink, u32 timer);
void bink_slowest_frame(HBINK bink, u32 now);
s32 bink_shouldskip(HBINK bink, s32 onlyreportskip);
void bink_resettimer(HBINK bink);
int audio_state_find(void* bink);
void audio_state_remove(void* bink);
void audio_state_ensure_track(int si, HBINK bink, u32 t);
u32 bink_dirty_map_bytes(const BINKSTRUCT* bink);
int bink_dirty_map_rows_i(const BINKSTRUCT* bink);
int bink_video_decode_frame(BINKSTRUCT* bink);
int bink_video_decode_plane(BINKSTRUCT* bink, int plane);
void bink_stage_frame(HBINK bink, u32 k, int force);
u32 bink_preload_avail(const BINKSTRUCT* bink, u32 frameOffset);

#ifdef __cplusplus
}
#endif

#endif /* BINK_PACING_H */
