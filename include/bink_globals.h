#pragma once
#ifndef BINK_GLOBALS_H
#define BINK_GLOBALS_H

#include <windows.h>
#include <stdio.h>
#include "binkw32.h"
#include "bink_audio_state.h"
#include "bink_audio_device.h"
#include "bink_config.h"
#include "bink_log.h"
#include "bink_memory.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Core logging and timing state. */
extern const char* g_lastFunc;
extern int g_lastOrd;

/* Lifecycle and pacing state. */
extern s32 g_pauseState;
extern s32 g_simulateSpeed;
extern s32 g_frameRateOverride;
extern s32 g_frameRateDiv;
extern void* g_ioFunc;
extern s32 g_ioSize;
extern void* g_soundSysFunc;
extern s32 g_soundOpenCount;
extern s32 g_soundTrackSelect;
extern BINK_DEVOPEN g_devOpen;

#ifdef __cplusplus
}
#endif

#endif /* BINK_GLOBALS_H */
