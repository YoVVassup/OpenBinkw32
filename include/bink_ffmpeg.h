#pragma once
#ifndef BINK_FFMPEG_H
#define BINK_FFMPEG_H

#include <stdint.h>

#ifdef USE_FFMPEG

// bink_ffmpeg.c is compiled as C; without these guards a C++ consumer gets
// C++-mangled declarations that cannot link against the C definitions.
#ifdef __cplusplus
extern "C" {
#endif

int  bink_ffmpeg_open(const char* filename, int* w, int* h);
int  bink_ffmpeg_open_from_handle(intptr_t handle, const char* tempPath, int* w, int* h);
int  bink_ffmpeg_decode(int handle, uint8_t* yplane, uint8_t* uplane, uint8_t* vplane,
                         int ystride, int uvstride, int w, int h);
int  bink_ffmpeg_decode_audio(int handle, int16_t* samples, int max_samples);
void bink_ffmpeg_close(int handle);
int  bink_ffmpeg_get_frame_count(int handle);
int  bink_ffmpeg_get_fps(int handle, int* num, int* den);
int  bink_ffmpeg_seek(int handle, int frame);
int  bink_ffmpeg_has_audio(int handle);

#ifdef __cplusplus
}
#endif

// Magic byte detection
static inline int bink_is_bik_format(const uint8_t* header) {
    return (header[0] == 'B' && header[1] == 'I' && header[2] == 'K');
}

#endif

#endif
