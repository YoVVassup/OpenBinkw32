#pragma once
#ifndef BINK_AUDIO_DEVICE_H
#define BINK_AUDIO_DEVICE_H

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Device globals owned by bink_audio_device.c. */
extern HWAVEOUT g_waveOut;
extern int g_waveChannels;
extern BINKDEV* g_woDev;
extern struct BINKDEV_DS* g_dsDev;
extern void* g_milesDev;
extern s32 g_videoOnOff;
extern s32 g_soundOnOff;
extern int g_gotoAudioSuppress;

/* Audio device operations. */
int bink_audio_output_write(const s16* samples, int numSamples);
void bink_audio_output_close(void);
BINK_NOINLINE void bink_audio_service(HBINK bink);
BINK_NOINLINE int ds_pending_drain(void);
BINK_NOINLINE int miles_pending_drain(void);

s32 BINKAPI bink_devopen_waveout(void* devv, u32 freq, u32 bits,
                                 u32 channels, u32 fileFlags, void* bink);
void* BINKAPI bink_ds_factory(void* param);
void* BINKAPI bink_miles_factory(void* driver);

u32 bink_mult64anddiv(u32 a, u32 b, u32 c);

BINKDEV* bink_test_wo_dev(void);

#ifdef __cplusplus
}
#endif

#endif /* BINK_AUDIO_DEVICE_H */
