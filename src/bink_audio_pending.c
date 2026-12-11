#include "binkw32.h"
#include "bink_audio_pending.h"
#include "bink_audio_device.h"
#include "bink_cs.h"
#include "bink_audio.h"
#include "bink_config.h"
#include "bink_log.h"
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <string.h>
#include <stdlib.h>

#define BINK_AUDIO_BUFFERS 4
#define BINK_AUDIO_BUFFER_SAMPLES 1920
#define PENDING_AUDIO_MAX_SAMPLES (1920 * 4)

extern void* bink_malloc(unsigned int size);
extern void bink_free(void* ptr);

void bink_pending_ring_close(void) {
    audio_cs_enter();
    if (bink_pending_audio_get() && bink_pending_audio_write_get() > bink_pending_audio_read_get()) {
        if (g_dsDev)
            ds_pending_drain();
        else if (g_milesDev)
            miles_pending_drain();
    }
    if (bink_pending_audio_get()) { bink_free(bink_pending_audio_get()); bink_pending_audio_set(NULL); }
    bink_pending_audio_cap_set(0);
    bink_pending_audio_write_set(0);
    bink_pending_audio_read_set(0);
    audio_cs_leave();
}


BINK_NOINLINE void bink_audio_pending_write(const s16* samples, int numSamples) {
    if (numSamples <= 0) return;
    if (g_waveChannels < 1 || g_waveChannels > BINK_AUDIO_MAX_CHANNELS) return;
    audio_cs_enter();
    // A channel-count change (a second handle opening mono vs stereo) changes
    // every frame's byte stride; the old block cannot follow it, so rebuild
    // instead of writing the new stride into the old allocation.
    if (bink_pending_audio_get() && bink_pending_audio_channels_get() != g_waveChannels) {
        bink_free(bink_pending_audio_get());
        bink_pending_audio_set(NULL);
        bink_pending_audio_write_set(0);
        bink_pending_audio_read_set(0);
    }
    if (!bink_pending_audio_get()) {
        bink_pending_audio_cap_set(PENDING_AUDIO_MAX_SAMPLES);
        bink_pending_audio_set((s16*)bink_malloc(bink_pending_audio_cap_get() * g_waveChannels * sizeof(s16)));
        bink_pending_audio_channels_set(g_waveChannels);
        bink_pending_audio_write_set(0);
        bink_pending_audio_read_set(0);
    }
    // Grow if this frame's burst exceeds capacity (frame0 can emit many
    // blocks at once; dropping here would truncate playback).
    int needed = (int)bink_pending_audio_write_get() + numSamples;
    if (needed > bink_pending_audio_cap_get()) {
        int newCap = bink_pending_audio_cap_get();
        while (newCap < needed && newCap < (1 << 18)) newCap *= 2;
        s16* nb = (s16*)bink_malloc(newCap * g_waveChannels * sizeof(s16));
        if (nb) {
            memcpy(nb, bink_pending_audio_get(), bink_pending_audio_write_get() * g_waveChannels * sizeof(s16));
            bink_free(bink_pending_audio_get());
            bink_pending_audio_set(nb);
            bink_pending_audio_cap_set(newCap);
        } else {
            // OOM: drop excess (should not happen)
            numSamples = bink_pending_audio_cap_get() - (int)bink_pending_audio_write_get();
        }
    }
    if (numSamples > 0) {
        memcpy(bink_pending_audio_get() + bink_pending_audio_write_get() * g_waveChannels, samples,
               numSamples * g_waveChannels * sizeof(s16));
        bink_pending_audio_write_set(bink_pending_audio_write_get() + (u32)numSamples);
    }
    audio_cs_leave();
}

