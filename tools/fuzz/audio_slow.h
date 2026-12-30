/* Slow-bit-path build of src/bink_audio.c for differential fuzzing. */
#pragma once

#include <stdint.h>
#include "bink_audio.h"

#ifdef __cplusplus
extern "C" {
#endif

int bink_audio_init_slow(BINKAUDIO* audio, int sampleRate, int channels, int useDct);
int bink_audio_fuzz_coeffs_slow(BINKAUDIO* audio, const uint8_t* data, int dataSize);
int bink_audio_decode_slow(BINKAUDIO* audio, const uint8_t* data, int dataSize);
void bink_audio_free_slow(BINKAUDIO* audio);

#ifdef __cplusplus
}
#endif
