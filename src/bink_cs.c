// ============================================================================
// bink_cs.c — critical section for pending audio / waveOut
// ============================================================================

#include "bink_cs.h"
#include <windows.h>

// Serializes the pending ring and the waveOut device between the main
// thread (DoFrame write / CopyToBuffer+Wait flush / SetSoundOnOff close)
// and the background 10ms audio service (orig sub_10008BB0's Interlocked
// lock at bink+672). SRWLOCK, not a spin: flush may block inside
// waveOut waiting for a free header.
static SRWLOCK g_audioCS = SRWLOCK_INIT;

void audio_cs_enter(void) {
    AcquireSRWLockExclusive(&g_audioCS);
}

void audio_cs_leave(void) {
    ReleaseSRWLockExclusive(&g_audioCS);
}