// Flush pending audio to waveOut (called from BinkCopyToBuffer)
void bink_audio_pending_flush(void) {
    if (!bink_pending_audio_get() || bink_pending_audio_write_get() <= bink_pending_audio_read_get()) return;
    audio_cs_enter();
    if (!bink_pending_audio_get() || bink_pending_audio_write_get() <= bink_pending_audio_read_get()) {
        audio_cs_leave();
        return;
    }
    int avail;
    if (g_dsDev) {
        // DirectSound mode: feed the secondary buffer straight from the ring
        // through the device slots (service/getPos/commit); the drain moves
        // g_pendingAudioRead itself and defers like the write path does.
        ds_pending_drain();
    } else if (g_milesDev) {
        // Miles mode: feed the two lock halves through the device vtable
        // (service/getPos/commit); the drain moves g_pendingAudioRead itself.
        miles_pending_drain();
    } else {
        avail = (int)(bink_pending_audio_write_get() - bink_pending_audio_read_get());
        while (avail >= BINK_AUDIO_BUFFER_SAMPLES) {
            u32 pendb = (u32)avail * (u32)g_waveChannels * (u32)sizeof(s16);
            if (g_woDev && g_waveOut && pendb <= g_woDev->blockBytes)
                break;
            // Stop at the first deferred chunk — the rest stays pending and is
            // retried on the next flush instead of blocking here.
            if (!bink_audio_output_write(bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels,
                                         BINK_AUDIO_BUFFER_SAMPLES))
                break;
            bink_pending_audio_read_set(bink_pending_audio_read_get() + BINK_AUDIO_BUFFER_SAMPLES);
            avail -= BINK_AUDIO_BUFFER_SAMPLES;
        }
    }
    // Shift remaining samples to start of buffer
    avail = (int)(bink_pending_audio_write_get() - bink_pending_audio_read_get());
    if (bink_pending_audio_read_get() > 0 && avail > 0) {
        memmove(bink_pending_audio_get(), bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels,
                avail * g_waveChannels * sizeof(s16));
    }
    bink_pending_audio_write_set((u32)avail);
    bink_pending_audio_read_set(0);
    audio_cs_leave();
}

// Reset the pending ring without touching the device (orig SetSoundOnOff's
// "no device" path rewinds the mixer ring: [0x290]=[0x294]=[0x288], [0x29C]=0).
BINK_NOINLINE void bink_audio_pending_reset(void) {
    audio_cs_enter();
    bink_pending_audio_write_set(0);
    bink_pending_audio_read_set(0);
    audio_cs_leave();
}

BINK_NOINLINE void bink_audio_pending_pad(u32 targetBytes) {
    u32 availB, need, ch;
    int avail, needed;
    if (!bink_pending_audio_get() || g_waveChannels <= 0) return;
    ch = (u32)g_waveChannels;
    audio_cs_enter();
    if (!bink_pending_audio_get() || bink_pending_audio_write_get() < bink_pending_audio_read_get()) {
        audio_cs_leave();
        return;
    }
    avail = (int)(bink_pending_audio_write_get() - bink_pending_audio_read_get());
    availB = (u32)avail * ch * (u32)sizeof(s16);
    if (availB >= targetBytes) {
        audio_cs_leave();
        return;
    }
    need = (targetBytes - availB) / (ch * (u32)sizeof(s16));
    if (need == 0) {
        audio_cs_leave();
        return;
    }
    needed = (int)bink_pending_audio_write_get() + (int)need;
    if (needed > bink_pending_audio_cap_get()) {
        int newCap = bink_pending_audio_cap_get();
        s16* nb;
        while (newCap < needed) newCap *= 2;
        if (newCap < PENDING_AUDIO_MAX_SAMPLES) newCap = PENDING_AUDIO_MAX_SAMPLES;
        nb = (s16*)bink_malloc(newCap * g_waveChannels * sizeof(s16));
        if (!nb) {
            audio_cs_leave();
            return;
        }
        memcpy(nb, bink_pending_audio_get(), bink_pending_audio_write_get() * g_waveChannels * sizeof(s16));
        bink_free(bink_pending_audio_get());
        bink_pending_audio_set(nb);
        bink_pending_audio_cap_set(newCap);
    }
    memmove(bink_pending_audio_get() + (bink_pending_audio_read_get() + (int)need) * g_waveChannels,
            bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels,
            avail * g_waveChannels * (int)sizeof(s16));
    memset(bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels, 0,
           (int)need * g_waveChannels * (int)sizeof(s16));
    bink_pending_audio_write_set(bink_pending_audio_write_get() + (u32)need);
    audio_cs_leave();
}
