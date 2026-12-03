// ============================================================================
// binkw32.c — Main DLL entry point and API dispatch
// ============================================================================

#include "binkw32.h"
#include "bink_audio.h"
#include "bink_video_decoder.h"
#include "bink_config.h"
#include "bink_log.h"
#ifdef USE_FFMPEG
#include "bink_ffmpeg.h"
#endif
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
// dsound.h pulls objbase.h itself; the C-interface macros it defines are what
// the DirectSound driver below uses (no dsound.lib link — the DLL itself is
// loaded dynamically, mirroring orig 1002A940's LoadLibraryA("DSOUND.DLL")).
#include <dsound.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

// ============================================================================
// Simple waveOut audio output
// ============================================================================

#define BINK_AUDIO_BUFFERS 4
#define BINK_AUDIO_BUFFER_SAMPLES 1920
#define PENDING_AUDIO_MAX_SAMPLES (1920 * 4)  // Max 4 frames of pending audio

// Forward declarations for memory and log functions (defined later)
void* bink_malloc(unsigned int size);
void bink_free(void* ptr);
// Dirty-map byte count shared with the container's open-time allocation
// (bink_container.c); u32 multiply-before-shift like orig.
u32 bink_dirty_map_bytes(const BINKSTRUCT* bink);
int bink_dirty_map_rows_i(const BINKSTRUCT* bink);
// Nominal Y|U|V extent from padded dims, u32 wraps included. The single
// formula used by the open-time allocation/fill and the close-time bounds.
static u32 bink_plane_bytes(u32 padW, u32 padH) {
    return padW * padH + 2u * ((padW >> 1) * (padH >> 1));
}
static u32 bink_mult64anddiv(u32 a, u32 b, u32 c);
static HWAVEOUT g_waveOut = NULL;
static WAVEHDR g_waveHdr[BINK_AUDIO_BUFFERS];
static s16* g_waveData[BINK_AUDIO_BUFFERS];
static int g_waveHead = 0;
static int g_waveSampleRate = 0;
static int g_waveChannels = 0;
static s32 g_videoOnOff = 1;
static s32 g_soundOnOff = 1;
static BINKDEV* g_woDev = NULL;
#ifndef OPENBINKW32_EXPORTS
// Static unit-test build only: lets the audio DEVOPEN failure test prove the
// process-wide pointer is cleared before the temporary BINKDEV goes away.
BINKDEV* bink_test_wo_dev(void) { return g_woDev; }
#endif

// DirectSound branch state — the full driver lives in its own section right
// after the waveOut one; these forward declarations let the pending-ring
// flush/close above branch on it without seeing the struct yet.
struct BINKDEV_DS;
static struct BINKDEV_DS* g_dsDev = NULL;   // active DS device (drain branch)
static BINK_NOINLINE int ds_pending_drain(void);
static void* g_milesDev = NULL;             // active Miles device (drain branch)
static BINK_NOINLINE int miles_pending_drain(void);

// Pending audio buffer — stores decoded audio between BinkDoFrame and BinkCopyToBuffer
static s16* g_pendingAudio = NULL;
static int g_pendingAudioCap = 0;       // capacity in samples (grows as needed)
static int g_pendingAudioChannels = 0;  // channel count the block was sized for
static int g_pendingAudioWrite = 0;
static int g_pendingAudioRead = 0;
// Serializes the pending ring and the waveOut device between the main
// thread (DoFrame write / CopyToBuffer+Wait flush / SetSoundOnOff close)
// and the background 10ms audio service (orig sub_10008BB0's Interlocked
// lock at bink+672). Critical section, not a spin: flush may block inside
// waveOut waiting for a free header.
static CRITICAL_SECTION g_audioCS;
static volatile LONG g_audioCSState = 0;   // 0=uninit, 1=initializing, 2=ready
static void audio_cs_enter(void) {
    if (g_audioCSState != 2) {
        if (InterlockedCompareExchange(&g_audioCSState, 1, 0) == 0) {
            InitializeCriticalSection(&g_audioCS);
            InterlockedExchange(&g_audioCSState, 2);
        } else {
            while (g_audioCSState != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_audioCS);
}
static BINK_NOINLINE void audio_cs_leave(void) { LeaveCriticalSection(&g_audioCS); }

// Set while BinkGoto catch-up decodes intermediate frames — audio is decoded
// (to advance decoder state) but not written to the pending buffer
static int g_gotoAudioSuppress = 0;

static void bink_audio_output_init(int sampleRate, int channels) {
    if (g_binkLog) { BINK_LOG( "  bink_audio_output_init ENTER: sr=%d ch=%d g_waveOut=%p\n",
        sampleRate, channels, (void*)(uintptr_t)g_waveOut); BINK_FFLUSH(); }
    if (g_waveOut) return;
    g_waveSampleRate = sampleRate;
    g_waveChannels = channels;

    WAVEFORMATEX wfx = {0};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = channels;
    wfx.nSamplesPerSec = sampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = channels * 2;
    wfx.nAvgBytesPerSec = sampleRate * wfx.nBlockAlign;

    if (waveOutOpen(&g_waveOut, WAVE_MAPPER, (WAVEFORMATEX*)&wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g_waveOut = NULL;
        if (g_binkLog) { BINK_LOG( "  waveOutOpen FAILED\n"); BINK_FFLUSH(); }
        return;
    }
    if (g_binkLog) { BINK_LOG( "  waveOutOpen OK: g_waveOut=%p\n", (void*)(uintptr_t)g_waveOut); BINK_FFLUSH(); }

    for (int i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        g_waveData[i] = (s16*)bink_malloc(BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16));
        if (!g_waveData[i]) {
            // Device buffers are not an open-failure site: unwind the headers
            // and buffers prepared so far, close the device, and let the
            // DEVOPEN report failure so BinkOpen falls back to video-only.
            for (int j = 0; j < i; j++) {
                waveOutUnprepareHeader(g_waveOut, &g_waveHdr[j], sizeof(WAVEHDR));
                if (g_waveData[j]) { bink_free(g_waveData[j]); g_waveData[j] = NULL; }
            }
            waveOutClose(g_waveOut);
            g_waveOut = NULL;
            g_waveHead = 0;
            return;
        }
        memset(g_waveData[i], 0, BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16));
        memset(&g_waveHdr[i], 0, sizeof(WAVEHDR));
        g_waveHdr[i].lpData = (LPSTR)g_waveData[i];
        g_waveHdr[i].dwBufferLength = BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16);
        g_waveHdr[i].dwFlags = WHDR_DONE;
        waveOutPrepareHeader(g_waveOut, &g_waveHdr[i], sizeof(WAVEHDR));
    }
    g_waveHead = 0;
    if (g_binkLog) { BINK_LOG( "  waveOut OK: %dHz %dch\n", sampleRate, channels); BINK_FFLUSH(); }
}

// Returns 1 when every sample was queued, 0 when the driver still owns the
// next header (defer the remainder to the following flush).
//
// NON-BLOCKING on purpose: orig's audio pump (sub_10008BB0) only writes while
// the ring has room and otherwise breaks out — it never spins on the device.
// We used to Sleep(1) up to 64x waiting for WHDR_INQUEUE to clear; that wait
// happens after the A110 blit-flush, so none of it lands in TotalBlitTime —
// it only inflated TotalTime (+~474ms / 30 frames ≈ +25% in sound mode) and
// pushed us behind schedule, which is what drove SkippedBlits 12 -> 23.
static int bink_audio_output_write(const s16* samples, int numSamples) {
    if (!g_waveOut) return 1;
    if (!g_soundOnOff) {
        if (g_binkLog) { BINK_LOG("  MUTE: drop %d samples\n", numSamples); BINK_FFLUSH(); }
        return 1;   // muted -> caller consumes the samples
    }

    // A frame's burst can exceed one waveOut buffer (frame0 = many blocks);
    // loop over the full buffer so no samples are dropped while headers free up.
    int off = 0;
    while (off < numSamples) {
        // Driver owns this header -> stop and let the caller keep the rest.
        if ((g_waveHdr[g_waveHead].dwFlags & WHDR_INQUEUE) != 0)
            return (off > 0);
        int chunk = numSamples - off;
        if (chunk > BINK_AUDIO_BUFFER_SAMPLES)
            chunk = BINK_AUDIO_BUFFER_SAMPLES;

        memcpy(g_waveData[g_waveHead], samples + off * g_waveChannels,
               chunk * g_waveChannels * sizeof(s16));
        g_waveHdr[g_waveHead].dwBytesRecorded = chunk * g_waveChannels * sizeof(s16);
        waveOutWrite(g_waveOut, &g_waveHdr[g_waveHead], sizeof(WAVEHDR));
        if (g_woDev) {
            g_woDev->blockBytesDone += (u32)(chunk * g_waveChannels * (int)sizeof(s16));
            if (!g_woDev->blockCount && g_woDev->blockBytesDone > g_woDev->threshold)
                g_woDev->blockCount = 1;
        }
        if (g_binkLog) { BINK_LOG("  waveOutWrite: %d samples (head=%d off=%d/%d)\n",
            chunk, g_waveHead, off, numSamples); BINK_FFLUSH(); }
        g_waveHead = (g_waveHead + 1) % BINK_AUDIO_BUFFERS;
        off += chunk;
    }
    return 1;
}

// Ring teardown for the vtable-driven backends (DirectSound, Miles): drain
// what the device will still accept right now (same non-blocking contract as
// the flush), then free the block. The waveOut path below has its own tail
// flush — winmm needs real headers, a reset and a close. The caller keeps the
// drain's device (g_dsDev/g_milesDev) armed until this returns; the lock is
// taken here.
static void bink_pending_ring_close(void) {
    audio_cs_enter();
    if (g_pendingAudio && g_pendingAudioWrite > g_pendingAudioRead) {
        if (g_dsDev)
            ds_pending_drain();
        else if (g_milesDev)
            miles_pending_drain();
    }
    if (g_pendingAudio) { bink_free(g_pendingAudio); g_pendingAudio = NULL; }
    g_pendingAudioCap = 0;
    g_pendingAudioWrite = 0;
    g_pendingAudioRead = 0;
    audio_cs_leave();
}

static void bink_audio_output_close(void) {
    // DirectSound mode: winmm was never opened, so only the ring goes — with
    // whatever PCM it still holds drained through the device first.
    if (g_dsDev) { bink_pending_ring_close(); return; }
    if (!g_waveOut) return;
    audio_cs_enter();
    if (!g_waveOut) { audio_cs_leave(); return; }   // re-check under the lock
    // Flush any remaining pending tail (partial final chunk) before reset,
    // otherwise the last < BINK_AUDIO_BUFFER_SAMPLES samples are lost.
    if (g_pendingAudio && g_pendingAudioWrite > g_pendingAudioRead) {
        int tail = g_pendingAudioWrite - g_pendingAudioRead;
        if (tail > 0)
            bink_audio_output_write(g_pendingAudio + g_pendingAudioRead * g_waveChannels, tail);
        g_pendingAudioRead = g_pendingAudioWrite;
    }
    waveOutReset(g_waveOut);
    for (int i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        waveOutUnprepareHeader(g_waveOut, &g_waveHdr[i], sizeof(WAVEHDR));
        if (g_waveData[i]) { bink_free(g_waveData[i]); g_waveData[i] = NULL; }
    }
    waveOutClose(g_waveOut);
    g_waveOut = NULL;
    if (g_pendingAudio) { bink_free(g_pendingAudio); g_pendingAudio = NULL; }
    g_pendingAudioCap = 0;
    g_pendingAudioWrite = 0;
    g_pendingAudioRead = 0;
    audio_cs_leave();
}

// Write decoded audio samples to pending buffer (called from BinkDoFrame)
static BINK_NOINLINE void bink_audio_pending_write(const s16* samples, int numSamples) {
    if (numSamples <= 0) return;
    audio_cs_enter();
    // A channel-count change (a second handle opening mono vs stereo) changes
    // every frame's byte stride; the old block cannot follow it, so rebuild
    // instead of writing the new stride into the old allocation.
    if (g_pendingAudio && g_pendingAudioChannels != g_waveChannels) {
        bink_free(g_pendingAudio);
        g_pendingAudio = NULL;
        g_pendingAudioWrite = 0;
        g_pendingAudioRead = 0;
    }
    if (!g_pendingAudio) {
        g_pendingAudioCap = PENDING_AUDIO_MAX_SAMPLES;
        g_pendingAudio = (s16*)bink_malloc(g_pendingAudioCap * g_waveChannels * sizeof(s16));
        g_pendingAudioChannels = g_waveChannels;
        g_pendingAudioWrite = 0;
        g_pendingAudioRead = 0;
    }
    // Grow if this frame's burst exceeds capacity (frame0 can emit many
    // blocks at once; dropping here would truncate playback).
    int needed = g_pendingAudioWrite + numSamples;
    if (needed > g_pendingAudioCap) {
        int newCap = g_pendingAudioCap;
        while (newCap < needed) newCap *= 2;
        s16* nb = (s16*)bink_malloc(newCap * g_waveChannels * sizeof(s16));
        if (nb) {
            memcpy(nb, g_pendingAudio, g_pendingAudioWrite * g_waveChannels * sizeof(s16));
            bink_free(g_pendingAudio);
            g_pendingAudio = nb;
            g_pendingAudioCap = newCap;
        } else {
            // OOM: drop excess (should not happen)
            numSamples = g_pendingAudioCap - g_pendingAudioWrite;
        }
    }
    if (numSamples > 0) {
        memcpy(g_pendingAudio + g_pendingAudioWrite * g_waveChannels, samples,
               numSamples * g_waveChannels * sizeof(s16));
        g_pendingAudioWrite += numSamples;
    }
    audio_cs_leave();
}

// Flush pending audio to waveOut (called from BinkCopyToBuffer)
static void bink_audio_pending_flush(void) {
    if (!g_pendingAudio || g_pendingAudioWrite <= g_pendingAudioRead) return;
    audio_cs_enter();
    if (!g_pendingAudio || g_pendingAudioWrite <= g_pendingAudioRead) {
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
        avail = g_pendingAudioWrite - g_pendingAudioRead;
        while (avail >= BINK_AUDIO_BUFFER_SAMPLES) {
            u32 pendb = (u32)avail * (u32)g_waveChannels * (u32)sizeof(s16);
            if (g_woDev && g_waveOut && pendb <= g_woDev->blockBytes)
                break;
            // Stop at the first deferred chunk — the rest stays pending and is
            // retried on the next flush instead of blocking here.
            if (!bink_audio_output_write(g_pendingAudio + g_pendingAudioRead * g_waveChannels,
                                         BINK_AUDIO_BUFFER_SAMPLES))
                break;
            g_pendingAudioRead += BINK_AUDIO_BUFFER_SAMPLES;
            avail -= BINK_AUDIO_BUFFER_SAMPLES;
        }
    }
    // Shift remaining samples to start of buffer
    avail = g_pendingAudioWrite - g_pendingAudioRead;
    if (g_pendingAudioRead > 0 && avail > 0) {
        memmove(g_pendingAudio, g_pendingAudio + g_pendingAudioRead * g_waveChannels,
                avail * g_waveChannels * sizeof(s16));
    }
    g_pendingAudioWrite = avail;
    g_pendingAudioRead = 0;
    audio_cs_leave();
}

// Reset the pending ring without touching the device (orig SetSoundOnOff's
// "no device" path rewinds the mixer ring: [0x290]=[0x294]=[0x288], [0x29C]=0).
static BINK_NOINLINE void bink_audio_pending_reset(void) {
    audio_cs_enter();
    g_pendingAudioWrite = 0;
    g_pendingAudioRead = 0;
    audio_cs_leave();
}

static BINK_NOINLINE void bink_audio_pending_pad(u32 targetBytes) {
    u32 availB, need, ch;
    int avail, needed;
    if (!g_pendingAudio || g_waveChannels <= 0) return;
    ch = (u32)g_waveChannels;
    audio_cs_enter();
    if (!g_pendingAudio || g_pendingAudioWrite < g_pendingAudioRead) {
        audio_cs_leave();
        return;
    }
    avail = g_pendingAudioWrite - g_pendingAudioRead;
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
    needed = g_pendingAudioWrite + (int)need;
    if (needed > g_pendingAudioCap) {
        int newCap = g_pendingAudioCap;
        s16* nb;
        while (newCap < needed) newCap *= 2;
        if (newCap < PENDING_AUDIO_MAX_SAMPLES) newCap = PENDING_AUDIO_MAX_SAMPLES;
        nb = (s16*)bink_malloc(newCap * g_waveChannels * sizeof(s16));
        if (!nb) {
            audio_cs_leave();
            return;
        }
        memcpy(nb, g_pendingAudio, g_pendingAudioWrite * g_waveChannels * sizeof(s16));
        bink_free(g_pendingAudio);
        g_pendingAudio = nb;
        g_pendingAudioCap = newCap;
    }
    memmove(g_pendingAudio + (g_pendingAudioRead + (int)need) * g_waveChannels,
            g_pendingAudio + g_pendingAudioRead * g_waveChannels,
            avail * g_waveChannels * (int)sizeof(s16));
    memset(g_pendingAudio + g_pendingAudioRead * g_waveChannels, 0,
           (int)need * g_waveChannels * (int)sizeof(s16));
    g_pendingAudioWrite += (int)need;
    audio_cs_leave();
}

static volatile LONG g_audioSvcBusy = 0;

static BINK_NOINLINE void bink_audio_service_body(HBINK bink) {
    BINKDEV* dev;
    u32* u;
    u32 pending, now;
    s32 serviced;

    if (!bink) return;
    u = (u32*)bink;
    dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
    pending = 0;
    if (g_pendingAudio && g_waveChannels > 0) {
        audio_cs_enter();
        if (g_pendingAudioWrite > g_pendingAudioRead)
            pending = (u32)((g_pendingAudioWrite - g_pendingAudioRead)
                            * g_waveChannels * (int)sizeof(s16));
        audio_cs_leave();
    }
    if (((s32*)bink)[492 / 4] == -1) return;
    if (!dev->service) return;
    if (g_dsDev) {
        audio_cs_enter();
        serviced = dev->service(dev);
        audio_cs_leave();
    } else {
        serviced = dev->service(dev);
    }
    if (!serviced) return;

    if (pending <= dev->blockBytes) {
        if ((u32)bink->FrameNum <= u[220]) return;
        if (pending == 0) return;
    }
    if (!dev->rsvd024) return;
    dev->rsvd024 = 0;
    if ((u32)bink->FrameNum <= 1) return;
    if ((u32)bink->FrameNum > u[220]) return;
    now = (u32)RADTimerRead();
    if (now <= u[222]) return;
    u[219] += 1;
    bink_audio_pending_pad(u[221]);
    bink->playSyncTime = 0;
    u[222] = now + 750;
}

static BINK_NOINLINE void bink_audio_service(HBINK bink) {
    if (!bink) return;
    if (InterlockedCompareExchange(&g_audioSvcBusy, 1, 0) != 0) return;
    bink_audio_service_body(bink);
    InterlockedExchange(&g_audioSvcBusy, 0);
}

// ============================================================================
// Background IO/audio thread
//
// orig sub_10008F90 (:15049) loop, spawned by sub_1000B440 (:17002) and
// reaped by sub_1000B4C0 (:17036); BinkOpen gates the spawn at
// hexrays :14654-14666 and BinkClose does the +596 stop/ack handshake at
// :16001-16008.
// ============================================================================

typedef void (BINKAPI* BINKBGENTRY)(u32 bink, u32 arg);

typedef struct {
    BINKBGENTRY entry;
    u32 param;
    u32 arg3;
    HANDLE thread;
    DWORD tid;
} BINKTPOOL;   // orig radmalloc(20) package

static void BINKAPI bink_bg_loop(u32 binkU, u32 arg) {
    BINKSTRUCT* bink = (BINKSTRUCT*)(uintptr_t)binkU;
    u32* u = (u32*)bink;
    u32 nextAudio = 0;
    (void)arg;
    if (u[149] != 1) {                  // stop already latched before we ran
        u[149] = 2;
        return;
    }
    do {
        // +32 merged flags (orig reads the OR of open+header flags): a
        // NOTHREADEDIO or preloaded file has no ring to feed, so idle.
        if (((((u32*)bink)[8] | bink->OpenFlags) & 0x8000000u) || u[66]) {
            if (bink->io.filePos > 0x01000000u) { BINK_LOG("  [bg] idle gate (no prefetch)\n"); BINK_FFLUSH(); }
            Sleep(10);
        } else {
            bink->io.prefetch(&bink->io);
            // orig :15066 — back off once the ring is over half claimed:
            // 100 * (unread + 1) / (available + 1) > 50 (u[86] / u[85]
            // are io->unread / io->available through the +0x110 embed).
            if (100u * (u[86] + 1u) / (u[85] + 1u) > 0x32u)
                Sleep(5);
        }
        {
            u32 now = (u32)RADTimerRead();
            if (now > nextAudio) {       // 10ms audio service (orig sub_10008BB0)
                nextAudio = now + 10;
                if (((s32*)bink)[492/4] != -1) {
                    BINK_LOG("  [bg] audio in filePos=%u\n", bink->io.filePos); BINK_FFLUSH();
                    bink_audio_service((HBINK)bink);
                    bink_audio_pending_flush();
                    BINK_LOG("  [bg] audio out\n"); BINK_FFLUSH();
                }
            }
        }
    } while (u[149] == 1);
    if (bink->io.filePos > 0x01000000u) { BINK_LOG("  [bg] loop exit u149=%u\n", u[149]); BINK_FFLUSH(); }
    u[149] = 2;                          // ack for BinkClose (:15078)
}

static DWORD WINAPI bink_bg_start(LPVOID pkg) {
    BINKTPOOL* t = (BINKTPOOL*)pkg;
    if (t->entry) t->entry(t->param, t->arg3);
    return 0;
}

// orig sub_1000B440: package {entry, param, arg3, thread, tid}
static BINK_NOINLINE void* bink_thread_spawn(BINKBGENTRY entry, u32 param, u32 arg3) {
    BINKTPOOL* t = (BINKTPOOL*)bink_malloc(sizeof(BINKTPOOL));
    if (!t) return NULL;
    t->entry = entry;
    t->param = param;
    t->arg3 = arg3;
    t->tid = 0;
    t->thread = CreateThread(NULL, 0, bink_bg_start, t, 0, &t->tid);
    if (!t->thread) {
        bink_free(t);
        return NULL;
    }
    return t;
}

// orig sub_1000B4C0: CloseHandle + free (the +596 spin is the wait)
static void bink_thread_free(void* pkg) {
    BINKTPOOL* t = (BINKTPOOL*)pkg;
    if (t) {
        if (t->thread) CloseHandle(t->thread);
        bink_free(t);
    }
}

// ============================================================================
// waveOut sound device driver
//
// Mirrors orig 1002B3F0 (DEVOPEN) and its eight vtable slots at
// 1002B660/1002B6E0/1002B710/1002B7C0/1002B890/1002B9A0/1002B8C0/1002BA20.
// orig writes the vtable and its config into the handle at +0x2A8 (HDUMP
// slots 170..196), so BinkSetVolume/Pan/Pause/SetSoundOnOff reach the device
// through that block instead of calling winmm directly.
//
// The decoder stays eager (BinkDoFrame -> pending ring -> BinkCopyToBuffer),
// so no block is ever "being filled" and curBlock keeps orig's idle -1; the
// three mixer slots therefore answer exactly what orig answers when idle.
// ============================================================================

// orig 1002B810 — recompute the waveOut L/R pair from dev+0x3C (volume) and
// dev+0x40 (pan) and hand it to waveOutSetVolume. Pan 0 is right-only and
// 0x10000 is left-only: below 0x7FFF the left side is scaled down, above it
// the right side is.
static void wo_apply_volume(BINKDEV* dev) {
    u32 vol, pan, left, right;
    if (!g_waveOut) return;                      // orig 1002B86D tests dev+0x60
    vol = dev->volume;
    pan = dev->pan;
    if ((s32)pan <= 0x7FFF) {                    // orig 1002B823 jg (signed)
        right = vol;
        left  = bink_mult64anddiv(vol, pan, 0x7FFF);
    } else {
        left  = vol;
        right = bink_mult64anddiv(vol, 0x10000 - pan, 0x8001);
    }
    waveOutSetVolume(g_waveOut, (left << 16) | (right & 0xFFFF));
}

// orig 1002B660 — the device service.
//
// 1002B664/1002B66B bail when paused or not open.
// 1002B672..1002B6AC is the rsvd024 latch: it is gated on the whole header
// array, not on blockCount alone — 1002B685..1002B693 walks hdrs[0..15] and
// jumps to the round-robin at the first header whose WHDR_DONE bit is clear,
// so the latch only fires once every header has been played out.  Only then
// does it set rsvd024, clear blockCount/blockBytesDone and park lastBlock and
// curBlock at -1.
// 1002B6AF..1002B6D2 round-robins from lastBlock+1 and answers 0 when that one
// header is not yet WHDR_DONE, 1 once it is (with curBlock pointing at it).
// The caller (sub_10008BB0 at 10008BEC) drops out on 0, so a 0 here also skips
// the recovery gate entirely.  Our eager feed refills outside this slot, so the
// availability answer is "any header the driver no longer owns", which is the
// same predicate once a header has been through the queue.
static BINK_NOINLINE s32 __stdcall wo_service(BINKDEV* dev) {
    int i;
    if (!dev || dev->paused || !dev->open || !g_waveOut) return 0;
    if (dev->blockCount) {
        for (i = 0; i < BINK_AUDIO_BUFFERS; i++) {
            if (!(g_waveHdr[i].dwFlags & WHDR_DONE)) goto roundrobin;
        }
        dev->rsvd024 = 1;
        dev->blockCount = 0;
        dev->blockBytesDone = 0;
        dev->lastBlock = (u32)-1;
        dev->curBlock  = (u32)-1;
    }
roundrobin:
    for (i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        if (!(g_waveHdr[i].dwFlags & WHDR_INQUEUE))
            return 1;
    }
    return 0;
}

// orig 1002B6E0 — hand back the block currently being filled. The eager path
// fills and queues in one step, so there is never one; curBlock stays -1 and
// this is orig's own idle answer.
static s32 __stdcall wo_getPos(BINKDEV* dev, void** pos, s32* size) {
    if (dev->curBlock == (u32)-1) return 0;
    if (pos)  *pos  = (void*)(uintptr_t)(dev->sampleBuf + dev->curBlock * dev->blockSize);
    if (size) *size = (s32)dev->blockSize;
    return 1;
}

// orig 1002B710 — close out `bytes` samples of the current block. With no
// block open this is orig's own "nothing to commit" answer; when one is open
// the samples were already handed to waveOut by bink_audio_output_write.
static s32 __stdcall wo_commit(BINKDEV* dev, s32 bytes) {
    (void)bytes;
    return (dev->curBlock == (u32)-1) ? 0 : 1;
}

// orig 1002B7C0 — BinkSetVolume lands here. The API value arrives in
// 0..0x10000 and orig stores (v+1)*32767/65536 so dev+0x3C stays 0..0x7FFF.
static s32 __stdcall wo_setVolume(BINKDEV* dev, u32 volume) {
    u32 v = volume;
    if (v >= 0x10000) v = 0xFFFF;                // orig 1002B7CE
    v += 1;                                      // orig 1002B7D4
    dev->volume = bink_mult64anddiv(v, 0x7FFF, 0x10000);
    wo_apply_volume(dev);
    return 1;
}

// orig 1002B890 — pan is stored raw, clamped to 0..0x10000.
static s32 __stdcall wo_setPan(BINKDEV* dev, u32 pan) {
    if (pan > 0x10000) pan = 0x10000;
    dev->pan = pan;
    wo_apply_volume(dev);
    return 1;
}

// orig 1002B9A0 — pause/restart the device and mirror it in dev+0x48.
static s32 __stdcall wo_setPause(BINKDEV* dev, s32 pause) {
    if (pause) {
        if (g_waveOut) waveOutPause(g_waveOut);
        dev->paused = 1;
    } else {
        if (g_waveOut) waveOutRestart(g_waveOut);
        dev->paused = 0;
    }
    return (s32)dev->paused;
}

// orig 1002B8C0 — mode 1 reopens a closed device (1002B4A0), mode 0 tears the
// device down (1002B920) keeping the config, anything else queries dev+0x28.
static s32 __stdcall wo_setOnOff(BINKDEV* dev, s32 mode) {
    if (mode == 1) {
        if (!dev->open) {
            bink_audio_output_init((int)dev->freq, (int)dev->channels);
            if (g_waveOut) {
                dev->hwave = (u32)(uintptr_t)g_waveOut;
                dev->open = 1;
                wo_apply_volume(dev);
            }
        }
    } else if (mode == 0) {
        if (dev->open) {
            bink_audio_output_close();
            dev->hwave = 0;
            dev->open = 0;
        }
    }
    g_soundOnOff = dev->open ? 1 : 0;
    return (s32)dev->open;
}

// orig 1002BA20 -> 1002B920: reset, unprepare, close and free the device.
static s32 __stdcall wo_close(BINKDEV* dev) {
    bink_audio_output_close();
    dev->open = 0;
    dev->hwave = 0;
    dev->hdrs = 0;
    dev->sampleBuf = 0;
    g_woDev = NULL;
    return 0;
}

// orig 1002B3F0 — DEVOPEN: fill the vtable and config, then open the device.
// `fileFlags` is the handle's OpenFlags (+0x20); the waveOut driver ignores it
// (the DirectSound one uses it in 1002AB00).
static s32 __stdcall bink_devopen_waveout(void* devv, u32 freq, u32 bits,
                                          u32 channels, u32 fileFlags, void* bink) {
    BINKDEV* dev = (BINKDEV*)devv;
    u32 bps;

    (void)fileFlags; (void)bink;
    memset(dev, 0, sizeof(BINKDEV));             // orig 1002B3FC rep stos 2Fh
    g_dsDev = NULL;   // switching back to waveOut re-arms the winmm flush path
    g_woDev = dev;

    dev->service   = wo_service;
    dev->getPos    = wo_getPos;
    dev->commit    = wo_commit;
    dev->setVolume = wo_setVolume;
    dev->setPan    = wo_setPan;
    dev->setPause  = wo_setPause;
    dev->setOnOff  = wo_setOnOff;
    dev->close     = wo_close;

    dev->freq     = freq;
    dev->bits     = bits;
    dev->channels = channels;
    dev->volume   = 0x7FFF;                      // orig 1002B421
    dev->pan      = 0x7FFF;                      // orig 1002B424

    // Mixer block geometry: one sixteenth of a second of output for a block
    // (1002B4AA..1002B4DE), eight of those for the write threshold
    // (1002B4F0..1002B4F6); both rounded up to 32 bytes. 8-bit output doubles
    // the payload (1002B479).
    bps = freq * bits * channels / 8u;
    dev->blockSize = (bps / 16u + 31u) & ~(u32)31;
    dev->threshold = (bps / 2u  + 31u) & ~(u32)31;
    dev->blockBytes = (bits != 16u) ? dev->blockSize * 2u : dev->blockSize;
    dev->curBlock       = (u32)-1;               // orig 1002B502 / 1002B4FF
    dev->lastBlock      = (u32)-1;
    dev->blockBytesDone = 0;
    dev->blockCount     = 0;

    // orig flags dev+0x28 = 1 before running the open and still reports
    // failure if it fails (1002B42A then 1002B472); keep that order.
    dev->open = 1;
    bink_audio_output_init((int)freq, (int)channels);
    if (!g_waveOut) {
        // The DEVOPEN failed: `dev` points into the caller's handle and may
        // be freed immediately. Never let the process-wide audio pointer
        // outlive this call.
        g_woDev = NULL;
        return 0;
    }

    dev->hwave    = (u32)(uintptr_t)g_waveOut;   // orig 1002B60
    dev->hdrs     = (u32)(uintptr_t)g_waveHdr;   // orig 1002B64
    dev->sampleBuf= (u32)(uintptr_t)g_waveData[0]; // orig 1002B68
    g_soundOnOff  = 1;
    return 1;
}

// ============================================================================
// DirectSound sound device driver
//
// Mirrors orig 1002AB00 (DEVOPEN) and its eight vtable slots at
// 1002AEC0 (service) / 1002B180 (getPos) / 1002B1D0 (commit) /
// 1002B250 (setVolume) / 1002B280 (setPan) / 1002B340 (setPause) /
// 1002B2B0 (setOnOff) / 1002B3B0 (close), plus the helpers
// 1002AD40 (apply vol/pan/freq) / 1002AE10 (prefill silence) /
// 1002B0A0 (Lock a chunk) / 1002B0F0 (Unlock) / 1002B110 (Play) /
// 1002B150 (play chunk index) / 1002B390 (Stop).
//
// Like the waveOut driver, the 0xBC handle block at +0x2A8 carries a DIFFERENT
// field layout than the BINKDEV waveOut view: BINKDEV_DS below is the orig DS
// dword-for-dword map (the ctx the helpers take is the embedded block starting
// at +0x3C, orig passes dev+0x3C around as a _DWORD*). BINKDEV's own header
// layout is left untouched; both drivers share the same 0xBC bytes.
//
// The eager decode path (BinkDoFrame -> pending ring -> BinkCopyToBuffer)
// stays in charge of PCM production; the ring is drained into the secondary
// buffer through the service/getPos/commit slots with the same non-blocking
// contract bink_audio_output_write uses (1 = everything taken, 0 = defer).
// ============================================================================

typedef struct BINKDEV_DS {
    s32 (__stdcall *service)(struct BINKDEV*);          // +0x00  1002AEC0
    s32 (__stdcall *getPos)(struct BINKDEV*, void**, s32*); // +0x04  1002B180
    s32 (__stdcall *commit)(struct BINKDEV*, s32);      // +0x08  1002B1D0
    s32 (__stdcall *setVolume)(struct BINKDEV*, u32);   // +0x0C  1002B250
    s32 (__stdcall *setPan)(struct BINKDEV*, u32);      // +0x10  1002B280
    s32 (__stdcall *setPause)(struct BINKDEV*, s32);    // +0x14  1002B340
    s32 (__stdcall *setOnOff)(struct BINKDEV*, s32);    // +0x18  1002B2B0
    s32 (__stdcall *close)(struct BINKDEV*);            // +0x1C  1002B3B0
    u32 frames;         // +0x20  dword8   chunk in frames (x2 for 8-bit)
    u32 silenceMark;    // +0x24  dword9   "silence was written" marker (EC0)
    u32 open;           // +0x28  dword10  device-on flag (B2B0)
    u32 prestartMs;     // +0x2C  dword11  1000*(3*chunk)/avgBytes
    u32 freq;           // +0x30  dword12
    u32 bits;           // +0x34  dword13
    u32 channels;       // +0x38  dword14
    // ---- ctx block: orig hands &dsb to every helper as dev+0x3C ----
    IDirectSoundBuffer* dsb;    // +0x3C  dword15 / ctx[0]
    u32 bufferBytes;            // +0x40  dword16 / ctx[1]  4*chunk
    u32 numChunks;              // +0x44  dword17 / ctx[2]  4
    u32 chunk;                  // +0x48  dword18 / ctx[3]  chunk bytes
    u32 freq2;                  // +0x4C  dword19 / ctx[4]
    u32 bits2;                  // +0x50  dword20 / ctx[5]
    u32 channels2;              // +0x54  dword21 / ctx[6]
    u32 volume;                 // +0x58  dword22 / ctx[7]
    u32 pan;                    // +0x5C  dword23 / ctx[8]
    u32 prestartChunks;         // +0x60  dword24 / ctx[9]
    u32 started;                // +0x64  dword25 / ctx[10]
    u32 playChunk;              // +0x68  dword26 / ctx[11]  last seen play chunk
    s32 lockChunk;              // +0x6C  dword27 / ctx[12]  chunk being filled
    u32 paused;                 // +0x70  dword28 / ctx[13]  Stop/play gate
    u32 lockSize;               // +0x74  dword29 / ctx[14]  Lock bytes out
    void* lockPtr;              // +0x78  dword30 / ctx[15]  Lock ptr1 out
    u32 lockSize2;              // +0x7C  dword31 / ctx[16]  Lock bytes2 out
    void* lockPtr2;             // +0x80  dword32 / ctx[17]  Lock ptr2 out
    u8  _pad[0x38];             // +0x84 .. +0xBC
} BINKDEV_DS;

static_assert(sizeof(BINKDEV_DS) == 0xBC, "BINKDEV_DS must stay 188 bytes (handle +0x2A8..+0x364)");

// orig globals (1.0q .data/.bss):
//   1003E81C = LPDIRECTSOUND (init -1)         -> g_ds
//   1004F1B4 = cached HWND (A890)              -> g_dsHwnd
//   1004F1B8 = auto-mode flag (1 = we create)  -> g_dsAutoMode
//   1004F1BC = busy flag (read by A940, NEVER written anywhere in orig)
//   1004F1C0 = HMODULE dsound.dll              -> g_dsoundLib
//   1004F1C4 = DirectSoundCreate fn            -> g_dsCreateFn
//   1004F1C8 = SetCooperativeLevel succeeded   -> g_dsCoopOk
//   1004F1CC = shared primary buffer           -> g_dsPrimary
//   1004F1D0 = (GetCaps().dwFlags>>5)&1 = SECONDARYSTEREO -> g_dsSecondaryStereo
//   1004F1D4 = refcount                        -> g_dsRefCount
static BINK_NOINLINE HWND bink_ds_find_hwnd(void);
static BINK_NOINLINE int bink_ds_uninit(void);
static IDirectSound* g_ds = (IDirectSound*)(INT_PTR)-1;
static HWND g_dsHwnd = NULL;
static int g_dsAutoMode = 0;
static int g_dsBusy = 0;
static HMODULE g_dsoundLib = NULL;
static HRESULT (WINAPI* g_dsCreateFn)(LPCGUID, LPDIRECTSOUND*, LPUNKNOWN) = NULL;
static int g_dsCoopOk = 0;
static IDirectSoundBuffer* g_dsPrimary = NULL;
static int g_dsSecondaryStereo = 0;
static int g_dsRefCount = 0;

// DSERR_BUFFERLOST == MAKE_DSHRESULT(150) == 0x88780096 == orig's -2005401450
static_assert((int)DSERR_BUFFERLOST == -2005401450,
              "DSERR_BUFFERLOST must match the orig -2005401450 constant");

// DSCAPS is 24 dwords == 96 bytes in the era DX7 (1999) and DX8 (2000)
// headers as well as the modern SDK — orig passes this compile-time
// sizeof to IDirectSound7::GetCaps (dwSize = 96).
static_assert(sizeof(DSCAPS) == 96, "DSCAPS must stay the 96-byte DX7 layout");

// orig .data @0x1003E820, s16[128]: index 0 = -10000 (min), 127 = 0 (max).
// Volume indexes T[127*vol/0x7FFF]; pan uses T[2i] (left) / -T[254-2i] (right).
static const s16 kDsVolPanTable[128] = {
    -10000,-4208,-3606,-3253,-3003,-2810,-2651,-2517,-2401,-2299,-2208,-2125,
    -2049,-1980,-1915,-1855,-1799,-1747,-1697,-1650,-1606,-1563,-1523,-1484,
    -1447,-1412,-1378,-1345,-1313,-1283,-1253,-1225,-1197,-1171,-1145,-1119,
    -1095,-1071,-1048,-1025,-1003,-982,-961,-941,-921,-901,-882,-863,-845,
    -827,-810,-792,-776,-759,-743,-727,-711,-696,-681,-666,-651,-637,-623,
    -609,-595,-582,-569,-555,-543,-530,-517,-505,-493,-481,-469,-457,-446,
    -435,-423,-412,-401,-391,-380,-369,-359,-349,-339,-329,-319,-309,-299,
    -290,-280,-271,-261,-252,-243,-234,-225,-216,-208,-199,-190,-182,-174,
    -165,-157,-149,-141,-133,-125,-117,-109,-101,-94,-86,-79,-71,-64,-57,
    -49,-42,-35,-28,-21,-14,-7,0
};

// orig 1002AD40 — push the stored volume/pan/frequency into the secondary
// buffer. The pan conversion dead-zones |v3| < 25 to 0 but always issues all
// three calls (SetFrequency +68, SetPan +64, SetVolume +60 — verified against
// the SDK IDirectSoundBuffer vtable, which matches orig's raw offsets).
static s32 ds_apply_settings(BINKDEV_DS* dev) {
    s32 panv, vol, idx, v3;
    if (!dev->dsb) return 0;
    vol = (s32)dev->volume;
    if (vol > 0x7FFF) vol = 0x7FFF;
    panv = (s32)dev->pan;
    if (panv <= 0x10000) {
        idx = (127 * panv + 0x8000) / 0x10000;
        if (idx <= 64) {
            if (idx >= 64) v3 = 0;                       // center
            else           v3 = kDsVolPanTable[2 * idx]; // left
        } else {
            v3 = -kDsVolPanTable[254 - 2 * idx];         // right
        }
    } else {
        v3 = -kDsVolPanTable[0];                         // hard right
    }
    if (v3 > -25 && v3 < 25) v3 = 0;
    IDirectSoundBuffer_SetFrequency(dev->dsb, dev->freq2);
    IDirectSoundBuffer_SetPan(dev->dsb, v3);
    // orig AD40 ret 4 = SetVolume's HRESULT (AE02); B250/B280 hand it back.
    return IDirectSoundBuffer_SetVolume(dev->dsb,
                                        kDsVolPanTable[127 * vol / 0x7FFF]);
}

// orig 1002AE10 — Lock the WHOLE secondary buffer and fill it with digital
// silence (0x80 for 8-bit, 0x00 for 16-bit), retrying lost buffers through
// Restore. Used at open and from B2B0's off path.
static int ds_prefill_silence(BINKDEV_DS* dev) {
    HRESULT hr;
    void* p1; DWORD s1;
    void* p2; DWORD s2;
    for (;;) {
        hr = IDirectSoundBuffer_Lock(dev->dsb, 0, dev->bufferBytes,
                                     &p1, &s1, &p2, &s2, 0);
        if (hr != DSERR_BUFFERLOST) break;
        Sleep(10);
        IDirectSoundBuffer_Restore(dev->dsb);
    }
    if (hr == 0 && s1 == dev->bufferBytes) {
        u8 silence = (dev->bits2 != 16) ? 0x80 : 0;
        memset(p1, silence, s1);
        IDirectSoundBuffer_Unlock(dev->dsb, p1, s1, p2, s2);
    }
    return (int)hr;
}

// orig 1002B0A0 — Lock one chunk; the ptr/size land in the ctx fields the
// getPos slot hands back (ctx[15]/ctx[14], wrap pair ctx[17]/ctx[16]).
static int ds_lock_chunk(BINKDEV_DS* dev, s32 chunkIdx) {
    HRESULT hr;
    for (;;) {
        hr = IDirectSoundBuffer_Lock(dev->dsb, (DWORD)(chunkIdx * (s32)dev->chunk),
                                     dev->chunk, &dev->lockPtr, &dev->lockSize,
                                     &dev->lockPtr2, &dev->lockSize2, 0);
        if (hr != DSERR_BUFFERLOST) break;
        Sleep(10);
        IDirectSoundBuffer_Restore(dev->dsb);
    }
    return (int)hr;
}

// orig 1002B0F0
static BINK_NOINLINE int ds_unlock(BINKDEV_DS* dev) {
    return IDirectSoundBuffer_Unlock(dev->dsb, dev->lockPtr, dev->lockSize,
                                     dev->lockPtr2, dev->lockSize2);
}

// orig 1002B110 — Play(dsb, 0, 0, DSBPLAY_LOOPING) via vtable+48, then
// clear the ctx paused flag (ctx[13] = dev+0x70).
static int ds_play(BINKDEV_DS* dev) {
    HRESULT hr;
    for (;;) {
        hr = IDirectSoundBuffer_Play(dev->dsb, 0, 0, DSBPLAY_LOOPING);
        if (hr != DSERR_BUFFERLOST) break;
        Sleep(10);
        IDirectSoundBuffer_Restore(dev->dsb);
    }
    dev->paused = 0;
    return (int)hr;
}

// orig 1002B150 — current play cursor as a chunk index, -1 when GetPosition
// fails. (vtable+16 = GetCurrentPosition.)
static s32 ds_play_chunk(BINKDEV_DS* dev) {
    DWORD pos = 0, write = 0;
    if (IDirectSoundBuffer_GetCurrentPosition(dev->dsb, &pos, &write) >= 0)
        return (s32)(pos / dev->chunk);
    return -1;
}

// orig 1002B390 — Stop via vtable+72, set the ctx paused flag.
static BINK_NOINLINE void ds_stop(BINKDEV_DS* dev) {
    IDirectSoundBuffer_Stop(dev->dsb);
    dev->paused = 1;
}

// Silence byte for the ctx's bit depth (orig EC0/B1D0/AE10: a2[20]/ctx[5]).
static BINK_NOINLINE u8 ds_silence_byte(const BINKDEV_DS* dev) {
    return (dev->bits2 != 16) ? 0x80 : 0;
}

// orig 1002AEC0 — the device service. Drives the pre-start prebuffering
// (assign chunk i to fill until 4 are primed, then Play), and afterwards
// silence-refills every chunk the play cursor has consumed. Reproduced
// verbatim, including the v5-v12+3 / v5-v12-1 wrap delta and the dword9
// "silence written" marker.
static s32 __stdcall ds_service(BINKDEV* devv) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    s32 v5;
    if (dev->paused && !dev->open)
        return 0;
    if (!dev->started) {
        if (dev->lockChunk == -1) {
            u32 v4 = dev->prestartChunks;
            if (v4 >= dev->numChunks) {
                dev->started = 1;
                ds_play(dev);
                dev->lockChunk = -1;
                dev->playChunk = (u32)ds_play_chunk(dev);
                return 0;
            }
            dev->lockChunk = (s32)v4;
            dev->prestartChunks = v4 + 1;
            return 1;
        }
        return 1;
    }
    v5 = ds_play_chunk(dev);
    if (dev->lockChunk == -1) {
        s32 v12 = (s32)dev->playChunk;
        s32 v13;
        if (v12 == v5)
            return 0;
        if (v12 >= v5) v13 = v5 - v12 + 3;
        else           v13 = v5 - v12 - 1;
        if (v13) {
            dev->silenceMark = 1;
            do {
                ds_lock_chunk(dev, (s32)dev->playChunk);
                if (dev->lockPtr)
                    memset(dev->lockPtr, ds_silence_byte(dev), dev->lockSize);
                ds_unlock(dev);
                dev->lockPtr = NULL;
                if ((s32)dev->playChunk >= 3) dev->playChunk = 0;
                else                          dev->playChunk++;
            } while (--v13);
        }
        dev->lockChunk = v5 ? v5 - 1 : 3;
        dev->playChunk = (u32)v5;
        return 1;
    }
    if (v5 == (s32)dev->playChunk)
        return 1;
    do {
        dev->silenceMark = 1;                       // orig AF63 dword9, every iter
        ds_lock_chunk(dev, dev->lockChunk);
        if (dev->lockPtr)
            memset(dev->lockPtr, ds_silence_byte(dev), dev->lockSize);
        ds_unlock(dev);
        dev->lockPtr = NULL;
        if (dev->lockChunk >= 3) dev->lockChunk = 0;
        else                     dev->lockChunk++;
        dev->playChunk++;
        if (dev->playChunk >= 4) dev->playChunk = 0;
    } while ((u32)v5 != dev->playChunk);
    return 1;
}

// orig 1002B180 — lock the chunk the service assigned and hand back its
// ptr/size. Refuses when no chunk is assigned or one is already locked.
static s32 __stdcall ds_getPos(BINKDEV* devv, void** pos, s32* size) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    if (dev->lockChunk == -1 || dev->lockPtr != NULL)
        return 0;
    ds_lock_chunk(dev, dev->lockChunk);
    if (pos)  *pos  = dev->lockPtr;
    if (size) *size = (s32)dev->lockSize;
    return 1;
}

// orig 1002B1D0 — silence-fill whatever the caller did not use, Unlock and
// release the chunk back to the service.
static s32 __stdcall ds_commit(BINKDEV* devv, s32 bytes) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    if (dev->lockChunk == -1) return 0;
    if (!dev->lockPtr) return 0;
    memset((u8*)dev->lockPtr + bytes, ds_silence_byte(dev),
           dev->lockSize - (u32)bytes);
    ds_unlock(dev);
    dev->lockChunk = -1;
    dev->lockPtr = NULL;
    return 1;
}

// orig 1002B250
static s32 __stdcall ds_setVolume(BINKDEV* devv, u32 volume) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    s32 v = (s32)volume;
    if (v > 0x7FFF) v = 0x7FFF;                // orig B250: signed cmp 7FFF jle
    dev->volume = (u32)v;
    return ds_apply_settings(dev);             // orig ret = AD40 = SetVolume hr
}

// orig 1002B280
static s32 __stdcall ds_setPan(BINKDEV* devv, u32 pan) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    s32 v = (s32)pan;
    if (v > 0x10000) v = 0x10000;              // orig B280: signed cmp 10000 jle
    dev->pan = (u32)v;
    return ds_apply_settings(dev);             // orig ret = AD40 = SetVolume hr
}

// orig 1002B340 — pause stops the buffer (ctx[13]=1); unpause restarts it
// only when playback had already started, and clears dev+0x70.
static s32 __stdcall ds_setPause(BINKDEV* devv, s32 pause) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    if (pause) {
        ds_stop(dev);
        return (s32)dev->paused;
    }
    if (dev->started)
        ds_play(dev);
    dev->paused = 0;
    return (s32)dev->paused;
}

// orig 1002B2B0 — mode 1 rewinds the fill state back to "priming", mode 0
// stops the buffer, rewinds it to 0 and re-silence-fills it (off = mute for
// orig's DS driver; the port's global g_soundOnOff mute is NOT touched here,
// exactly like orig, which has no such flag in the DS path).
static BINK_NOINLINE s32 __stdcall ds_setOnOff(BINKDEV* devv, s32 mode) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    if (mode == 1) {
        if (!dev->open) {
            dev->playChunk = (u32)-1;
            dev->lockChunk = -1;
            dev->prestartChunks = 0;
            dev->started = 0;
            dev->open = 1;
        }
        return (s32)dev->open;
    }
    if (mode)
        return (s32)dev->open;
    if (dev->open == 1) {
        IDirectSoundBuffer_Stop(dev->dsb);              // vtable+72
        IDirectSoundBuffer_SetCurrentPosition(dev->dsb, 0); // vtable+52
        ds_prefill_silence(dev);
        dev->open = 0;
    }
    return (s32)dev->open;
}

// orig 1002B3B0 — Stop + Release the secondary buffer, drop the AA10 ref.
// The last two steps are port additions: clear the drain-branch pointer and
// rewind the pending ring that replaces orig's in-driver mixer ring.
static s32 __stdcall ds_close(BINKDEV* devv) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    if (dev->dsb) {
        ds_stop(dev);
        IDirectSoundBuffer_Release(dev->dsb);
        dev->dsb = NULL;
        bink_ds_uninit();               // orig: return AAD0()
    }
    if (g_dsDev == dev) g_dsDev = NULL;
    bink_audio_pending_reset();
    return 0;
}

// orig 1002AA10 — refcounted init. First ref in auto mode runs
// DirectSoundCreate(NULL,&g_ds,NULL), SetCooperativeLevel(A890(), DSSCL_PRIORITY)
// (success latched into g_dsCoopOk, consumed by the first DEVOPEN when it
// formats the primary buffer) and GetCaps (SECONDARYSTEREO widens the buffer
// to ~175ms instead of ~100ms).
static int bink_ds_init(void) {
    if (++g_dsRefCount == 1) {
        if (g_dsAutoMode) {
            if (!g_dsCreateFn) {
                g_dsRefCount = 0;
                return 0;
            }
            if (g_dsCreateFn(NULL, &g_ds, NULL) < 0) {
                --g_dsRefCount;
                return 0;
            }
            g_dsCoopOk =
                IDirectSound_SetCooperativeLevel(g_ds, bink_ds_find_hwnd(),
                                                 DSSCL_PRIORITY) >= 0;
        }
        {
            DSCAPS caps;
            memset(&caps, 0, sizeof(caps));
            caps.dwSize = 96;           // orig's 96 == sizeof(DSCAPS) in DX7/DX8/modern headers
            g_dsSecondaryStereo = 0;
            if (IDirectSound_GetCaps(g_ds, &caps) == 0)
                g_dsSecondaryStereo = (caps.dwFlags >> 5) & 1; // SECONDARYSTEREO
        }
    }
    return 1;
}

// orig 1002AAD0 — last ref releases the auto-created device.
static BINK_NOINLINE int bink_ds_uninit(void) {
    if (!--g_dsRefCount) {
        if (g_dsAutoMode) {
            if (g_ds && g_ds != (IDirectSound*)(INT_PTR)-1) {
                IDirectSound_Release(g_ds);
                g_ds = (IDirectSound*)(INT_PTR)-1;
            }
        }
    }
    return 0;
}

// orig 1002A890 — cached top-level-window hunt for SetCooperativeLevel:
// scan every top-level window, prefer the last one owned by this process
// whose HINSTANCE is the EXE and which is not a WS_CHILD; the first window
// is the fallback when nothing passes the filters; GetActiveWindow is
// the last resort when the desktop list is empty. The result is cached for
// the lifetime of the process, exactly like orig's [1004F1B4].
// GetDesktopWindow is NOT in orig: it is our last resort for sessions with
// no process-owned window at all (console/service/headless), where orig's
// SetCooperativeLevel(NULL) fails and the whole DS device silently degrades
// (g_dsCoopOk=0 -> no primary -> secondary Play -> DSERR_BUFFERLOST).
static BINK_NOINLINE HWND bink_ds_find_hwnd(void) {
    HWND h;
    DWORD pid;
    HINSTANCE hInst;
    if (g_dsHwnd) return g_dsHwnd;
    pid = GetCurrentProcessId();                    // orig A894 [10033034]
    hInst = GetModuleHandleA(NULL);                 // orig A8A0 [100330DC]
    h = GetTopWindow(NULL);                         // orig A8B3 [10033138]
    for (; h; h = GetWindow(h, GW_HWNDNEXT)) {      // orig A90D [10033134]
        DWORD wpid = 0;
        GetWindowThreadProcessId(h, &wpid);         // orig A8D3 [1003312C]
        if (wpid != pid) continue;                  // orig A8DD jne A90D
        if (GetWindowLongA(h, GWL_HINSTANCE) == (LONG)(intptr_t)hInst &&
            !(GetWindowLongA(h, GWL_STYLE) & WS_CHILD)) {
            g_dsHwnd = h;                           // orig A8F8 — last winner
        } else if (!g_dsHwnd) {
            g_dsHwnd = h;                           // orig A907 — first match
        }
    }
    if (!g_dsHwnd)
        g_dsHwnd = GetActiveWindow();               // orig A924 [10033128]
    if (!g_dsHwnd)
        g_dsHwnd = GetDesktopWindow();
    return g_dsHwnd;
}

// orig 1002AB00 — DEVOPEN: fill the DS layout, create the primary buffer
// once (coop-ok latch), size the ring secondary at 4 power-of-two chunks
// covering ~100ms (mono) or ~175ms (stereo-capable card), silence-fill it
// and install the eight slots.
static s32 __stdcall bink_ds_devopen(void* devv, u32 freq, u32 bits,
                                     u32 channels, u32 fileFlags, void* bink) {
    BINKDEV_DS* dev = (BINKDEV_DS*)devv;
    WAVEFORMATEX wfx;
    u16 bitsU16;
    u32 blockAlign, avgBytes, v9, chunk, bufferBytes;

    (void)fileFlags; (void)bink;
    memset(dev, 0, 0xBC);                           // orig 1002AB15
    if (!bink_ds_init())
        return 0;

    bitsU16 = (u16)bits;
    blockAlign = (u8)channels * (bitsU16 >> 3);
    avgBytes = freq * blockAlign;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;               // orig v17[0] = 1
    wfx.nChannels = (u8)channels;
    wfx.nSamplesPerSec = freq;
    wfx.nAvgBytesPerSec = avgBytes;
    wfx.nBlockAlign = (u16)blockAlign;
    wfx.wBitsPerSample = bitsU16;

    dev->bits     = bits;                           // dword13 +0x34
    dev->freq     = freq;                           // dword12 +0x30
    dev->channels = channels;                       // dword14 +0x38
    dev->freq2    = freq;                           // dword19 / ctx[4]
    dev->bits2    = bits;                           // dword20 / ctx[5]
    dev->channels2= channels;                       // dword21 / ctx[6]
    dev->silenceMark = 0;                           // dword9  +0x24

    if (g_dsCoopOk) {
        // Primary buffer (flags = DSBCAPS_PRIMARYBUFFER): SetFormat to the
        // track's PCM format and start it looping — done once globally.
        DSBUFFERDESC desc;
        memset(&desc, 0, sizeof(desc));
        desc.dwSize = 20; // header ending at lpwfxFormat (offset 16); field order is
                          // identical in DX7/DX8/modern dsound.h, so 20 = DSBUFFERDESC1 size
        desc.dwFlags = DSBCAPS_PRIMARYBUFFER;
        if (IDirectSound_CreateSoundBuffer(g_ds, &desc, &g_dsPrimary, NULL) == 0) {
            IDirectSoundBuffer_SetFormat(g_dsPrimary, &wfx);
            IDirectSoundBuffer_Play(g_dsPrimary, 0, 0, DSBPLAY_LOOPING);
        }
        g_dsCoopOk = 0;
    }

    v9 = avgBytes * (g_dsSecondaryStereo ? 175u : 100u) / 1000u;
    dev->numChunks = 4;                             // dword17 / ctx[2]
    chunk = 1;
    if (v9 > 1) {
        do { chunk *= 2; } while (chunk < v9);      // smallest pow2 >= v9
    }
    bufferBytes = 4 * chunk;                        // dword16 / ctx[1]
    dev->chunk = chunk;                             // dword18 / ctx[3]
    dev->bufferBytes = bufferBytes;
    dev->prestartMs = (u32)(1000ull * (3ull * chunk) / avgBytes); // dword11

    {
        DSBUFFERDESC desc;
        memset(&desc, 0, sizeof(desc));
        desc.dwSize = 20;  // same as orig: header up to lpwfxFormat (see primary above)
        // orig 1002AB00 (AC94): dwFlags = 0x000180E0 =
        // DSBCAPS_GLOBALFOCUS (0x8000) | DSBCAPS_GETCURRENTPOSITION2 (0x10000) |
        // DSBCAPS_CTRLVOLUME (0x80) | DSBCAPS_CTRLPAN (0x40) |
        // DSBCAPS_CTRLFREQUENCY (0x20) — no CTRLPOSITIONNOTIFY (0x100). The
        // CTRL* caps are exactly what make the SetVolume/SetPan/SetFrequency
        // calls in ds_apply_settings take effect, as in orig.
        desc.dwFlags = 0x000180E0;
        desc.dwBufferBytes = bufferBytes;
        desc.lpwfxFormat = &wfx;
        if (IDirectSound_CreateSoundBuffer(g_ds, &desc, &dev->dsb, NULL) < 0) {
            // orig returns 0 here and leaks the AA10 ref (no AAD0 on this
            // path) — reproduced faithfully.
            return 0;
        }
    }

    dev->frames = chunk;                            // dword8 +0x20
    if (bits == 8)
        dev->frames = 2 * chunk;                    // 8-bit: bytes == frames
    dev->volume = 0x7FFF;                           // dword22 / ctx[7]
    dev->pan    = 0x7FFF;                           // dword23 / ctx[8]
    ds_apply_settings(dev);
    ds_prefill_silence(dev);
    dev->playChunk = (u32)-1;                       // dword26 +0x68
    dev->lockChunk = -1;                            // dword27 +0x6C
    dev->prestartChunks = 0;                        // dword24 +0x60
    dev->started = 0;                               // dword25 +0x64
    dev->paused = 0;                                // dword28 +0x70
    dev->open = 1;                                  // dword10 +0x28

    dev->service   = ds_service;
    dev->getPos    = ds_getPos;
    dev->commit    = ds_commit;
    dev->setVolume = ds_setVolume;
    dev->setPan    = ds_setPan;
    dev->setPause  = ds_setPause;
    dev->setOnOff  = ds_setOnOff;
    dev->close     = ds_close;

    // Port additions: mark this device as the live DS endpoint for the
    // pending-ring drain branch, and seed the ring geometry globals that
    // bink_audio_output_init owns on the waveOut side (the ring needs
    // g_waveChannels for its frame stride).
    g_dsDev = dev;
    g_waveSampleRate = (int)freq;
    g_waveChannels = (int)channels;
    g_soundOnOff = 1;
    if (g_binkLog) { BINK_LOG("  DirectSound DEVOPEN OK: %uHz %ubit %uch chunk=%u\n",
        freq, bits, channels, chunk); BINK_FFLUSH(); }
    return 1;
}

// s16 ring sample -> unsigned 8-bit PCM (0x80 == silence).
static BINK_NOINLINE void ds_store_u8(u8* dst, const s16* src, int samples) {
    int i;
    for (i = 0; i < samples; i++)
        dst[i] = (u8)((src[i] >> 8) + 128);
}

// Shared pending-ring drain for the vtable-driven backends (DirectSound and
// Miles): fill the device's current writable chunk through service/getPos,
// convert 8-bit tracks, then commit. `channels` is the device's frame width
// and `outBytes` the output sample size. Same non-blocking contract as
// bink_audio_output_write: 1 = everything taken, 0 = defer the remainder.
// Called only under g_audioCS.
static BINK_NOINLINE int pending_drain_via(BINKDEV* dev, int channels,
                                           int outBytes) {
    const s16* src;
    int frameBytes, avail;
    if (channels <= 0 || outBytes <= 0) return 1;
    frameBytes = channels * outBytes;
    src = g_pendingAudio + g_pendingAudioRead * g_waveChannels;
    avail = g_pendingAudioWrite - g_pendingAudioRead;
    while (avail > 0) {
        void* p;
        s32 sz;
        int frames;
        if (!dev->service(dev)) break;      // paused / nothing consumed / start
        if (!dev->getPos(dev, &p, &sz)) break;
        if (!p || sz <= 0) break;           // getPos ok can still mean failed lock
        // Clamp in whole frames: a chunk smaller than one frame writes nothing
        // instead of splitting the frame across two commits.
        frames = avail;
        if ((unsigned __int64)(unsigned)frames * (unsigned)frameBytes >
            (unsigned)sz)
            frames = sz / frameBytes;
        if (frames <= 0) break;
        if (!g_soundOnOff)
            memset(p, outBytes == 1 ? 0x80 : 0, (size_t)frames * frameBytes);
        else if (outBytes == 1)
            ds_store_u8((u8*)p, src, frames * channels);
        else
            memcpy(p, src, (size_t)(frames * frameBytes));
        dev->commit(dev, frames * frameBytes);
        // The ring is interleaved s16, so a frame is g_waveChannels samples:
        // advancing by `frames` alone re-read every later chunk from half the
        // offset it belongs at, which repeats and skips audio whenever one
        // drain fills more than one chunk (frame 0's burst primes all four
        // prestart chunks in a single call).
        src += frames * g_waveChannels;
        g_pendingAudioRead += frames;
        avail -= frames;
    }
    return (avail <= 0);
}

// DirectSound entry point for the shared drain.
static BINK_NOINLINE int ds_pending_drain(void) {
    BINKDEV_DS* dev = g_dsDev;
    if (!dev || !dev->dsb) return 1;
    return pending_drain_via((BINKDEV*)dev, (int)dev->channels,
                             dev->bits2 == 8 ? 1 : 2);
}

// orig 1002A940 — the sound-system factory BinkSetSoundSystem calls. With
// param==0 it runs in auto mode: lazily LoadLibraryA("DSOUND.DLL") +
// GetProcAddress("DirectSoundCreate"), verify the whole device can come up
// through one AA10/AAD0 probe cycle, then hand back the DEVOPEN (1002AB00).
// A non-zero param is a caller-provided IDirectSound*. Any failure returns
// NULL so the caller can fall back (RA2 drops back to BinkOpenWaveOut).
static BINK_NOINLINE void* __stdcall bink_ds_factory(void* param) {
    IDirectSound* v1 = g_ds;
    if (g_ds == (IDirectSound*)(INT_PTR)-1) {
        v1 = (IDirectSound*)param;
    } else {
        if (g_ds == (IDirectSound*)param)
            goto have_ds;
        if (g_dsBusy)                // orig [1004F1BC] — never written, always 0
            return NULL;
        v1 = (IDirectSound*)param;
    }
    g_ds = v1;
have_ds:
    if (v1) {
        g_dsAutoMode = 0;
        g_dsoundLib = NULL;          // orig clears [1004F1C0] in non-auto mode
    } else {
        g_dsAutoMode = 1;
        if (!g_dsCreateFn) {
            HMODULE h = g_dsoundLib;
            if (!g_dsoundLib) {
                UINT prevMode = SetErrorMode(0x8000u);  // SEM_NOOPENFILEERRORBOX
                g_dsoundLib = LoadLibraryA("DSOUND.DLL");
                SetErrorMode(prevMode);
                h = g_dsoundLib;
            }
            if ((uintptr_t)h >= 0x20)
                g_dsCreateFn = (HRESULT (WINAPI*)(LPCGUID, LPDIRECTSOUND*, LPUNKNOWN))
                    GetProcAddress(h, "DirectSoundCreate");
            if (!g_dsCreateFn)
                return NULL;
        }
    }
    if (!bink_ds_init())
        return NULL;
    bink_ds_uninit();                // net refcount zero; DEVOPEN re-acquires
    return (void*)bink_ds_devopen;
}

// ============================================================================
// Miles Sound System driver — orig 10028F90 (BinkOpenMiles) / 10029200 (DEVOPEN)
// ============================================================================
//
// The loader resolves the MSS32.DLL stdcall entry points once and hands back
// the DEVOPEN, which runs one Miles sample over two halves of a single
// _AIL_mem_alloc_lock block. The core only drives the 8-slot vtable, so this
// view struct mirrors the orig 0x2F-dword (0xBC-byte) block: the slots at
// +0x00..+0x1C are typed exactly like BINKDEV, the payload below is Miles-only.

typedef struct {
    s32 (__stdcall *service)(struct BINKDEV*);              // +0x00 orig 10029340
    s32 (__stdcall *getPos)(struct BINKDEV*, void**, s32*); // +0x04 orig 100293A0
    s32 (__stdcall *commit)(struct BINKDEV*, s32);          // +0x08 orig 100293D0
    s32 (__stdcall *setVolume)(struct BINKDEV*, u32);       // +0x0C orig 10029410
    s32 (__stdcall *setPan)(struct BINKDEV*, u32);          // +0x10 orig 10029460
    s32 (__stdcall *setPause)(struct BINKDEV*, s32);        // +0x14 orig 100295D0
    s32 (__stdcall *setOnOff)(struct BINKDEV*, s32);        // +0x18 orig 10029570
    s32 (__stdcall *close)(struct BINKDEV*);                // +0x1C orig 10029610
    u32 blockBytes;      // +0x20 2*chunk for 8-bit, chunk otherwise
    u32 started;         // +0x24 1 once _AIL_sample_buffer_info reports data
    u32 open;            // +0x28 setOnOff sample-created flag
    u32 latencyMs;       // +0x2C _AIL_digital_latency (or the 64ms stub)
    u32 freq;            // +0x30 arg2
    u32 bits;            // +0x34 arg3
    u32 channels;        // +0x38 arg4
    void* lockPtr;       // +0x3C _AIL_mem_alloc_lock(2*chunk), half 0
    void* lockPtr2;      // +0x40 lockPtr + chunk, half 1
    void* sample;        // +0x44 _AIL_allocate_sample_handle
    s32 readyIdx;        // +0x48 _AIL_sample_buffer_ready (-1 = none queued)
    u32 chunk;           // +0x4C ALIGN16(_AIL_minimum_sample_buffer_size)
    void* bink;          // +0x50 arg6 (HBINK stashed as EOB userdata)
    u32 eofFlag;         // +0x54 1 = nothing committed yet / paused, 0 = feeding
    u32 volMss;          // +0x58 scaled volume, 0..127
    u32 panMss;          // +0x5C scaled pan, 0..127
    u8 tail[0x5C];       // +0x60..+0xBB orig never reads it (memset covers it)
} BINKDEV_MILES;
static_assert(sizeof(BINKDEV_MILES) == 0xBC, "Miles driver must stay the orig 0x2F-dword block");

// MSS32.DLL stdcall entry points — orig 10029006..100291D2 stores each
// GetProcAddress result straight into its [1004F154..1004F1B0] slot.
typedef struct {
    s32 (__stdcall* minBuf)(void*, u32, s32);                 // _AIL_minimum_sample_buffer_size@12 [1004F1B0]
    void* (__stdcall* allocSample)(void*);                    // _AIL_allocate_sample_handle@4       [1004F19C]
    void (__stdcall* initSample)(void*);                      // _AIL_init_sample@4                  [1004F174]
    void (__stdcall* stopSample)(void*);                      // _AIL_stop_sample@4                  [1004F180]
    void (__stdcall* resumeSample)(void*);                    // _AIL_resume_sample@4                [1004F198]
    void (__stdcall* setType)(void*, s32, s32);               // _AIL_set_sample_type@12             [1004F170]
    void (__stdcall* setRate)(void*, s32);                    // _AIL_set_sample_playback_rate@8     [1004F17C]
    void (__stdcall* setUserData)(void*, s32, s32);           // _AIL_set_sample_user_data@12        [1004F190]
    void (__stdcall* setVolSample)(void*, s32);               // _AIL_set_sample_volume@8            [1004F178]
    void (__stdcall* setPanSample)(void*, s32);               // _AIL_set_sample_pan@8               [1004F1A4]
    void (__stdcall* serve)(void);                            // _AIL_serve@0                        [1004F18C]
    s32 (__stdcall* bufReady)(void*);                         // _AIL_sample_buffer_ready@4          [1004F168]
    s32 (__stdcall* loadBuf)(void*, s32, void*, u32);         // _AIL_load_sample_buffer@16          [1004F16C]
    void (__stdcall* endSample)(void*);                       // _AIL_end_sample@4                   [1004F1A0]
    void (__stdcall* releaseSample)(void*);                   // _AIL_release_sample_handle@4        [1004F188]
    s32 (__stdcall* sampleStatus)(void*);                     // _AIL_sample_status@4                [1004F184]
    s32 (__stdcall* bufInfo)(void*, s32*, s32*, s32*, s32*);  // _AIL_sample_buffer_info@20          [1004F150]
    void* (__stdcall* memAllocLock)(u32);                     // _AIL_mem_alloc_lock@4               [1004F194]
    void (__stdcall* memFreeLock)(void*);                     // _AIL_mem_free_lock@4                [1004F15C]
    s32 (__stdcall* getPref)(s32);                            // _AIL_get_preference@4               [1004F158]
    s32 (__stdcall* getSampleUserData)(void*, s32);           // _AIL_sample_user_data@8             [1004F160]
    void (__stdcall* regEOB)(void*, void (__stdcall*)(void*));// _AIL_register_EOB_callback@8        [1004F164]
    s32 (__stdcall* digLatency)(void*);                       // _AIL_digital_latency@4              [1004F154]
} BINK_MSS_FNS;

static BINK_MSS_FNS g_mss;                      // BSS-zero like orig's table
static void* g_mssDriver = (void*)(intptr_t)-1;  // orig [1003E7D8], starts at -1
static HMODULE g_mssModule = NULL;              // orig [1004F1A8]
static int g_mssBusy = 0;                       // orig [1004F1AC], never written

// orig 10029550 (stdcall ret 4) — MSS hit the end of a loaded buffer: pull
// the stashed HBINK back out of userdata and pump the Bink service, the same
// way orig forwards into 1000AFA0.
static void __stdcall bink_miles_eob(void* sample) {
    s32 value = g_mss.getSampleUserData(sample, 0);
    BinkService((HBINK)(intptr_t)value);
}

// orig 100294B0 (cdecl, arg = dev) — push the configured state into the Miles
// sample and hook the end-of-buffer callback that keeps the feed refilled.
static void bink_miles_apply(BINKDEV_MILES* dev) {
    s32 fmt;
    g_mss.initSample(dev->sample);            // orig 100294B9
    fmt = (dev->bits == 16) ? (dev->channels == 2 ? 3 : 1)    // DIG_STEREO_16 / DIG_MONO_16
                            : (dev->channels == 2 ? 2 : 0);   // DIG_STEREO_8  / DIG_MONO_8
    g_mss.setType(dev->sample, fmt, dev->bits == 16 ? 1 : 0); // orig 100294F6 (sete on bits)
    g_mss.setRate(dev->sample, (s32)dev->freq);               // orig 10029504
    g_mss.setVolSample(dev->sample, (s32)dev->volMss);        // orig 10029512
    g_mss.setPanSample(dev->sample, (s32)dev->panMss);        // orig 10029520
    g_mss.setUserData(dev->sample, 0, (s32)(intptr_t)dev->bink); // orig 10029530 (handle, 0, bink)
    g_mss.regEOB(dev->sample, bink_miles_eob);                // orig 1002953E callback 10029550
}

// orig 10029340 — grab a free half when the sample has drained, latch the
// start flag once MSS says buffers are moving, report "has room to fill".
static s32 __stdcall bink_miles_service(BINKDEV* bdev) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    if (dev->readyIdx == -1)
        dev->readyIdx = g_mss.bufReady(dev->sample);          // orig 1002934F
    if (!dev->started && !dev->eofFlag) {                     // orig 1002935F: probe only while idle
        if (g_mss.bufInfo(dev->sample, NULL, NULL, NULL, NULL))
            dev->started = 1;                                 // orig 1002937C, latched forever
    }
    return dev->readyIdx != -1;
}

// orig 100293A0 — hand the core the free half's pointer plus the whole-chunk
// size in bytes; halves live as the adjacent lockPtr/lockPtr2 pair at +0x3C.
static s32 __stdcall bink_miles_getPos(BINKDEV* bdev, void** pos, s32* size) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    if (dev->readyIdx == -1) return 0;
    *pos = ((void**)&dev->lockPtr)[dev->readyIdx];            // orig [eax+ecx*4+3Ch]
    *size = (s32)dev->chunk;
    return 1;
}

// orig 100293D0 — hand the filled half to MSS and go back to "no free half".
static s32 __stdcall bink_miles_commit(BINKDEV* bdev, s32 bytes) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    s32 idx = dev->readyIdx;
    if (idx == -1) return 0;
    g_mss.loadBuf(dev->sample, idx, ((void**)&dev->lockPtr)[idx], (u32)bytes);
    dev->eofFlag = 0;                                        // orig 100293F8
    dev->readyIdx = -1;                                      // orig 100293FF
    return 1;
}

// orig 10029410 — clamp to 0x7FFF signed, then scale into MSS's 0..127 range.
// The mul/div are unsigned, so a negative Bink volume wraps just like orig.
static s32 __stdcall bink_miles_setVolume(BINKDEV* bdev, u32 volume) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    u32 v = volume;
    u32 scaled;
    if ((s32)v > 0x7FFF) v = 0x7FFF;                         // orig 1002941E jle
    scaled = (u32)(((unsigned __int64)0x7F * v) / 0x7FFF);   // orig mul/div10029435
    dev->volMss = scaled;
    g_mss.setVolSample(dev->sample, (s32)scaled);
    return (s32)scaled;  // orig leaves eax = whatever setVolSample returned
}

// orig 10029460 — scale the -0x10000..0x10000 Bink pan into MSS's 0..127.
static s32 __stdcall bink_miles_setPan(BINKDEV* bdev, u32 pan) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    u32 scaled = (u32)(((unsigned __int64)0x7F * pan) / 0x10000); // orig mul/div1002947A
    if ((s32)scaled > 0x7F) scaled = 0x7F;                   // orig 10029484 jle
    dev->panMss = scaled;
    g_mss.setPanSample(dev->sample, (s32)scaled);
    return (s32)scaled;
}

// orig 100295D0 — pause==1 stops the sample; any other value resumes it and
// re-arms the feed (commit clears eofFlag again once data moves).
static s32 __stdcall bink_miles_setPause(BINKDEV* bdev, s32 pause) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    if (pause == 1) {
        g_mss.stopSample(dev->sample);                       // orig 100295E2
        return 1;
    }
    g_mss.resumeSample(dev->sample);                         // orig 100295F7
    dev->eofFlag = 1;                                        // orig 100295FD
    return pause;
}

// orig 10029570 — on: (re)build the sample state once; off: stop only if it
// was running. Any other mode just reports the current flag.
static s32 __stdcall bink_miles_setOnOff(BINKDEV* bdev, s32 mode) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    if (mode == 1) {
        if (!dev->open) {
            bink_miles_apply(dev);                           // orig 10029586
            dev->open = 1;
        }
    } else if (mode == 0) {
        if (dev->open == 1) {
            g_mss.stopSample(dev->sample);                   // orig 100295AE
            dev->open = 0;
        }
    }
    return (s32)dev->open;
}

// orig 10029610 — free the lock block then the sample; no guards, no clearing.
static s32 __stdcall bink_miles_close(BINKDEV* bdev) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)bdev;
    if (g_milesDev == dev) {
        // port: Miles closes here, not through bink_audio_output_close, so the
        // shared ring teardown runs first — its drain commits into the free
        // half of dev->sample, which must still be alive.
        bink_pending_ring_close();
        g_milesDev = NULL;                                   // port: disarm drain
    }
    g_mss.memFreeLock(dev->lockPtr);                         // orig 10029619
    g_mss.releaseSample(dev->sample);                        // orig 10029623
    return 0;  // orig returns whatever releaseSample leaves in eax
}

// orig 10029630 — _AIL_digital_latency fallback: just say 64ms.
static s32 __stdcall bink_miles_latencyStub(void* driver) {
    (void)driver;
    return 64;
}

// orig 10029200 — DEVOPEN: one Miles sample over two halves of a lock block.
// Chunk geometry comes straight from MSS; 8-bit doubles blockBytes because
// there "bytes" and "frames" coincide.
static s32 __stdcall bink_miles_devopen(void* devv, u32 freq, u32 bits,
                                        u32 channels, u32 openFlags, void* bink) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)devv;
    s32 fmt;
    u32 chunk;
    (void)openFlags;                         // orig never reads arg5

    memset(dev, 0, sizeof(BINKDEV_MILES));   // orig 1002920A rep stos 2Fh dwords
    dev->freq = freq;                        // +0x30 orig 10029220
    dev->bits = bits;                        // +0x34 orig 10029223
    dev->channels = channels;                // +0x38 orig 10029226
    dev->sample = g_mss.allocSample(g_mssDriver); // orig 1002922F arg = [1003E7D8]
    if (!dev->sample) return 0;              // orig 1002923E
    fmt = (bits == 16) ? (channels == 2 ? 3 : 1)
                       : (channels == 2 ? 2 : 0);
    chunk = (u32)g_mss.minBuf(g_mssDriver, freq, fmt); // orig 10029274 (driver, freq, fmt)
    chunk = (chunk + 0x0F) & ~(u32)0x0F;     // orig 1002927D ALIGN16
    dev->chunk = chunk;                      // +0x4C orig 10029286
    dev->blockBytes = (bits == 8) ? 2 * chunk : chunk; // +0x20 orig 1002928E
    dev->lockPtr = g_mss.memAllocLock(2 * chunk);      // orig 10029298
    if (!dev->lockPtr) {
        g_mss.releaseSample(dev->sample);    // orig 100292A9
        return 0;
    }
    dev->lockPtr2 = (u8*)dev->lockPtr + chunk; // +0x40 orig 100292BD
    dev->bink = bink;                        // +0x50 orig 100292C3
    dev->eofFlag = 1;                        // +0x54 orig 100292C6
    dev->readyIdx = -1;                      // +0x48 orig 100292CD
    dev->volMss = 0x7F;                      // +0x58 orig 100292D4
    dev->panMss = 0x40;                      // +0x5C orig 100292DB
    bink_miles_apply(dev);                   // orig 100292E2 call 100294B0
    dev->latencyMs = (u32)g_mss.digLatency(g_mssDriver); // +0x2C orig 100292F1
    dev->service   = bink_miles_service;     // vtable fills, orig 100292FB..10029331
    dev->getPos    = bink_miles_getPos;
    dev->commit    = bink_miles_commit;
    dev->setVolume = bink_miles_setVolume;
    dev->setPan    = bink_miles_setPan;
    dev->setPause  = bink_miles_setPause;
    dev->setOnOff  = bink_miles_setOnOff;
    dev->close     = bink_miles_close;

    // port: seed the pending-ring globals the feed path reads (same as the DS
    // DEVOPEN) — orig has no such ring and never touches them.
    g_waveSampleRate = (int)freq;
    g_waveChannels = (int)channels;
    g_soundOnOff = 1;
    g_milesDev = dev;                        // port: arm the pending-ring drain
    return 1;                               // orig 10029332
}

// Miles entry point for the shared drain: commit() hands the half to MSS,
// which lands in _AIL_load_sample_buffer.
static BINK_NOINLINE int miles_pending_drain(void) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)g_milesDev;
    if (!dev) return 1;
    return pending_drain_via((BINKDEV*)dev, (int)dev->channels,
                             dev->bits == 8 ? 1 : 2);
}

// orig 10028F90 _BinkOpenMiles@4 — HDIGDRIVER factory: remember the driver,
// resolve the MSS32 entry points once (LoadLibrary under SetErrorMode(0x8000)
// so a missing DLL stays silent) and hand back the DEVOPEN (orig 10029200).
static void* __stdcall bink_miles_factory(void* driver) {
    if (!driver) return NULL;                           // orig 10028F9B arg == 0
    if (g_mssDriver != (void*)(intptr_t)-1 && g_mssDriver != driver && g_mssBusy)
        return NULL;                                    // orig 10028FB2, busy never set
    g_mssDriver = driver;                               // orig 10028FB8 [1003E7D8]
    if (g_mss.minBuf)
        return (void*)bink_miles_devopen;               // orig 10028FBD fast path

    if (!g_mssModule) {                                 // orig 10028FCF [1004F1A8]
        UINT prevMode = SetErrorMode(0x8000u);          // SEM_NOOPENFILEERRORBOX
        g_mssModule = LoadLibraryA("MSS32.DLL");        // orig string 10037FBC
        SetErrorMode(prevMode);
    }
    if ((uintptr_t)g_mssModule >= 0x20) {               // orig 10028FFD cmp 20h / jb
        // orig 10029006..100291D2 runs 25 GetProcAddress passes over 23 unique
        // names — set_sample_user_data@12 and sample_buffer_info@20 are each
        // resolved twice into the same slots (10029182 / 100291CD), kept here
        // for fidelity. The last five are resolved but never called by orig.
        g_mss.minBuf = (s32 (__stdcall*)(void*, u32, s32))
            GetProcAddress(g_mssModule, "_AIL_minimum_sample_buffer_size@12");
        g_mss.allocSample = (void* (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_allocate_sample_handle@4");
        g_mss.initSample = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_init_sample@4");
        g_mss.stopSample = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_stop_sample@4");
        g_mss.resumeSample = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_resume_sample@4");
        g_mss.setType = (void (__stdcall*)(void*, s32, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_type@12");
        g_mss.setRate = (void (__stdcall*)(void*, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_playback_rate@8");
        g_mss.setUserData = (void (__stdcall*)(void*, s32, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_user_data@12");
        g_mss.setVolSample = (void (__stdcall*)(void*, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_volume@8");
        g_mss.setPanSample = (void (__stdcall*)(void*, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_pan@8");
        g_mss.serve = (void (__stdcall*)(void))
            GetProcAddress(g_mssModule, "_AIL_serve@0");
        g_mss.bufReady = (s32 (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_sample_buffer_ready@4");
        g_mss.loadBuf = (s32 (__stdcall*)(void*, s32, void*, u32))
            GetProcAddress(g_mssModule, "_AIL_load_sample_buffer@16");
        g_mss.endSample = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_end_sample@4");
        g_mss.releaseSample = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_release_sample_handle@4");
        g_mss.sampleStatus = (s32 (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_sample_status@4");
        g_mss.bufInfo = (s32 (__stdcall*)(void*, s32*, s32*, s32*, s32*))
            GetProcAddress(g_mssModule, "_AIL_sample_buffer_info@20");
        g_mss.memAllocLock = (void* (__stdcall*)(u32))
            GetProcAddress(g_mssModule, "_AIL_mem_alloc_lock@4");
        g_mss.memFreeLock = (void (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_mem_free_lock@4");
        g_mss.getPref = (s32 (__stdcall*)(s32))
            GetProcAddress(g_mssModule, "_AIL_get_preference@4");
        g_mss.setUserData = (void (__stdcall*)(void*, s32, s32))
            GetProcAddress(g_mssModule, "_AIL_set_sample_user_data@12"); // dup pass 10029182
        g_mss.getSampleUserData = (s32 (__stdcall*)(void*, s32))
            GetProcAddress(g_mssModule, "_AIL_sample_user_data@8");
        g_mss.regEOB = (void (__stdcall*)(void*, void (__stdcall*)(void*)))
            GetProcAddress(g_mssModule, "_AIL_register_EOB_callback@8");
        g_mss.bufInfo = (s32 (__stdcall*)(void*, s32*, s32*, s32*, s32*))
            GetProcAddress(g_mssModule, "_AIL_sample_buffer_info@20");    // dup pass 100291CD
        g_mss.digLatency = (s32 (__stdcall*)(void*))
            GetProcAddress(g_mssModule, "_AIL_digital_latency@4");
        if (!g_mss.digLatency)                          // orig 100291DB test / jne
            g_mss.digLatency = bink_miles_latencyStub;  // orig 100291DD [F154]=10029630
    }
    if (!g_mss.minBuf) return NULL;                     // orig 100291E7 → 100291F1
    return (void*)bink_miles_devopen;                   // orig 100291F6
}

// ============================================================================
// Forward declarations from implementation modules
// ============================================================================

int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags);
void bink_container_close(BINKSTRUCT* bink);
int bink_video_decode_frame(BINKSTRUCT* bink);
int bink_video_decode_plane(BINKSTRUCT* bink, int plane);
void bink_video_goto(BINKSTRUCT* bink, int frame);
void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);

// ============================================================================
// DLL state
// ============================================================================

static HMODULE g_hModule = NULL;
static char g_errorString[256] = "";

// Global audio state — decoders stored here, not in BINKSTRUCT (layout mismatch)
#define MAX_BINK_HANDLES 16
typedef struct {
    void* bink;
    void** decoders;
    void** buffers;
    u32 numTracks;
    u32 bufSize;
    u32* trackBytes;   // valid PCM bytes per track (last DoFrame decode)
    u32* trackCaps;    // per-track buffer capacity (bytes)
    u32* trackOut;     // cumulative samples output per track (for duration cap)
    u32* trackTotal;   // per-track duration cap in samples (0 = no cap)
} AudioState;
static AudioState g_audioState[MAX_BINK_HANDLES];
static int g_audioStateCount = 0;

static int audio_state_find(void* bink) {
    for (int i = 0; i < g_audioStateCount; i++)
        if (g_audioState[i].bink == bink) return i;
    return -1;
}

static BINK_NOINLINE int audio_state_add(void* bink) {
    if (g_audioStateCount >= MAX_BINK_HANDLES) return -1;
    g_audioState[g_audioStateCount].bink = bink;
    g_audioState[g_audioStateCount].decoders = NULL;
    g_audioState[g_audioStateCount].buffers = NULL;
    g_audioState[g_audioStateCount].numTracks = 0;
    g_audioState[g_audioStateCount].bufSize = 0;
    g_audioState[g_audioStateCount].trackBytes = NULL;
    g_audioState[g_audioStateCount].trackCaps = NULL;
    g_audioState[g_audioStateCount].trackOut = NULL;
    g_audioState[g_audioStateCount].trackTotal = NULL;
    return g_audioStateCount++;
}

static void audio_state_remove(void* bink) {
    int idx = audio_state_find(bink);
    if (idx < 0) return;
    if (g_audioState[idx].decoders) {
        // Walk only the slots the allocation really holds: the byte count
        // at open is u32-truncated (nt=0x84000001 -> 512MB -> 67108865
        // slots), so looping to numTracks would read past the array and
        // hand garbage pointers to bink_audio_free (div_0015 faulted here).
        u32 slots = (u32)(g_audioState[idx].numTracks * sizeof(void*)) / (u32)sizeof(void*);
        if (slots > g_audioState[idx].numTracks) slots = g_audioState[idx].numTracks;
        for (u32 i = 0; i < slots; i++) {
            if (g_audioState[idx].decoders[i]) {
                bink_audio_free((BINKAUDIO*)g_audioState[idx].decoders[i]);
                bink_free(g_audioState[idx].decoders[i]);
            }
        }
        bink_free(g_audioState[idx].decoders);
    }
    if (g_audioState[idx].buffers) {
        u32 slots = (u32)(g_audioState[idx].numTracks * sizeof(void*)) / (u32)sizeof(void*);
        if (slots > g_audioState[idx].numTracks) slots = g_audioState[idx].numTracks;
        for (u32 i = 0; i < slots; i++) {
            if (g_audioState[idx].buffers[i]) bink_free(g_audioState[idx].buffers[i]);
        }
        bink_free(g_audioState[idx].buffers);
    }
    if (g_audioState[idx].trackBytes) bink_free(g_audioState[idx].trackBytes);
    if (g_audioState[idx].trackCaps) bink_free(g_audioState[idx].trackCaps);
    if (g_audioState[idx].trackOut) bink_free(g_audioState[idx].trackOut);
    if (g_audioState[idx].trackTotal) bink_free(g_audioState[idx].trackTotal);
    g_audioState[idx] = g_audioState[g_audioStateCount - 1];
    g_audioStateCount--;
}

// Per-track audio setup, run lazily on first use. Orig's BinkOpen never
// walks every track — it only prepares the one selected track
// (hexrays :14561-14653) — so an eager O(nt) decoder loop at open both
// faulted (memset of a NULL 4MB buffer once malloc gave out) and spun for
// seconds on mutated NumTracks (12545 / 0x84000001). Decoders are created
// on demand instead; NULL slots stay skipped exactly as before.
static void audio_state_ensure_track(int si, BINKSTRUCT* bink, u32 t) {
    if (si < 0 || t >= g_audioState[si].numTracks) return;
    if (!g_audioState[si].decoders || !g_audioState[si].buffers ||
        g_audioState[si].decoders[t]) return;
    // TrackSizes packs: upper 16 bits = sample rate, lower 16 bits = flags
    u32 packed = bink->TrackSizes ? bink->TrackSizes[t] : 0;
    u32 sampleRate = packed >> 16;
    u32 trackFlags = packed & 0xFFFF;
    if (sampleRate == 0) sampleRate = 22050;
    int useDct = (trackFlags & 0x1000) ? 1 : 0;
    int channels = (trackFlags & 0x2000) ? 2 : 1;

    if (g_binkLog) {
        BINK_LOG( "  track %u: packed=0x%08x flags=0x%x sr=%u ch=%d dct=%d\n",
            t, packed, trackFlags, sampleRate, channels, useDct);
        BINK_FFLUSH();
    }
    BINKAUDIO* audio = (BINKAUDIO*)bink_malloc(sizeof(BINKAUDIO));
    if (!audio) return;
    bink_audio_init(audio, sampleRate, channels, useDct);
    int blockSize = bink_audio_get_block_size(audio);
    // Track buffer sized by header max_decoded_size (orig [3]=maxSize);
    // one video frame may decode to many blocks (frame0 of bik_1.0m:
    // 18 blocks = 34560 bytes). Fallback: at least one block.
    u32 bufSize = (bink->TrackMaxSizes && bink->TrackMaxSizes[t]) ?
        bink->TrackMaxSizes[t] : (u32)(blockSize * channels * sizeof(s16));
    if (bufSize < (u32)(blockSize * channels * sizeof(s16)))
        bufSize = blockSize * channels * sizeof(s16);
    if (bufSize > (1u << 22)) bufSize = 1u << 22;  // sanity cap 4MB
    s16* buf = (s16*)bink_malloc(bufSize);
    if (!buf) {
        // Mutated TrackMaxSizes can exhaust memory here (the old eager
        // loop memset the NULL pointer and faulted); keep the slot NULL
        // so the track is skipped like orig's failed track setup.
        bink_audio_free(audio);
        bink_free(audio);
        return;
    }
    memset(buf, 0, bufSize);
    g_audioState[si].decoders[t] = audio;
    g_audioState[si].buffers[t] = buf;
    if (bufSize > g_audioState[si].bufSize)
        g_audioState[si].bufSize = bufSize;

    // Track duration in samples = NumFrames * FrameRateDiv * sampleRate / FrameRate.
    // Orig truncates the final block to this cap (bik_1.0m frame19:
    // 900 samples instead of 960, total exactly 44100 = 30*22050/15).
    if (bink->FrameRate > 0) {
        u32 sr = audio->sampleRate;
        int ch = audio->channels;
        int dct = audio->useDct;
        if (!dct && ch > 1) sr /= (u32)ch;
        unsigned long long total =
            ((unsigned long long)bink->NumFrames * bink->FrameRateDiv * sr) / bink->FrameRate;
        if (g_audioState[si].trackTotal)
            g_audioState[si].trackTotal[t] = (u32)total;
    }
    if (g_audioState[si].trackCaps) {
        u32 minCap = (u32)(blockSize * channels * sizeof(s16));
        u32 cap = (bink->TrackMaxSizes && bink->TrackMaxSizes[t]) ?
            bink->TrackMaxSizes[t] : minCap;
        if (cap < minCap) cap = minCap;
        g_audioState[si].trackCaps[t] = cap;
    }
}
static void* (*g_mallocFunc)(unsigned int) = NULL;
static void (*g_freeFunc)(void*) = NULL;
FILE* g_binkLog = NULL;
static const char* g_lastFunc = "none";
static int g_lastOrd = 0;
// orig [10041B88] = the func handed to BinkSetSoundSystem, [10041B8C] = the
// DEVOPEN it returned, [10041B90] = number of BinkOpen calls that opened a
// device (orig only ever grows it, and a non-zero value blocks swapping the
// sound system for a different func).
static void* g_soundSysFunc = NULL;
static BINK_DEVOPEN g_devOpen = NULL;
static s32 g_soundOpenCount = 0;
// orig [1003A07C] — one-shot "which track id should the next BinkOpen bind?"
// request. Written by BinkSetSoundTrack (10007EF4), consumed and reset to -1
// by the track-selection step of BinkOpen (10008870).
static s32 g_soundTrackSelect = -1;
// BINKFRAMERATE override globals ([1003A070] / [10041A7C]). BinkSetFrameRate
// writes them; BinkOpen reads+consumes them when OpenFlags carries 0x1000.
static s32 g_frameRateOverride = -1;   // [1003A070] — -1 means "no override"
static s32 g_frameRateDiv = 0;         // [10041A7C]
// BinkSetIOSize global ([1003A074]) — IO buffer size hint.
static s32 g_ioSize = -1;   // -1 = unset (orig dword_1003A074 init; one-shot
// BinkSetIO global ([10041B94]) — custom IO read/write callback pair.
// Orig treats this as a BINKFILEIO* with read/write/seek members; we just
// stash the pointer so BinkOpen can consult it.
static void* g_ioFunc = NULL;
// BinkSetSimulate global ([1003A078]) — speed multiplier for the skip
// threshold. 0 = normal speed, higher = skip more aggressively.
static s32 g_simulateSpeed = -1;   // -1 = unset; one-shot IO speed (bytes/ms)
static s32 g_pauseState = 0;
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; \
     } while(0)
#define MARK_FUNC(name) do { g_lastFunc = name; \
     } while(0)

// ============================================================================
// Memory management
// ============================================================================

// HighestMemAmount (+568/u[142]) accumulator: orig sub_10008AC0 adds every
// BINK allocation to it (never subtracts on free), so it tracks peak total
// bytes handed out while the handle is open. Points at the currently-open
// handle so allocations attribute to it (single-handle probes/games).
static HBINK g_memOwner = NULL;

void* bink_malloc(u32 size) {
    void* p = g_mallocFunc ? g_mallocFunc(size) : malloc(size);
    if (p && g_memOwner)
        ((u32*)g_memOwner)[142] += size;   // orig sub_10008AC0 (:14761)
    return p;
}

void bink_free(void* ptr) {
    if (g_freeFunc) g_freeFunc(ptr);
    else free(ptr);
}

// orig sub_10007D50 push-pool block for the +260 staging buffer (hexrays
// :14677). The pool is one combined malloc and the staging block is carved
// LAST (audio rings/index at :14423-14447 precede it), so behind it there
// is only the block's own 16-align + 0..992 pad before the pool ends — a
// frame read that runs past hdr.LF walks that slack and then faults on an
// unmapped page. That is orig's AV at BINKW32.DLL+0x1484 (rw=1, page-aligned
// da=) on div_0001/0013: LF=22440 vs a 27736/45492-byte read. A plain
// malloc() here would chew CRT heap metadata first and die with
// STATUS_HEAP_CORRUPTION (0xC0000374), which never reaches the unhandled-
// exception filter, so the fuzz child writes no result at all. Reserve a
// granule-sized region but commit only pageRound(sz): up to
// pageRound(sz)-sz bytes of overrun are absorbed exactly like orig's
// align/pad, and the first byte past that faults like orig's pool tail.
static u8* bink_stage_alloc(u32 sz) {
    SIZE_T commit;
    u8* base;
    if (!sz) return NULL;
    commit = ((SIZE_T)sz + 4095u) & ~(SIZE_T)4095u;
    base = (u8*)VirtualAlloc(NULL, commit + 0x10000u, MEM_RESERVE,
                             PAGE_READWRITE);
    if (!base) return NULL;
    if (!VirtualAlloc(base, commit, MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree(base, 0, MEM_RELEASE);
        return NULL;
    }
    if (g_memOwner)
        ((u32*)g_memOwner)[142] += sz;   // orig sub_10008AC0 (:14761)
    return base;
}

// Decoder-owned large buffers: the six plane buffers (y/u/v + ref ping-pong)
// and the bundle-data block. With RADSetMemory set the hook must keep seeing these — orig's allocator
// is hookable too (AlphaPlaneAllocFailure / fail_6400 tests inject plane
// failures through it). With no hook the default must reproduce orig's
// private-heap tail instead of CRT malloc: orig's unchecked plane reads
// (copy_block8 from ref = row_prev + xo + yo*stride, sub_10002860 @0x317E)
// run off the allocation into an unmapped page — div_0024's AV. CRT malloc
// would absorb that overrun (and the ping-pong swap makes both buffers of
// the pair serve as ref), so the default reserves granule-sized and commits
// only pageRound(sz): reads inside sz..commit are absorbed like orig's
// heap pad, the first byte past that faults like orig's heap-region end.
void* bink_plane_alloc(u32 sz, int* guarded) {
    if (g_mallocFunc) {
        void* p = g_mallocFunc(sz);
        *guarded = 0;
        if (p && g_memOwner)
            ((u32*)g_memOwner)[142] += sz;   // orig sub_10008AC0 (:14761)
        return p;
    }
    *guarded = 1;
    return bink_stage_alloc(sz);
}

void bink_plane_free(void* p, int guarded) {
    if (!p) return;
    if (guarded) VirtualFree(p, 0, MEM_RELEASE);
    else bink_free(p);
}

void bink_log_init(void) {
    if (g_binkLog) return;
    /* Logging is OFF by default. Orig DLL has no log file; our ~124 fprintf
     * sites (many per-block/per-row) produced ~752K lines and dominated
     * decode time (decompT 4-14x orig). Enable with the binkw32.ini `log=1`
     * key or the BINK_LOG=1 env var (either one enables logging).
     * When off, g_binkLog stays NULL — BINK_LOG/BINK_FFLUSH macros
     * compile to a single NULL check, zero formatting cost. */
    char envBuf[8];
    DWORD n = GetEnvironmentVariableA("BINK_LOG", envBuf, sizeof(envBuf));
    int envOn = (n != 0 && envBuf[0] != '0');
    if (!envOn && !g_binkConfig.log) {
        g_binkLog = NULL;
        return;
    }
    char path[MAX_PATH];
    if (GetModuleFileNameA(NULL, path, MAX_PATH)) {
        char* lastSlash = strrchr(path, '\\');
        if (lastSlash) {
            strcpy_s(lastSlash + 1, MAX_PATH - (lastSlash + 1 - path), "bink.log");
            fopen_s(&g_binkLog, path, "w");
        }
    }
    if (!g_binkLog) {
        g_binkLog = fopen("bink.log", "w");
    }
}

// ============================================================================
// DLL entry point
// ============================================================================

// TotalTime anchor (orig +516/u[129] = 71 = RADTimerRead() at DLL load).
// Captured in DLL_PROCESS_ATTACH so BinkGetSummary TotalTime spans
// DLL-load -> now. Declared before DllMain/BinkOpen use it.
static s32 g_radEpoch = 0;

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    switch (reason) {
    case DLL_PROCESS_ATTACH: {
        char modPath[128];
        char sysDir[128];
        size_t x;
        int badInstall = 0;
        GetModuleFileNameA(hModule, modPath, 128);
        for (x = strlen(modPath); x != 0; x--) {
            if (modPath[x] == ':') { break; }
            if (modPath[x] == '\\') { modPath[x] = '\0'; break; }
        }
        GetWindowsDirectoryA(sysDir, 128);
        if (_stricmp(modPath, sysDir) != 0) {
            GetSystemDirectoryA(sysDir, 128);
            if (_stricmp(modPath, sysDir) == 0) { badInstall = 1; }
        } else {
            badInstall = 1;
        }
        if (badInstall) {
            MessageBoxA(NULL, "The BinkW32.DLL file is incorrectly installed in the Windows or Windows system directory.", "Bink Error", MB_ICONHAND | MB_OK);
            return FALSE;
        }
    }
        g_hModule = hModule;
    g_waveOut = NULL;
    g_radEpoch = RADTimerRead();   // pin timer epoch + TotalTime anchor at load
    {
        // Load the ini FIRST: bink_log_init and the SIMD dispatch both read
        // g_binkConfig, and DllMain is the only place the ini path is known.
        char iniPath[MAX_PATH];
        GetModuleFileNameA(hModule, iniPath, MAX_PATH);
        char* slash = strrchr(iniPath, '\\');
        if (slash) { strcpy(slash + 1, "binkw32.ini"); bink_config_load(&g_binkConfig, iniPath); }
    }
    bink_log_init();
        if (g_binkLog) { BINK_LOG( "=== DLL_PROCESS_ATTACH === deblocking=%d passes=%d thresh=%d use_ffmpeg=%d format=%s log=%d simd=%s\n", g_binkConfig.deblocking, g_binkConfig.deblock_passes, g_binkConfig.deblock_thresh, g_binkConfig.use_ffmpeg, g_binkConfig.format, g_binkConfig.log, g_binkConfig.simd); BINK_FFLUSH(); }
        break;
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}

// ============================================================================
// Error handling
// ============================================================================

s32 __stdcall BinkGetError(void) {
    LOG_ORD(21);
    return (s32)g_errorString;
}

void __stdcall BinkSetError(const char* error) {
    LOG_ORD(42);
    if (error) {
        strncpy_s(g_errorString, sizeof(g_errorString), error, _TRUNCATE);
    } else {
        g_errorString[0] = '\0';
    }
}

const char* __stdcall BinkGetErrorString(void) {
    return g_errorString;
}

// ============================================================================
// BinkOpen memory accounting (orig pushmalloc 10007D50 / bpopmalloc 10008AC0)
// ============================================================================
//
// Orig does NOT sum the sizes it mallocs. It runs a "push pool":
//   pushmalloc(size):  a = (size+15) & ~15;
//                      a += (((tot>>5) - ((a>>5)&31) + 1) & 31) << 5;
//                      tot += a;
//   bpopmalloc(h,raw): h->HighestMemAmount += tot + raw;   // raw, not rounded
//                      tot = 0;
// BinkOpen calls bpopmalloc four times, so:
//   mem = (P1 + 928) + (P2 + fb) + (P3 + X_or_iosize)
// where P1 = tot after the 21 header pushes, P2 = tot after the frame-buffer
// pushes, fb = 6*cw*ch, P3 = 0 (preload) or handle+0xE8 largest-frame-size
// (streaming), X = Size-(foff[0]&~1)+8 (preload) or iosize (streaming).
// Verified byte-exact vs orig_x.dll: HIGH 25880, ra2 1854224, bungie 1595424.

typedef struct { u32 tot; } BINKPOOL;

static BINK_NOINLINE u32 bink_pool_push(BINKPOOL* p, u32 size) {
    u32 a = (size + 15u) & ~15u;
    a += (((p->tot >> 5) - ((a >> 5) & 31u) + 1u) & 31u) << 5;
    p->tot += a;
    return a;
}

// orig 100026A0: size of one of the nine per-frame scratch blocks
static BINK_NOINLINE u32 bink_blk_size(u32 a, u32 b, u32 c, u32 d) {
    u32 align = (c <= 8u) ? 8u : ((c < 16u) ? 16u : c);
    return ((((a * align) >> 3) + (((b >> 3) * align * d) >> 3)) + 3u) & ~3u;
}

// orig 10008F54: [ebp-4] stays 1 only when every frame offset is odd
static BINK_NOINLINE int bink_foffs_all_odd(BINKSTRUCT* b) {
    u32 i;
    if (!b->FrameOffsets) return 1;
    for (i = 0; i < b->NumFrames; i++)
        if (!(b->FrameOffsets[i] & 1u)) return 0;
    return 1;
}

static u32 bink_compute_mem(BINKSTRUCT* b, u32 openFlags) {
    u32* u = (u32*)b;
    u32 cw = (((bink_native_w(b) + 1u) >> 1) + 7u) & ~7u;
    u32 ch = (((bink_native_h(b) + 1u) >> 1) + 7u) & ~7u;
    u32 v = cw * 2u;
    u32 fr = u[147], frd = u[148];
    u32 rtf = (frd > 0u) ? (fr + frd / 2u) / frd : 1u;
    u32 n2 = u[59] ? u[59] : b->NumFrames;   // hdr[4] duplicate frame count
    u32 size = b->FileSize ? b->FileSize - 8u : 0u;   // hdr[1]
    u32 fb = 6u * cw * ch;
    // handle+0x20 alpha bit survives only when BOTH the open flag and the
    // header flag carry BINKALPHA (orig 1000806E/10008076).
    int alpha = ((openFlags & b->BinkType & 0x100000u) != 0);
    int memOpen = (openFlags & 0x4000000u) != 0;
    BINKPOOL p; p.tot = 0;
    u32 mem = 0, i;

    // --- G1: 21 header pushes, then bpopmalloc(raw = sizeof(BINK)) ---
    bink_pool_push(&p, ((((v >> 4) * (ch * 2u)) >> 4) + 16u));   // 100081D3
    for (i = 0; i < 7u; i++) bink_pool_push(&p, 4u * rtf);       // 100081EF..828B
    {
        u32 out[9];
        out[0] = bink_blk_size(0x200u, v,     4u,   1u);
        out[1] = bink_blk_size(0x200u, v >> 1, 4u,   1u);
        out[2] = bink_blk_size(0x200u, v,     8u,   0x40u);
        out[3] = bink_blk_size(0x200u, v,     8u,   8u);
        out[4] = bink_blk_size(0x200u, v,     5u,   1u);
        out[5] = bink_blk_size(0x200u, v,     5u,   1u);
        out[6] = bink_blk_size(0x200u, v,     0xBu, 1u);
        out[7] = bink_blk_size(0x200u, v,     0xBu, 1u);
        out[8] = bink_blk_size(0x200u, v,     4u,   0x30u);
        for (i = 0; i < 9u; i++) bink_pool_push(&p, out[i]);     // 100082B7..831F
    }
    if (!memOpen) {                                              // 10008324
        bink_pool_push(&p, 4u * n2 + 4u);                        // 10008345
        for (i = 0; i < 3u; i++) bink_pool_push(&p, 4u * b->NumTracks);  // 1000835A..838E
    }
    mem += p.tot + 928u;                                         // site1, raw 0x3A0
    p.tot = 0;

    // --- G2: frame buffers, then bpopmalloc(raw fb) ---
    if (alpha) bink_pool_push(&p, 4u * cw * ch);                 // 10008502
    if (!bink_foffs_all_odd(b)) {                                // 1000850A/8528
        if (alpha) bink_pool_push(&p, 4u * cw * ch);             // 10008523
        bink_pool_push(&p, fb);                                  // 10008554
    }
    mem += p.tot + fb;                                           // site2
    p.tot = 0;

    if (memOpen) {                                                // 10008607
        u[83] = 0;                                                // +14C: no IO
        u[84] = 0;                                                // +150
        return mem;                                               // +1E0 stays raw F4
    }

    // --- site3 (preload) or site4 (streaming) ---
    // orig 1000863A: the read() call stores the 4096-aligned size into +1E0
    u32 iosize = (u[120] + 4095u) & ~4095u;
    u[120] = iosize;
    // orig 10008640-1000866C: PRELOAD when the caller asked (0x2000) or the
    // whole file (minus 10%) fits the IO buffer.
    int preload = ((openFlags & 0x2000u) != 0) || (iosize >= (size * 9u) / 10u);
    // The IO layer records the streaming buffer size in +14C/+150 and leaves
    // it at 0 when the whole file was preloaded — measured on orig_x.dll:
    // HIGH 0/0, ra2 319488/319488, bungie 585728/585728.
    u[83] = preload ? 0u : iosize;                                // +14C TotalIOMemory
    u[84] = u[83];                                                // +150 HighestIOUsed
    if (preload) {
        u32 fo0 = (b->FrameOffsets && b->NumFrames)
                ? (b->FrameOffsets[0] & ~1u) : 0u;
        mem += (size - fo0) + 8u;                                // site3, raw X
        // orig ORs BINKPRELOAD into handle+0x20 when it preloads on its own
        // (measured: HIGH 0x2000, streaming files stay 0).
        u[8] |= 0x2000u;
    } else {
        bink_pool_push(&p, u[58]);                               // +0xE8 LFS, 1000872C
        mem += p.tot + iosize;                                   // site4, raw iosize
    }
    return mem;
}

// orig :14416-14430 + :14454-14459 — BinkGetRealtime's7 stat rings: u[150]
// (= rounded fps) dwords each, pointers in u[152..158] (+608..+632), shift
// length u[151] = 4*fps-4. Orig batch-allocates them alongside the handle via
// sub_10007D50/sub_10007DB0 (one radmalloc for handle+rings+tables, freed with
// the handle at :16031) and zeroes the first dword of six rings; we malloc one
// zeroed block (whole-array zeroing is a safe superset — a fresh heap page is
// zero in orig too) and free it in BinkClose.
// Returns 0 when the block cannot be allocated. Orig folds these 7 rings into
// the single handle+pool malloc at 100083F/10007DB0 (size = align16(0x3A0) +
// the accumulated push pool, of which 7*4*fps dominates); its failure takes
// LABEL_76 -> BinkSetError("Out of memory.") at 100083AB, BEFORE the
// highest-1-second walk (100084D5). So a failure here must fail the open the
// same way instead of reaching that walk with a null/unmapped ring base.
static BINK_NOINLINE int bink_realtime_rings_init(HBINK bink) {
    u32* u = (u32*)bink;
    u32* rings;
    int i;
    if (!u[150]) return 1;
    u[151] = 4 * u[150] - 4;
    for (i = 0; i < 7; i++) u[152 + i] = 0;
    rings = (u32*)bink_malloc(7 * 4 * u[150]);
    if (!rings) return 0;
    memset(rings, 0, 7 * 4 * u[150]);
    for (i = 0; i < 7; i++)
        u[152 + i] = (u32)(uintptr_t)(rings + i * u[150]);
    return 1;
}

// orig sub_10008AF0 (hexrays :14766-14811): stage frame k into the +260
// staging buffer and keep the staged-frame invariant (staged == FrameNum).
// Preload/memory handles take the +264 branch (:14793) — +260 aliases the
// payload, no io. File-backed handles read_block the frame into the
// LargestFrame-sized +260 buffer (:14800). force=1 replicates 8AF0's
// unconditional read (open, NextFrame, Goto's keyframe/quick sites);
// force=0 lets Goto's catch-up loop skip a frame already held — orig's
// Do/Next loop only reads what it does not have, and a re-read would
// hard-seek the ring (goto1's lr/unrd move IS this read_block, there is
// no separate goto seek).
static void bink_stage_frame(HBINK bink, u32 k, int force) {
    u32* u = (u32*)bink;
    if (!bink->FrameOffsets || k >= bink->NumFrames) return;
    if (u[66]) {
        u32 off0 = bink->FrameOffsets[0] & ~1u;
        u[65] = u[66] + ((bink->FrameOffsets[k] & ~1u) - off0);
        bink->stagedFrame = (s32)k;
        return;
    }
    if (!u[65] || !bink->FileHandle) return;   // staging never armed
    if (!force && bink->stagedFrame == (s32)k) return;
    {
        u32 abs0 = (bink->FrameOffsets[k] & ~1u) + bink->HandleBaseOffset;
        u32 abs1 = (bink->FrameOffsets[k + 1] & ~1u) + bink->HandleBaseOffset;
        u32 sz = abs1 - abs0;
        // orig sub_10008AF0 (10008B32-10008B5E) pushes sz with NO LargestFrame
        // cap and NO zero test — it only masks the low bit of each offset, so a
        // smashed index (div_0025: every entry 0x05050505 -> sz = 0) still goes
        // out: the seek lands on 0x05050504, the bg prefetch reads 4096 there,
        // gets 0, latches eofFlag, and the next DoFrame entry reports it.
        // The staging block is sized for the largest real frame at open
        // (bink_open), so the write always fits.
        {
            DWORD got = bink->io.read_block(&bink->io, (int)k,
                (int8_t*)(intptr_t)(u32)(abs0 - bink->io.baseOffset),
                (void*)(uintptr_t)u[65], sz);
            if (got < sz) bink->io.eofFlag = 1;   // also set inside read_block
        }
        bink->stagedFrame = (s32)k;
    }
}

// ============================================================================
// Core API: Open/Close
// ============================================================================

HBINK __stdcall BinkOpen(const char* filename, u32 flags) {
    LOG_ORD(34);
    BINKSTRUCT* bink;

    // BINKFROMMEMORY carries a buffer pointer, not a name — orig has no
    // filename check on that path either (hexrays :14326 goes straight to
    // the marker memcpy).
    if (!(flags & (0x800000u | 0x4000000u))) {
        if (!filename || filename[0] == '\0') {
            BinkSetError("No filename specified");
            return NULL;
        }
    }

    bink = (BINKSTRUCT*)bink_malloc(sizeof(BINKSTRUCT));
    if (!bink) {
        // origref's only OOM string (10037CA8), pushed at the shared
        // LABEL_76 — the 928-byte handle alloc at orig 100083AB lands there.
        BinkSetError("Out of memory.");
        return NULL;
    }
    memset(bink, 0, sizeof(BINKSTRUCT));
    bink->LastDecoded = -1;  // nothing decoded yet (0 would mean frame 0)
    bink->LastFrameNum = (u32)-1;
    ((u32*)bink)[150] = 15;
    // orig (:14448) counts the struct itself into HighestMemAmount (+568),
    // then attributes every later bink_malloc to this handle.
    ((u32*)bink)[142] = 928;   // orig HighestMemAmount = handle image size 0x3A0
    g_memOwner = bink;
    // TotalTime anchor (+516/u[129]) = DLL-load epoch (orig +516 = 71), so
    // BinkGetSummary TotalTime spans load -> now, not first-frame -> now.
    ((s32*)bink)[129] = g_radEpoch;
    u32 openT0 = (u32)RADTimerRead();

#ifdef USE_FFMPEG
    // Try FFmpeg — detect real format by reading magic bytes.
    // BINKFROMMEMORY never reaches the filesystem: the argument is a
    // caller-owned image, so skip the probe entirely (orig has no FFmpeg).
    if (g_binkConfig.use_ffmpeg && !(flags & 0x4000000u)) {
        int use_ff = 0;
        if (strcmp(g_binkConfig.format, "auto") == 0) {
            use_ff = 1;
        } else if (strcmp(g_binkConfig.format, "bink") != 0) {
            use_ff = 1;
        }
        if (use_ff) {
            unsigned char header[12] = {0};
            int magic_ok = 0;
            if (filename && !(flags & 0x800000)) {
                // By name — safe to read
                FILE* f = fopen(filename, "rb");
                if (f) { fread(header, 1, 12, f); fclose(f); magic_ok = 1; }
            } else if (flags & 0x800000) {
                // BINKFILEHANDLE — save position, read, restore
                HANDLE hFile = (HANDLE)(intptr_t)filename;
                LARGE_INTEGER savedPos = {0};
                SetFilePointerEx(hFile, (LARGE_INTEGER){0}, &savedPos, FILE_CURRENT);
                DWORD bytesRead = 0;
                if (ReadFile(hFile, header, 12, &bytesRead, NULL) && bytesRead >= 3) {
                    magic_ok = 1;
                }
                // Restore position
                SetFilePointerEx(hFile, savedPos, NULL, FILE_BEGIN);
            }
            if (magic_ok) {
                int is_bink = bink_is_bik_format(header);
                if (g_binkLog) { BINK_LOG( "BinkOpen: magic=%02x%02x%02x%02x is_bink=%d handle=%d\n",
                    header[0], header[1], header[2], header[3], is_bink, !!(flags & 0x800000)); BINK_FFLUSH(); }
                if (!is_bink) {
                    int w = 0, h = 0;
                    int handle = -1;
                    if (flags & 0x800000) {
                        // BINKFILEHANDLE — get temp file path
                        char tempPath[MAX_PATH] = {0};
                        DWORD pathLen = GetFinalPathNameByHandleA((HANDLE)(intptr_t)filename, tempPath, MAX_PATH, 0);
                        if (pathLen > 0 && pathLen < MAX_PATH) {
                            if (tempPath[0] == '\\' && tempPath[1] == '\\' && tempPath[2] == '?')
                                memmove(tempPath, tempPath + 4, strlen(tempPath + 4) + 1);
                            if (g_binkLog) { BINK_LOG( "BinkOpen: tempPath=%s\n", tempPath); BINK_FFLUSH(); }
                            handle = bink_ffmpeg_open(tempPath, &w, &h);
                        }
                    } else {
                        handle = bink_ffmpeg_open(filename, &w, &h);
                    }
                    if (handle > 0 && w > 0 && h > 0) {
                        bink->Width = w;
                        bink->Height = h;
                        bink->NumFrames = bink_ffmpeg_get_frame_count(handle);
                        bink->FrameNum = 0;
                        int fps_num = 0, fps_den = 0;
                        bink_ffmpeg_get_fps(handle, &fps_num, &fps_den);
                        bink->FrameRate = fps_num;
                        bink->FrameRateDiv = fps_den;
                        bink->VideoDecoder = (void*)(intptr_t)handle;
                        bink->useFFmpeg = 1;
                        bink->FileHandle = (void*)1;
                        bink->NumTracks = 0;
                        bink->FrameOffsets = (u32*)bink_malloc(bink->NumFrames * sizeof(u32));
                        if (bink->FrameOffsets) memset(bink->FrameOffsets, 0, bink->NumFrames * sizeof(u32));
                        int yS = ((w + 15) & ~15);
                        int uvS = yS >> 1;
                        int uvH = (h + 1) / 2;
                        bink->yStride = yS;
                        bink->uvStride = uvS;
                        bink->YPlane = (u8*)bink_malloc(yS * h + 4096);
                        bink->UPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                        bink->VPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                        if (bink->YPlane) memset(bink->YPlane, 128, yS * h);
                        if (bink->UPlane) memset(bink->UPlane, 128, uvS * uvH);
                        if (bink->VPlane) memset(bink->VPlane, 128, uvS * uvH);
                        if (g_binkLog) { BINK_LOG( "BinkOpen: FFmpeg mode %s %dx%d frames=%d fps=%d/%d\n",
                            (flags & 0x800000) ? "(handle)" : filename, w, h, bink->NumFrames, fps_num, fps_den); BINK_FFLUSH(); }
                        ((u32*)bink)[147] = bink->FrameRate;
                        ((u32*)bink)[148] = bink->FrameRateDiv;
                        {   // rounded fps (orig :14416-14420)
                            u32 frd = bink->FrameRateDiv;
                            u32 fps = (frd > 0) ? (bink->FrameRate + frd / 2) / frd : 1;
                            ((u32*)bink)[150] = fps ? fps : 1;
                        }
                        bink_realtime_rings_init(bink);   // orig :14416-14430
    ((u32*)bink)[146] = (u32)RADTimerRead() - openT0;
                        // no audio tracks parsed on this path: +560 stays 0,
                        // +492 = -1 (sound unavailable), matching orig.
                        ((s32*)bink)[492/4] = -1;
                        g_memOwner = NULL;   // open-time memory only
                        return bink;
                    }
                    if (handle > 0) bink_ffmpeg_close(handle);
                }
            }
        }
    }
#endif
    // Don't set offset 492 to -1 — let audio system work naturally
    if (!bink_container_open(bink, filename, flags)) {
        if (g_memOwner == bink) g_memOwner = NULL;
        bink_free(bink);
        return NULL;
    }
    // orig :14453 — serviceArg (+24 of io) = the BINK handle itself: the IO
    // lock-wait spins (orig :8078, ours bink_io_wait) call
    // BinkService(serviceArg) so the audio ring keeps flowing while the main
    // thread waits for a background prefetch to release the lock.
    bink->io.serviceArg = (DWORD)(uintptr_t)bink;
    // FrameRate/FrameRateDiv and FrameOffsets are now valid (set by container).
    // u[150] (+600): rounded frames-per-second = (fr + frd/2)/frd, min 1 —
    // orig :14416-14420. Replaces the hardcoded 15 placeholder at :430.
    {
        u32* u = (u32*)bink;
        u32 fr = u[147], frd = u[148];
        u32 fps = (frd > 0) ? (fr + frd / 2) / frd : 1;
        if (fps == 0) fps = 1;
        u[150] = fps;
        if (!bink_realtime_rings_init(bink)) {
            // orig 100083AB: the combined handle+pool malloc returned NULL ->
            // LABEL_76, BinkSetError("Out of memory.") (string 10037CA8), and
            // BinkOpen returns NULL before the highest-1-second walk. Unwind
            // the same way (container resources are already live here).
            BinkClose(bink);
            BinkSetError("Out of memory.");
            return NULL;
        }
        // orig :14416-14430 (7 rings)
        // Highest-1-second rate (orig sub_10008EF0 :14991): max bytes in any
        // `fps`-frame window over the keyframe-offset index -> +244 (u[61]),
        // argmax index -> +248 (u[62]). +1E0 (u[120]) is seeded with the raw
        // value here (orig 100085D4) and rounded to 4096 inside
        // bink_compute_mem once the IO mode is known (orig 1000863A).
        if (bink->FrameOffsets && bink->NumFrames > 0) {
            u32 nf = bink->NumFrames;
            u32* fo = bink->FrameOffsets;
            u32 win = fps;
            u32 best = 0, bestI = 0;
            if ((s32)(nf - win) > 0) {
                for (u32 i = 0; i < nf - win; i++) {
                    u32 d = fo[i + win] - fo[i];
                    if (d > best) { best = d; bestI = i; }
                }
            }
            if (!best)
                best = (u32)((unsigned long long)win * (fo[nf] - fo[0]) / nf);
            u[61] = best;                       // Highest1SecRate (+244)
            u[62] = bestI;                      // Highest1SecFrame (+248)
            u[120] = best;                      // IO size seed (+1E0)
        }
    }
    // Initialize audio decoders for each track — store in global state (BINKSTRUCT layout mismatch)
    if (bink->NumTracks > 0) {
        // Reset waveOut for new video
        if (g_waveOut) {
            bink_audio_output_close();
        }
        int si = audio_state_add(bink);
        if (si >= 0) {
            u32 nt = bink->NumTracks;
            // Byte counts stay u32 arithmetic (matching bink_malloc's u32
            // parameter): a mutated nt of 0x84000001 truncates 4*nt to
            // 268435460 like orig's `4 * _DWORD` multiply, and the memsets
            // below must use that same truncated length — the old
            // sizeof()-based size_t math asked for 8.8GB here and walked
            // off the allocation.
            u32 ptrBytes = nt * 8;    // void* arrays (x64)
            u32 wordBytes = nt * 4;   // u32 arrays
            g_audioState[si].numTracks = nt;
            // Per-track decoder/buffer objects are created lazily by
            // audio_state_ensure_track() on first use — orig's BinkOpen
            // only prepares the selected track (:14561-14653), so the old
            // eager O(nt) loop faulted (memset of a NULL 4MB buffer) and
            // spun for seconds on mutated NumTracks.
            g_audioState[si].decoders = (void**)bink_malloc(ptrBytes);
            g_audioState[si].buffers = (u8**)bink_malloc(ptrBytes);
            g_audioState[si].trackBytes = (u32*)bink_malloc(wordBytes);
            g_audioState[si].trackCaps = (u32*)bink_malloc(wordBytes);
            g_audioState[si].trackOut = (u32*)bink_malloc(wordBytes);
            g_audioState[si].trackTotal = (u32*)bink_malloc(wordBytes);
            if (g_audioState[si].decoders)
                memset(g_audioState[si].decoders, 0, ptrBytes);
            if (g_audioState[si].buffers)
                memset(g_audioState[si].buffers, 0, ptrBytes);
            if (g_audioState[si].trackBytes)
                memset(g_audioState[si].trackBytes, 0, wordBytes);
            if (g_audioState[si].trackCaps)
                memset(g_audioState[si].trackCaps, 0, wordBytes);
            if (g_audioState[si].trackOut)
                memset(g_audioState[si].trackOut, 0, wordBytes);
            if (g_audioState[si].trackTotal)
                memset(g_audioState[si].trackTotal, 0, wordBytes);

            if (g_binkLog) {
                BINK_LOG( "BinkOpen: %u audio tracks found\n", bink->NumTracks);
                BINK_FFLUSH();
            }
        }
    }

    // Initialize video decoder
    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)bink_malloc(sizeof(BINKVIDEODECODER));
    if (dec) {
        memset(dec, 0, sizeof(BINKVIDEODECODER));
        if (bink_video_decoder_init(dec, (int)bink_native_w(bink), (int)bink_native_h(bink), bink->FrameRate, bink->FrameRateDiv)) {
            // Orig carves the frame index out of the SAME pool block as the
            // bundle records — BINKSTRUCT(0x3A0) | records (bump) | index — so
            // the table lives at pool+bump (div_0025: handle+0x3A0+19056 =
            // handle+0x4E10 = fo). Park ours there too when it fits the pool
            // tail: a runaway RUN fill then overruns into FrameOffsets exactly
            // like orig (div_0025's 3619-byte 0x05 fill starts at RUN data
            // bump-3392, smashes every entry -> goto100 seeks 0x05050504 ->
            // short read -> sticky latch -> doC=1). An index bigger than the
            // tail keeps its own allocation (div_0012/div_0020, open-class).
            if (bink->FrameOffsets && !bink->useFFmpeg) {
                u32 cap = bink_index_cap(((u32*)bink)[59]);
                u32 tail = dec->bundlePoolTotal - dec->bundlePoolBump;
                int moved = 0;
                if (cap && cap <= tail) {
                    u8* dst = dec->bundleData + dec->bundlePoolBump;
                    memcpy(dst, bink->FrameOffsets, cap);
                    bink_free(bink->FrameOffsets);
                    bink->FrameOffsets = (u32*)dst;
                    ((u32*)bink)[67] = (u32)(uintptr_t)dst;
                    moved = 1;
                }
                if (g_binkLog) {
                    BINK_LOG("pool: data=%p bump=%u total=%u fo=%p cap=%u moved=%d\n",
                             (void*)dec->bundleData, dec->bundlePoolBump, dec->bundlePoolTotal,
                             (void*)bink->FrameOffsets, cap, moved);
                    BINK_FFLUSH();
                }
            }
            // Header Flags bit 0x100000 = alpha plane present (orig
            // BINK+32 & 0x100000 -> alpha buffer alloc at :14496; FFmpeg
            // BINK_FLAG_ALPHA). Alpha plane is full-resolution like Y.
            dec->hasAlpha = !!(bink->BinkType & 0x100000);
            // Grayscale: orig ExpandBink :9119 skips U/V decode when bit 0x20000
            // (BINKGRAYSCALE); file encodes only the Y plane.
            dec->isGrayscale = !!(bink->BinkType & BINKGRAYSCALE);
            // BIKf/BIKg/BIKh (container ORs from the MARKER): old frame format
            // (0x8000) — no Y size-prefix/size-jump; f/g (0x10000) also read
            // Y,U,V instead of Y,V,U (FFmpeg swap_planes = version >= 'h').
            // Color values carry the pre-'i' sign-extend bias for all three.
            dec->oldFrameFormat = !!(bink->BinkType & 0x8000);
            dec->swapPlanes = !(bink->BinkType & 0x10000);
            dec->oldColors = dec->oldFrameFormat;
            if (dec->hasAlpha) {
                int ySize = dec->yStride * ((dec->height + 7) & ~7) + 4096;
                dec->aPlane = (u8*)bink_malloc(ySize);
                dec->refA = (u8*)bink_malloc(ySize);
                if (dec->aPlane && dec->refA) {
                    memset(dec->aPlane, 128, ySize);
                    memset(dec->refA, 128, ySize);
                } else {
                    bink_free(dec->aPlane);
                    bink_free(dec->refA);
                    dec->aPlane = NULL;
                    dec->refA = NULL;
                    dec->hasAlpha = 0;
                }
            }
            bink->VideoDecoder = dec;
            bink->yStride = dec->yStride;
            bink->uvStride = dec->uvStride;
        } else {
            bink_free(dec);
        }
    }

    // orig 10008559-10008582 (BinkOpen): one contiguous Y|U|V block sized
    // from the PADDED dims (padW*padH + 2*(padW/2)*(padH/2)), allocated
    // BEFORE the ring/staging buffers and with NO initialization. +0xBC
    // remembers the block base (orig's plane table base) so close frees it
    // exactly once. padW/padH come from u[51]/u[52] (+0xCC/+0xD0) — the
    // header-based padded dims orig uses; the handle's Width/Height may
    // already be doubled by the scale-open modes (bink_container.c:317-320)
    // while the native frame stays undoubled.
    //
    // Initial content (orig measured via planedump + flush_all, 30/30
    // corpus points incl. seed): site2's bpopmalloc (fb = ySz+2*uvSz)
    // reuses the freed CRT env-copy chunk only when BOTH hold —
    // planeFb <= 1536 (the stale chunk's usable cap; 4608 already lands
    // zeroed) and the site1 handle block H sits outside the "new heap
    // segment" middle band (H <= 65536, fits the current segment, or
    // H > 16MB, large path with its own VirtualAlloc — the active
    // segment never switches). H in (65536, 16MB] flips the segment and
    // the plane comes from fresh zeroed pages. The split returns the
    // env block starting at offset 64 (GetEnvironmentStringsA()+64,
    // NUL-separated, x86-adjusted view); the skip-decode copy path
    // (truncated files like s15_*) blits this content verbatim, so fill
    // both cases explicitly instead of trusting our heap's own
    // (different) garbage.
    {
        u32 padW = ((u32*)bink)[51];
        u32 padH = ((u32*)bink)[52];
        if (padW > 0 && padH > 0) {
            u32 ySz = padW * padH;
            u32 uvSz = (padW >> 1) * (padH >> 1);
            u32 planeFb = bink_plane_bytes(padW, padH);
            u32 fb = planeFb;
            // Orig site2: pushmalloc() accumulator then bpopmalloc(raw=fb)
            // does malloc(pool_tot + align16(fb)). Without alpha and with a
            // non-all-odd frame-index the accumulator already holds one fb
            // push, so the real request is ~2*fb (div_0006: 1.26GB -> 2.51GB
            // -> NULL -> LABEL_76 OOM). Match that size; planes still live
            // in the first fb bytes (raw portion is carved first).
            {
                BINKPOOL p; p.tot = 0;
                int alpha = !!(bink->BinkType & 0x100000u);
                if (alpha) bink_pool_push(&p, ySz);  // 4*cw*ch == padW*padH
                if (!bink_foffs_all_odd(bink)) {
                    if (alpha) bink_pool_push(&p, ySz);
                    bink_pool_push(&p, fb);
                }
                fb = p.tot + fb;
            }
            u8* block = (u8*)bink_malloc(fb);
            if (!block) {
                // orig 10008578/10008588: site2 bpopmalloc(fb) returned NULL
                // -> free handle -> LABEL_76 OOM. Huge mutated dims (div_0006
                // W=4325676 -> fb≈1.3GB) fail here; do not degrade.
                BinkClose(bink);
                BinkSetError("Out of memory.");
                return NULL;
            }
            // Only the raw fb portion (first original-fb bytes) is the plane
            // block; pool tail after it is unused by us. The usable extent is
            // the nominal plane clamped to the actual malloc request.
            {
                u32 fill = (planeFb <= fb) ? planeFb : fb;
                bink->PlaneBlockBytes = fill;
                // The pool accumulator can wrap u32 and make the malloc
                // request SMALLER than the nominal plane (div_0015: 2.15GB
                // plane, 12.8MB request). Orig leaves that block uninitialized
                // (fresh zero pages); never memset past what was allocated.
                // Hproxy = orig's site1 handle-block request (H) without the
                // dims term f(dims) (<= ~4096, thresholds have huge margins):
                // 17360 + align16(4*NumFrames2) + align16(12*NumTracks)
                // + 28*(FrameRate-15), all u32 like orig's _DWORD math (d15's
                // 12*NumTracks wraps to 805306380 exactly like orig's
                // measured H=805323792-80). Verified against measured flush1
                // requests: seed/d4/d11/d17/d27 -> 17504, d5 -> 139360,
                // d6 -> 168032, d10 -> 777312, d12 -> 154720, d7 -> 40911968.
                u32* u = (u32*)bink;
                u32 n2 = u[59] ? u[59] : bink->NumFrames;
                u32 hproxy = 17360u
                           + (((4u * n2) + 15u) & ~15u)
                           + (((12u * bink->NumTracks) + 15u) & ~15u)
                           + (28u * (u[147] - 15u));
                if (planeFb <= 1536u &&
                    !(hproxy > 65536u && hproxy <= 16777216u)) {
                    char* env = GetEnvironmentStringsA();
                    if (env) {
                        size_t elen = 0;
                        while (env[elen] || env[elen + 1]) elen++;
                        elen += 2;
                        if (elen >= 64u + (size_t)fill) memcpy(block, env + 64, fill);
                        else memset(block, 0, fill);
                        FreeEnvironmentStringsA(env);
                    } else {
                        memset(block, 0, fill);
                    }
                } else {
                    memset(block, 0, fill);
                }
            }
            ((u32*)bink)[0xBC / 4] = (u32)(uintptr_t)block;  // orig +0xBC
            bink->yStride = (int)padW;
            bink->uvStride = (int)(padW >> 1);
            bink->YPlane = block;
            /* orig's block layout is Y | V | U (verified by pattern
               injection: orig treats bytes [ySz..ySz+uvSz) as V while we
               used to put U there — U/V swap showed up only on the
               skip-decode copy path, decoded frames stay self-consistent
               on both sides). */
            bink->UPlane = block + ySz + uvSz;
            bink->VPlane = block + ySz;
        }
    }
    ((s32*)bink)[564/4] = 1;
    // orig 10008810..10008A62 (BinkOpen tail): pick the sound track, then hand
    // the handle's +0x2A8 block to the registered DEVOPEN so it can install
    // the sound-device vtable.
    //
    // Track pick (10008810..10008870) — NOT a scan for the 0x8000 gate bit:
    //   NumTracks == 0                    -> -1
    //   !(OpenFlags & 0x4000)             ->  0      (default: first track)
    //   OpenFlags & 0x4000, select == -1  -> -1      (BinkSetSoundTrack unset)
    //   OpenFlags & 0x4000, select != -1  -> index in TrackIDs, else -1
    //   g_soundTrackSelect ([1003A07C]) is then reset to -1 — one-shot.
    // Only after that is the 0x8000 gate bit tested on the *chosen* track
    // (10008892); a clear gate or a missing DEVOPEN falls through to
    // 10008A50, which forces playingtrack back to -1 when playingtracks is 0.
    //
    // playingtrack (-1) is what disables skip/catch-up and makes
    // BinkSetVolume/Pan/SetOnOff no-ops, so noaudio must get -1 (not 0).
    {
        s32 sel;
        u32 ntracks = bink->NumTracks;
        if (ntracks == 0) {
            sel = -1;                                   // orig 1000881C
        } else if ((bink->OpenFlags & 0x4000u) == 0) {
            sel = 0;                                    // orig 1000886A
        } else if (g_soundTrackSelect == -1) {
            sel = -1;                                   // orig 1000883B
        } else {
            u32 i;
            sel = -1;                                   // orig 1000885F
            for (i = 0; i < ntracks; ++i) {             // orig 10008849
                if (bink->TrackIDs && bink->TrackIDs[i] == (u32)g_soundTrackSelect) {
                    sel = (s32)i;
                    break;
                }
            }
        }
        g_soundTrackSelect = -1;                        // orig 10008870
        ((s32*)bink)[560/4] = 0;                        // playingtracks
        if (sel >= 0 && bink->TrackSizes &&
            (bink->TrackSizes[sel] & 0x8000u) && g_devOpen) {
            // TrackSizes[i] = (freq << 16) | (orig TrackTypes[i] >> 16). Orig's
            // own copy keeps the opposite order (freq in the LOW 16), which is
            // why orig tests bit 31 for the gate and reads freq from bits 0-15;
            // in OUR layout the gate is the 0x8000 flag bit and freq is the
            // high half. Orig's track-type bits 28..31 land on our flags
            // 0x1000/0x2000/0x4000/0x8000. DEVOPEN args from orig
            // 100088FA..10008922:
            //   freq     = packed & 0xFFFF                (orig low half)
            //   bits     = ((packed >> 30) & 1) * 8 + 8   (orig bit 30)
            //   channels = ((packed >> 29) & 1) + 1       (orig bit 29)
            u32 packed = bink->TrackSizes[sel];
            u32 freq   = packed >> 16;
            u32 flags  = packed & 0xFFFFu;
            u32 bits   = (flags & 0x4000u) ? 16u : 8u;
            u32 chans  = ((flags & 0x2000u) ? 1u : 0u) + 1u;
            // orig 10008129..10008176 + 100088AA..100088EE: BINKFRAMERATE
            // (OpenFlags bit 0x1000) + BinkSetFrameRate override rescales
            // the sample rate so audio stays in sync with the new playback
            // speed. Formula: freq = freq * (fileDiv * scaledNum) /
            // (fileRate * scaledDen). Without an override scaledNum/Den =
            // fileRate/fileDiv and the ratio is 1 (no-op).
            {
                s32 scaledNum, scaledDen;
                if ((bink->OpenFlags & 0x1000u) && g_frameRateOverride != -1) {
                    scaledNum = g_frameRateOverride;    // orig 1000814D
                    scaledDen = g_frameRateDiv;         // orig 10008153
                    g_frameRateOverride = -1;           // orig 1000815E one-shot
                } else {
                    scaledNum = (s32)bink->FrameRate;   // orig 1000816A
                    scaledDen = (s32)bink->FrameRateDiv;// orig 10008170
                }
                if (scaledNum != 0 && scaledDen != 0 &&
                    bink->FrameRate && bink->FrameRateDiv) {
                    // 64-bit intermediate to avoid overflow on
                    // freq * fileDiv * scaledNum.
                    unsigned __int64 num =
                        (unsigned __int64)freq * bink->FrameRateDiv * (u32)scaledNum;
                    unsigned __int64 den =
                        (unsigned __int64)bink->FrameRate * (u32)scaledDen;
                    u32 rescaled = (u32)(num / den);
                    if (rescaled) freq = rescaled;       // orig 100088EC
                }
            }
            BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
            if (!freq) freq = 22050;
            if (g_devOpen(dev, freq, bits, chans, bink->OpenFlags, bink)) {
                g_soundOpenCount++;
                // orig 10008945..10008953: (orig bit 30 clear) -> 1, set -> 0.
                ((u32*)bink)[0x2A4/4] = (flags & 0x4000u) ? 0u : 1u;
                ((s32*)bink)[560/4] = 1;                // orig 10008959
                {
                    u32 cap = 0;
                    u32 v;
                    if (bink->TrackMaxSizes && (u32)sel < ntracks)
                        cap = bink->TrackMaxSizes[sel];
                    cap = (cap + 0xFFu) & ~0xFFu;
                    v = (u32)(((unsigned __int64)(2u * chans * freq) * 750u) / 1000u);
                    v &= ~3u;
                    if (v > cap) v = cap;
                    ((u32*)bink)[0x374/4] = v;
                }
            }
        }
        // orig 10008A50: the gate/devopen path falls through here when it
        // fails. playingtracks is still 0, so playingtrack is forced back to
        // -1 — a selected-but-unopenable track must not look "live".
        if (((s32*)bink)[560/4] == 0)
            ((s32*)bink)[492/4] = -1;                   // orig 10008A58
        else
            ((s32*)bink)[492/4] = sel;                  // orig 10008936
    }
    g_videoOnOff = 1;
    g_soundOnOff = 1;
    // orig twoframestime = 2 frames worth of time (for the skip threshold).
    // orig 1000877E-100087A9: the guard tests ONLY FrameRate, then does a
    // 32-bit `mul` (EDX:EAX = 2000 * FrameRateDiv) and a `div` by FrameRate.
    // A quotient wider than 32 bits raises STATUS_INTEGER_OVERFLOW
    // (C0000095) straight out of BinkOpen, so the 64-bit helper must not be
    // used here — reproduce the raw x86 sequence.
    if (bink->FrameRate) {
#if defined(_M_IX86)
        u32 fr = bink->FrameRate, frd = bink->FrameRateDiv, q = 0;
        __asm {
            mov eax, 2000
            mul frd              ; EDX:EAX = 2000 * FrameRateDiv
            div fr               ; EAX = EDX:EAX / FrameRate (raises C0000095)
            mov q, eax
        }
        bink->playTwoFramesTime = q;
#else
        bink->playTwoFramesTime = bink_mult64anddiv(2000, bink->FrameRateDiv, bink->FrameRate);
#endif
    } else
        bink->playTwoFramesTime = 2000;
    {
        u32 tail = 0;
        if (bink->FrameRate && bink->FrameRateDiv)
            tail = (3u * bink->FrameRate) / (4u * bink->FrameRateDiv);
        ((u32*)bink)[220] = bink->NumFrames - tail;
    }
    // --- orig IO section (hexrays :14667-14710): seed/align/ring/setup ---
    // u[120] (+1E0) already carries the sub_10008EF0 seed; align it through
    // the io vtable exactly like orig (lock dance is free before the bg
    // thread exists), then arm the streaming ring. compute_mem below
    // re-derives +14C/+150 from the same aligned value, so summary[27]/[28]
    // stay in lockstep with the live io.bufferSize (+60).
    {
        u32* u = (u32*)bink;
        u32 speed = 0;
        // orig (:14514-14533): both one-shot overrides sit BEFORE the
        // memory/file split, so a BINKFROMMEMORY open consumes them too.
        if ((flags & 0x1000000u) && g_ioSize != -1) {
            u[120] = (u32)g_ioSize;        // BinkSetIOSize one-shot override
            g_ioSize = -1;
        }
        if ((flags & 0x400000u) && g_simulateSpeed != -1) {
            speed = (u32)g_simulateSpeed;  // BinkSetSimulate one-shot
            g_simulateSpeed = -1;
        }
        if (flags & 0x4000000u) {
            // orig (:14534-14536): memory open points +264 at frame0 inside
            // the caller's buffer and jumps straight to LABEL_84 — the
            // align/ring/preload I/O section never runs (probe: +480 stays
            // the raw +244 seed, +332/+336 stay 0, +14C/+150 stay 0).
            u32 fo0 = (bink->FrameOffsets && bink->NumFrames)
                    ? (bink->FrameOffsets[0] & ~1u) : 0u;
            u[66] = (u32)(uintptr_t)(filename + fo0);
        } else {
            u[120] = bink->io.align(&bink->io, (int)u[120]);
            if (((flags & 0x2000u) != 0) ||
                u[120] >= 9u * (bink->FileSize - 8u) / 10u) {
                // Orig preload (hexrays :14690-14709): stage the payload tail
                // into +264 through setup(0,0)/read_block/close, then
                // sub_10008AF0 (:14793) serves every frame from that buffer.
                u32 off0 = (bink->FrameOffsets && bink->NumFrames)
                        ? (bink->FrameOffsets[0] & ~1u) : 0u;
                u32 tail = bink->FileSize - off0;      // orig +40 - off0 + 8
                u8* preload = bink_malloc(tail);
                flags |= 0x2000u;
                bink->BinkType |= 0x2000u;             // orig *(+32) |= 0x2000
                if (!preload) {
                    // orig 10008687/10008697: site3 bpopmalloc(tail) NULL ->
                    // free handle -> LABEL_76 OOM (hexrays :14711-14717).
                    // Garbage FrameOffsets[0] underflows tail (div_0008:
                    // fo0=0x5020B014 > FileSize -> tail≈2.75GB) — fail the
                    // open exactly like orig, do not degrade to direct IO.
                    BinkClose(bink);
                    BinkSetError("Out of memory.");
                    return NULL;
                }
                u[66] = (u32)(uintptr_t)preload;   // orig +264 staging buffer
                bink->io.setup(&bink->io, NULL, 0, bink->FileSize, (int)speed);
                bink->io.read_block(&bink->io, 0, (int8_t*)(intptr_t)off0,
                                    preload, tail);
                bink->io.close(&bink->io);         // orig (:14707)
                u[80] = 0;                         // orig +320 readBlockTime
            } else {
                // orig :14677 — the +260 staging buffer (LargestFrame bytes,
                // 7D50 pushmalloc) that sub_10008AF0 reads frames into;
                // allocated before the ring exactly like orig (7D50, then
                // 8AC0 for +476). sub_10008AF0 writes the WHOLE frame with no
                // LargestFrame cap, and orig's pool pads every block up to a
                // 32-byte multiple inside one combined ring+pool malloc — so a
                // LargestFrame a few bytes short still decodes. Size our block
                // for the largest real frame too. OOM must NOT degrade: orig's
                // single malloc drops staging AND ring together, every
                // sub_10008AF0 read then targets a NULL buffer and fails, so
                // latch past-EOF and let DoFrame's entry latch report return 1.
                // orig hexrays :14677 — sub_10007D50(v11 + 260, *(v11 + 232)),
                // i.e. the block is sized by hdr.LF (u[58] = LargestFrame)
                // ALONE: no scan of the frame index, no max() against the
                // frame deltas. So a corrupt index whose delta exceeds LF
                // overruns the staging block in orig too (div_0001/0013:
                // LF=22440 vs delta 27736/45492) — the overrun is the
                // behaviour we must reproduce, not defend against.
                u32 stsz = u[58];
                if (stsz) {
                    u8* st = bink_stage_alloc(stsz);
                    u[65] = (u32)(uintptr_t)st;
                }
                void* ring = bink_malloc(u[120]);
                u[119] = (u32)(uintptr_t)ring; // orig +476 ring pointer
                if (!ring) u[120] = 0;
                // readAhead: orig passes +40+8 = hdr.Size+8 = our FileSize.
                bink->io.setup(&bink->io, ring, u[120], bink->FileSize, (int)speed);
                if (stsz && !u[65])
                    bink->io.eofFlag = 1;   // orig staging==NULL -> reads fail
            }
        }
    }
    ((u32*)bink)[141] = 1;   // orig LABEL_84 (:14551) +564 set alongside twoframes
    // orig 100087BE-100087C8: sub_10008AF0(bink, 1) stages frame0 BEFORE the
    // ring prewarm. Preload/memory handles take the +264 branch (:14793) —
    // +260 aliases the payload, no io. A file-backed non-preload open does a
    // direct read_block from the still-empty ring into the +260 staging
    // buffer, walking filePos to FrameOffsets[1], so the prewarm refills
    // from there (open-time EOF threshold = offs[1] + ring capacity — 198748
    // on the fuzz corpus, not 180 + capacity). The bytes are KEPT: DoFrame
    // serves frame0 from +260 with no io, exactly like orig (the old
    // tmp+free copy made DoFrame re-read frame0 and hard-seek the ring).
    bink->stagedFrame = -1;
    bink_stage_frame(bink, 0, 1);
    if (g_binkLog) { BINK_LOG("DBG2: u120=%u staging=%p ring=%p preload=%p eof=%u filePos=%u readAhead=%u\n", ((u32*)bink)[120], (void*)(uintptr_t)((u32*)bink)[65], (void*)(uintptr_t)((u32*)bink)[119], (void*)(uintptr_t)((u32*)bink)[66], bink->io.eofFlag, bink->io.filePos, bink->io.readAhead); BINK_FFLUSH(); }
    ((u32*)bink)[146] = (u32)RADTimerRead() - openT0;
    // Orig LABEL_84 (:14554-14560): synchronous ring prewarm, sampled after
    // the open time. Skipped when the payload is preloaded (+264 held) or
    // open-flag 0x200000 is set.
    if (!((u32*)bink)[66] && !(flags & 0x200000u) &&
        bink->io.prefetch(&bink->io)) {
        while (bink->io.prefetch(&bink->io)) {}
    }
    // HighestMemAmount (+568/u[142]): replay orig's push-pool accounting
    // (bink_malloc's running sum is overwritten by the exact value here).
    ((u32*)bink)[142] = bink_compute_mem(bink, flags);
    g_memOwner = NULL;   // HighestMemAmount tracks open-time buffers only
    // orig :14654-14666 — background thread gate + spawn. Skips only when
    // (NOTHREADEDIO or preloaded) AND no sound track is assigned; failure
    // unwinds through BinkClose exactly like orig (:14665).
    if (((((u32*)bink)[8] | flags) & 0x8000000u) || ((u32*)bink)[66]) {
        if (((s32*)bink)[492/4] == -1)
            return bink;
    }
    ((u32*)bink)[149] = 1;   // orig +596: running, closes with 0->wait->2
    ((u32*)bink)[64] = (u32)(uintptr_t)
        bink_thread_spawn(bink_bg_loop, (u32)(uintptr_t)bink, 0);
    if (!((u32*)bink)[64]) {
        ((u32*)bink)[149] = 0;
        BinkClose(bink);
        BinkSetError("Out of memory.");
        return NULL;
    }
    return bink;
}

HBINK __stdcall BinkOpenWithOptions(const char* filename, u32 flags, void* unused) {
    (void)unused;
    return BinkOpen(filename, flags);
}

void __stdcall BinkClose(HBINK bink) { LOG_ORD(16);
    if (g_binkLog) { BINK_LOG( "BinkClose(%p) NumTracks=%u AudioDecoders=%p useFFmpeg=%d\n",
        bink, bink ? bink->NumTracks : 0, bink ? (void*)bink->AudioDecoders : NULL, bink ? bink->useFFmpeg : 0); BINK_FFLUSH(); }
    if (!bink) { return; }
    if (g_memOwner == bink) g_memOwner = NULL;   // stop attributing allocs


    BinkPause(bink, 1);

    // orig :16001-16008 — +596 stop/ack handshake (was the local
    // BackgroundThread +0x3C flag, which orig never used for this), then
    // orig sub_1000B4C0: CloseHandle + free of the +256 spawn package.
    if (((u32*)bink)[149] == 1) {
        ((u32*)bink)[149] = 0;
        while (((u32*)bink)[149] == 0) Sleep(1);
    }
    if (((u32*)bink)[64]) {
        bink_thread_free((void*)(uintptr_t)((u32*)bink)[64]);
        ((u32*)bink)[64] = 0;
    }

#ifdef USE_FFMPEG
    if (bink->useFFmpeg && bink->VideoDecoder) {
        bink_ffmpeg_close((int)(intptr_t)bink->VideoDecoder);
        bink->VideoDecoder = NULL;
    }
#endif

    // Free audio from global state
    audio_state_remove(bink);


    bink_container_close(bink);

    // The open-time Y|U|V block (+0xBC) is freed once here. Publication may
    // have transferred pointers INTO the block to dec->pubY/pubU/pubV
    // (binkw32.c:3198) — clear those first so decoder_free doesn't free an
    // interior pointer, then null the publication fields when they still
    // reference the block.
    if (((u32*)bink)[0xBC / 4]) {
        u8* blk = (u8*)(uintptr_t)((u32*)bink)[0xBC / 4];
        u32 padW = ((u32*)bink)[51];   // +0xCC header-based padded width
        u32 padH = ((u32*)bink)[52];   // +0xD0 header-based padded height
        // Bound by what open actually made usable, not the nominal plane:
        // a wrapped pool request can leave the block smaller (div_0015).
        u32 pb = bink->PlaneBlockBytes;
        if (!pb) pb = bink_plane_bytes(padW, padH);
        u8* bend = blk + pb;
        if (bink->VideoDecoder) {
            BINKVIDEODECODER* d = (BINKVIDEODECODER*)bink->VideoDecoder;
            if (d->pubY >= blk && d->pubY < bend) d->pubY = NULL;
            if (d->pubU >= blk && d->pubU < bend) d->pubU = NULL;
            if (d->pubV >= blk && d->pubV < bend) d->pubV = NULL;
        }
        if (bink->YPlane >= blk && bink->YPlane < bend) {
            bink->YPlane = NULL;
            bink->UPlane = NULL;
            bink->VPlane = NULL;
        }
        bink_free(blk);
        ((u32*)bink)[0xBC / 4] = 0;
    }

    // orig batch-alloc ties the7 realtime rings (+608..+632) to the handle
    // block freed at :16031; free our single ring block via u[152] (base).
    if (((u32*)bink)[152]) {
        bink_free((void*)(uintptr_t)((u32*)bink)[152]);
        ((u32*)bink)[152] = 0;
    }

    // Pointer publication: the fields may alias decoder-owned planes (or the
    // transferred pub* buffers) — those are released by decoder_free below.
    if (!bink->useFFmpeg && bink->VideoDecoder) {
        BINKVIDEODECODER* d = (BINKVIDEODECODER*)bink->VideoDecoder;
        if (bink->YPlane && (bink->YPlane == d->yPlane || bink->YPlane == d->refY || bink->YPlane == d->pubY)) bink->YPlane = NULL;
        if (bink->UPlane && (bink->UPlane == d->uPlane || bink->UPlane == d->refU || bink->UPlane == d->pubU)) bink->UPlane = NULL;
        if (bink->VPlane && (bink->VPlane == d->vPlane || bink->VPlane == d->refV || bink->VPlane == d->pubV)) bink->VPlane = NULL;
    }
    if (bink->YPlane) { bink_free(bink->YPlane); bink->YPlane = NULL; }
    if (bink->UPlane) { bink_free(bink->UPlane); bink->UPlane = NULL; }
    if (bink->VPlane) { bink_free(bink->VPlane); bink->VPlane = NULL; }

    if (bink->VideoDecoder) {
        bink_video_decoder_free((BINKVIDEODECODER*)bink->VideoDecoder);
        bink_free(bink->VideoDecoder);
        bink->VideoDecoder = NULL;
    }

    // Close the sound device. orig 1000A337: only when playingtrack != -1,
    // and only through the handle's slot 7 (1000A347).
    {
        s32* raw = (s32*)bink;
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (raw[492/4] != -1 && dev->close) dev->close(dev);
    }

    // +260 staging (bink_stage_alloc, VirtualAlloc) is released inside
    // bink_container_close — it runs above and is the one place that knows
    // whether u[65] is our own region or an interior +264 pointer.

    memset(bink, 0, 0x3A0);
    bink_free(bink);
}

// ============================================================================
// Core API: Video decoding
// ============================================================================

// ============================================================================
// Deblocking filter — smooth 8x8 block boundaries in YUV planes
// ============================================================================

static void deblock_plane(uint8_t* plane, int stride, int width, int height) {
    int pass, bx, by;
    int passes = g_binkConfig.deblock_passes;
    int base = g_binkConfig.deblock_thresh;
    for (pass = 0; pass < passes; pass++) {
        int thresh = base - pass * (base / passes);
        if (thresh < 3) thresh = 3;
        for (by = 0; by < height; by++) {
            for (bx = 8; bx < width; bx += 8) {
                int left  = plane[by * stride + bx - 1];
                int right = plane[by * stride + bx];
                int diff = right - left;
                if (diff < -thresh || diff > thresh) continue;
                int a = (left * 3 + right + 2) >> 2;
                int b = (left + right * 3 + 2) >> 2;
                plane[by * stride + bx - 1] = (uint8_t)a;
                plane[by * stride + bx]     = (uint8_t)b;
            }
        }
        for (by = 8; by < height; by += 8) {
            for (bx = 0; bx < width; bx++) {
                int top    = plane[(by - 1) * stride + bx];
                int bottom = plane[by * stride + bx];
                int diff = bottom - top;
                if (diff < -thresh || diff > thresh) continue;
                int a = (top * 3 + bottom + 2) >> 2;
                int b = (top + bottom * 3 + 2) >> 2;
                plane[(by - 1) * stride + bx] = (uint8_t)a;
                plane[by * stride + bx]       = (uint8_t)b;
            }
        }
    }
}

static s32 bink_do_frame_impl(HBINK bink);

// ============================================================================
// Playtime / pacing machinery (matches orig binkread.c).
// Orig field offsets (verified from BINKSTRUCT layout):
//   u[128]=playedframes(+512)  u[129]=firstframetime(+516)
//   b[218]=skippedblits(+872)  b[219]=soundskips(+876)
//   Paused(+56)
// ============================================================================

// 64-bit (a*b)/c without overflow (orig mult64anddiv). *1000 happens inside a.
static u32 bink_mult64anddiv(u32 a, u32 b, u32 c) {
    if (c == 0) return 0;
    return (u32)(((unsigned __int64)a * b) / c);
}

static BINK_NOINLINE void bink_inittimer(HBINK bink) {
    // orig: if startsynctime==0, set startsynctime=now, startsyncframe=playedframes-1
    if (bink->playSyncTime == 0) {
        bink->playSyncTime = (u32)RADTimerRead();
        bink->playSyncFrame = ((u32*)bink)[128] - 1;
        bink->playPausedDiff = 0;
        BINK_LOG("inittimer syncT=%u syncF=%u played=%u\n",
                 bink->playSyncTime, bink->playSyncFrame, ((u32*)bink)[128]);
    }
}

static BINK_NOINLINE void bink_resettimer(HBINK bink) {
    bink->playSyncTime = 0;
    bink->playSyncFrame = ((u32*)bink)[128];
    bink->playPausedDiff = 0;
    BINK_LOG("resettimer syncF=%u played=%u\n",
             bink->playSyncFrame, ((u32*)bink)[128]);
}

static void bink_timeblitframe(HBINK bink, u32 timer) {
    u32* u = (u32*)bink;
    // orig sub_1000A110: startblittime at +524 (u[131]); 0 = inactive.
    // Armed at end of BinkDoFrame, flushed into TotalBlitTime (+580/u[145])
    // by the next API call (NextFrame/Wait/Pause/GetSummary/GetRealtime).
    if (u[131]) {
        u[145] += timer - u[131];   // timeblit total (+580)
        u[131] = 0;
    }
}

// orig sub_1000A530 (:16090) — slowest-frame tracking. Measures the elapsed
// time from the pending DoFrame-entry stamp (+540/u[135], armed in BinkDoFrame)
// to `now`, then rotates it into the two slowest-frame slots. Strict '>' on both
// comparisons. a1[3] == FrameNum. Called from Wait/Pause/GetSummary/GetRealtime
// (NOT NextFrame).
static void bink_slowest_frame(HBINK bink, u32 now) {
    u32* u = (u32*)bink;
    u32 armed = u[135];
    if (!armed) return;
    u32 delta = now - armed;
    u32 slow1 = u[136];              // SlowestFrameTime (+544)
    u[135] = 0;
    if (delta <= slow1) {
        if (delta > u[138]) {        // Slowest2FrameTime (+552)
            u[138] = delta;
            u[139] = u[3];           // Slowest2FrameNum (+556) = FrameNum
        }
    } else {
        u[138] = slow1;              // demote old slow1 -> slow2
        u[139] = u[137];             // SlowestFrameNum (+548)
        u[136] = delta;
        u[137] = u[3];
    }
}

// orig shouldskip(bink, onlyreportskip) binkread.c:2665. Returns 1 if this
// frame is late enough to skip. onlyreportskip=1 (BINKNOSKIP / last frame)
// evaluates the timing but leaves skipped_status_this_frame untouched and
// does not count skippedblits.
static s32 bink_shouldskip(HBINK bink, s32 onlyreportskip) {
    u32* u = (u32*)bink;
    s32 timer = 0, waittime = 0, curtime = 0;

    bink_inittimer(bink);

    if (bink->FrameRate == 0)
        goto noskip;

    timer = (s32)RADTimerRead();
    waittime = (s32)bink_mult64anddiv((u[128] - bink->playSyncFrame) * 1000,
                                      bink->FrameRateDiv, bink->FrameRate);
    curtime = timer - (s32)bink->playSyncTime;
    curtime -= waittime;

    if (curtime > (s32)bink->playTwoFramesTime) {
        // binkw32_1.0q hexrays:15141-15191 has NO skipped_in_a_row cap and no
        // playingtracks==0 timer-reset branch (both are source-only) — once
        // late, the frame is skipped every time until it catches up.
        BINK_LOG("skip fr=%d played=%u syncT=%u syncF=%u wait=%d cur=%d thr=%d\n",
                 bink->FrameNum, u[128], bink->playSyncTime, bink->playSyncFrame,
                 (int)waittime, (int)curtime, (int)bink->playTwoFramesTime);
        if (!onlyreportskip) {
            bink->playSkipStatus = 2;   // 2=skip
            u[218] += 1;                // skippedblits
        }
        return 1;
    }

noskip:
    BINK_LOG("pass fr=%d played=%u syncT=%u syncF=%u wait=%d cur=%d thr=%d\n",
             bink->FrameNum, u[128], bink->playSyncTime, bink->playSyncFrame,
             (int)waittime, (int)curtime, (int)bink->playTwoFramesTime);
    bink->playSkipStatus = 1;   // 1=no skip
    return 0;
}

static BINK_NOINLINE void bink_do_frame_stats(HBINK bink, u32 t0) {
    u32* u = (u32*)bink;
    bink->LastFrameNum = (u32)bink->LastDecoded + 1;
    u[128] += 1;    // playedframes
    // NOTE: u[129] (+516, TotalTime anchor) is set once at open from the
    // DLL-load epoch (orig +516 = 71) — do NOT re-anchor on the first frame.
    bink_inittimer(bink);          // orig calls inittimer after ++playedframes
    // NOTE: u[142] (+568) is HighestMemAmount (totalmem accumulator), not
    // startblittime — do not touch it here. startblittime lives at u[131] (+524)
    // and is armed by BinkDoFrame after decode.
    (void)t0;
}

s32 __stdcall BinkDoFrame(HBINK bink) { LOG_ORD(20);
    if (g_binkLog && bink) { BINK_LOG("BinkDoFrame enter F=%d LD=%d\n", (int)bink->FrameNum, (int)bink->LastDecoded); BINK_FFLUSH(); }
    if (!bink) return 0;
    // NOTE: the u[130]/u[135] stamps (+520/+540), the prefetchFlag latch and
    // the realtime ring snapshot live inside bink_do_frame_impl behind its
    // "already decoded" gate — mirrors orig :15669-15673/:15705 (a redundant
    // BinkDoFrame does not re-stamp).
    // orig binkread.c:1282 — DoFrame ONLY clears the flag; the skip decision is
    // made inside BinkCopyToBuffer (binkread.c:2840), so a late frame still
    // decodes but is not blitted and the last shown frame freezes.
    bink->playSkipStatus = 0;
    s32 r = bink_do_frame_impl(bink);      // always decode; skip only freezes blit
    // orig BinkDoFrame tail (:15818): arm startblittime (+524/u[131]) = now.
    // Flushed into TotalBlitTime by the next API call (bink_timeblitframe).
    if (r == 0)
        ((u32*)bink)[131] = (u32)RADTimerRead();
    return r;
}

// orig :15673-15686 — push the current cumulative counters into the7
// realtime rings (u[152..158], u[150] = fps dwords each, newest at [0]):
// shift each ring one slot toward higher indices by u[151] bytes (=4*fps-4),
// then store the fresh sample at [0]. Ring order follows orig's push order:
// +520 DoFrame stamp, +572 VideoDecomp, +576 AudioDecomp, +580 BlitTime,
// io+48 ReadTime, io+52 IdleRead, io+56 BackRead.
static BINK_NOINLINE void bink_realtime_rings_snapshot(HBINK bink, u32 t0) {
    u32* u = (u32*)bink;
    u32* rr[7];
    u32 vals[7];
    int i;
    rr[0] = (u32*)(uintptr_t)u[152]; vals[0] = t0;
    rr[1] = (u32*)(uintptr_t)u[154]; vals[1] = u[143];
    rr[2] = (u32*)(uintptr_t)u[153]; vals[2] = u[144];
    rr[3] = (u32*)(uintptr_t)u[155]; vals[3] = u[145];
    rr[4] = (u32*)(uintptr_t)u[156]; vals[4] = u[80];
    rr[5] = (u32*)(uintptr_t)u[157]; vals[5] = u[81];
    rr[6] = (u32*)(uintptr_t)u[158]; vals[6] = u[82];
    for (i = 0; i < 7; i++) {
        if (!rr[i]) continue;
        memmove(rr[i] + 1, rr[i], u[151]);
        rr[i][0] = vals[i];
    }
}

// Decode frame at bink->FrameNum (native path). Also used by BinkGoto
// catch-up. Sets bink->LastDecoded on success.
static s32 bink_do_frame_impl(HBINK bink) {
    u32 t0;
    u32* uu;
    if (!bink) return 0;
    if (g_binkLog) { BINK_LOG("DFenter: F=%d LD=%d\n", bink->FrameNum, bink->LastDecoded); BINK_FFLUSH(); }
    // orig gate (BinkDoFrame :15669): a1[160] != a1[3] — everything below runs
    // only for a frame that was not decoded yet (orig's u[160] bookkeeping is
    // our LastDecoded; both are written together at decode completion).
    if (bink->LastDecoded == (s32)bink->FrameNum) {
        if (g_binkLog) { BINK_LOG("DFgate: already decoded F=%d\n", bink->FrameNum); BINK_FFLUSH(); }
        return 0;
    }
    t0 = (u32)RADTimerRead();
    uu = (u32*)bink;
    // orig :15672/:15705 — DoFrame entry stamp (+520) and the slowest-frame
    // "pending start" (+540) that A530 measures against.
    uu[130] = t0;
    uu[135] = t0;
    // orig :15671 — latch: bg prefetch during the decode window counts as
    // BackReadTime (io+56), not IdleReadTime (io+52).
    bink->io.prefetchFlag = 1;
    bink_realtime_rings_snapshot(bink, t0);
    // orig 10009D7E-10009D92: entry latch — a past-EOF read anywhere earlier
    // (bg prefetch, NextFrame/Goto-time frame read) latches ReadError, and
    // DoFrame then reports it as return 1. The latch path leaves prefetchFlag
    // set and skips the u[45]/stats/FrameNum tail — the last decoded frame
    // stays current, which is what GetRects must still serve (orig cutA:
    // doC=1, rects from the pre-error frame).
    if (bink->io.eofFlag)
        bink->ReadError = 1;
    if (bink->ReadError) {
        if (g_binkLog) { BINK_LOG("DBG3: ReadError eof=%u filePos=%u readAhead=%u staged=%d\n", bink->io.eofFlag, bink->io.filePos, bink->io.readAhead, bink->stagedFrame); BINK_FFLUSH(); }
        return 1;
    }

    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)bink->VideoDecoder;
    if (g_binkLog) {
        BINK_LOG( "DF:%p F=%d N=%u useFFmpeg=%d\n", dec, bink->FrameNum, bink->NumFrames, bink->useFFmpeg);
        BINK_FFLUSH();
    }
#ifdef USE_FFMPEG
    if (bink->useFFmpeg) {
        // FFmpeg mode — decode frame via FFmpeg (runs even if dec is NULL)
        if (!bink->YPlane && bink->Width > 0 && bink->Height > 0) {
            int yS = ((bink->Width + 15) & ~15);
            int uvS = yS >> 1;
            int uvH = (bink->Height + 1) / 2;
            bink->yStride = yS;
            bink->uvStride = uvS;
            bink->YPlane = (u8*)bink_malloc(yS * bink->Height + 4096);
            bink->UPlane = (u8*)bink_malloc(uvS * uvH + 4096);
            bink->VPlane = (u8*)bink_malloc(uvS * uvH + 4096);
            if (bink->YPlane) memset(bink->YPlane, 128, yS * bink->Height);
            if (bink->UPlane) memset(bink->UPlane, 128, uvS * uvH);
            if (bink->VPlane) memset(bink->VPlane, 128, uvS * uvH);
        }
        int ffHandle = (int)(intptr_t)bink->VideoDecoder;
        bink_ffmpeg_decode(ffHandle, bink->YPlane, bink->UPlane, bink->VPlane,
                           bink->yStride, bink->uvStride, bink->Width, bink->Height);
        // FFmpeg mode has no per-block info → every cell of the frame is
        // dirty (map only exists when container_open ran).
        {
            u32* u = (u32*)bink;
            u8* m = (u8*)(uintptr_t)u[55];
            if (u[141] && !u[217] && m)
                memset(m, 1, bink_dirty_map_bytes(bink));
            u[45] = 0xFFFFFFFF;   // orig :15812 — GetRects count cache
        }
        bink->LastDecoded = (s32)bink->FrameNum;
        bink->FrameNum++;
        ((u32*)bink)[143] += (u32)RADTimerRead() - t0;
        bink_do_frame_stats(bink, t0);
        bink->io.prefetchFlag = 0;  // orig :15822 (tail of the decode gate)
        return 0;
    }
#endif
    if (dec) {
        // from-memory handles have no FileHandle (orig +116 stays 0) but
        // still serve frames — their +264 preload pointer feeds the same
        // staging-buffer branch below.
        if ((bink->FileHandle || (bink->OpenFlags & BINKFROMMEMORY)) &&
            bink->FrameOffsets && bink->FrameNum < (s32)bink->NumFrames) {
            u32 frameOffset = bink->FrameOffsets[bink->FrameNum] & 0xFFFFFFFE;
            u32 absOffset = frameOffset + bink->HandleBaseOffset;

            // Allocate Y/U/V planes if needed
            if (!bink->YPlane && bink->Width > 0 && bink->Height > 0) {
                u32 nW = bink_native_w(bink);
                u32 nH = bink_native_h(bink);
                int yS = ((nW + 15) & ~15);
                int uvS = yS >> 1;
                int uvH = (int)((nH + 1) / 2);
                bink->yStride = yS;
                bink->uvStride = uvS;
                bink->YPlane = (u8*)bink_malloc(yS * nH + 4096);
                bink->UPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                bink->VPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                if (bink->YPlane) memset(bink->YPlane, 128, yS * nH);
                if (bink->UPlane) memset(bink->UPlane, 128, uvS * uvH);
                if (bink->VPlane) memset(bink->VPlane, 128, uvS * uvH);
            }

            if (absOffset > 0) {
                u32 frameEnd = (bink->FrameNum + 1 < (s32)bink->NumFrames)
                    ? (bink->FrameOffsets[bink->FrameNum + 1] & 0xFFFFFFFE) + bink->HandleBaseOffset
                    : bink->FileSize;
                u32 frameSize = frameEnd - absOffset;
                // orig sub_10009BC0 consumes the +260 staged buffer with NO
                // frameSize range check at all (the range guard only protects
                // our own malloc+read fallback below); a corrupt index (d25:
                // absOffset past FileSize -> frameSize underflow) must still
                // reach the throttle wait + decode exactly like orig, or the
                // doC window collapses and the bg thread never gets to
                // prefetch-read the bogus position.
                int stagedHit = ((u32*)bink)[65] &&
                                bink->stagedFrame == (s32)bink->FrameNum;
                if (stagedHit ||
                    (frameSize > 0 && frameSize < 1024 * 1024)) {
                    u32 preload = ((u32*)bink)[66];
                    u8* frameBuf;
                    int frameOwned = 1;
                    if (((u32*)bink)[65] &&
                        bink->stagedFrame == (s32)bink->FrameNum) {
                        // orig sub_10008AF0 (:14793/:14800): DoFrame consumes
                        // the frame staged in +260 — no io at decode time
                        // (open/NextFrame/Goto did the read). Short reads
                        // latched eofFlag at stage time; the entry latch
                        // (:2972) turns that into return 1 before we get here.
                        frameBuf = (u8*)(uintptr_t)((u32*)bink)[65];
                        frameOwned = 0;
                    } else if (preload) {
                        // orig sub_10008AF0 (hexrays :14793): preloaded
                        // files hand back a pointer into the +264 staging
                        // buffer — no copy, no io traffic.
                        u32 off0 = bink->FrameOffsets[0] & ~1u;
                        frameBuf = (u8*)(uintptr_t)(preload +
                                                    (frameOffset - off0));
                        frameOwned = 0;
                    } else {
                        frameBuf = (u8*)bink_malloc(frameSize);
                    }
                    if (frameBuf) {
                        if (frameOwned) {
                        // orig sub_10008AF0 (hexrays :14800): the frame comes
                        // back through io->read_block(reserved=frameNum,
                        // seek=offset[n]&~1) — the ring path tallies +308
                        // prefetchedBytes / +316 readTimeTotal / +320
                        // readBlockTime itself, so the manual ReadFile
                        // accounting is gone (u[77]/u[79]/u[80] ARE those io
                        // fields since the +0x110 embed). seekPos is kept
                        // relative to the io base (+120) so a BinkSetFileOffset
                        // override still lands on absOffset.
                        DWORD got = bink->io.read_block(&bink->io, (int)bink->FrameNum,
                            (int8_t*)(intptr_t)(u32)(absOffset - bink->io.baseOffset),
                            frameBuf, frameSize);
                        // orig performs frame reads ahead of DoFrame
                        // (sub_10008AF0 from NextFrame/Goto) and only latches
                        // the short read at the next DoFrame entry; our read
                        // lands here instead, so re-check right after it: a
                        // truncated frame must never reach the decoder (no
                        // map clear, no audio decode, no LastDecoded) and
                        // DoFrame reports the read error as return 1.
                        if (got < frameSize) bink->io.eofFlag = 1;
                        if (bink->io.eofFlag) bink->ReadError = 1;
                        if (bink->ReadError) {
                            bink_free(frameBuf);
                            return 1;
                        }
                        }

                        u8* videoData = frameBuf;
                        u32 videoSize = frameSize;
                        int si = audio_state_find(bink);
                        u32 numAudioTracks = (si >= 0) ? g_audioState[si].numTracks : 0;
                        if (numAudioTracks > 0 && g_binkLog) {
                            BINK_LOG( "  AUDIO: si=%d tracks=%u g_waveOut=%p frame=%u\n",
                                si, numAudioTracks, (void*)(uintptr_t)g_waveOut, bink->FrameNum);
                            BINK_FFLUSH();
                        }
                        for (u32 t = 0; t < numAudioTracks; t++) {
                            if (g_audioState[si].trackBytes)
                                g_audioState[si].trackBytes[t] = 0;  // reset each frame
                            if (videoSize < 4) break;
                            u32 audioSize = *(u32*)videoData;
                            videoData += 4;
                            videoSize -= 4;
                            if (audioSize > videoSize) break;
                            if (g_binkLog && bink->FrameNum < 5) {
                                BINK_LOG( "  frame=%u audioSize=%u videoSize=%u\n", bink->FrameNum, audioSize, videoSize);
                                BINK_FFLUSH();
                            }
                            // Decode audio track from global state.
                            // Lazy per-track setup: orig's BinkOpen only
                            // prepares the selected track, so create this
                            // track's decoder/buffer on first use.
                            if (audioSize >= 8)
                                audio_state_ensure_track(si, bink, t);
                            if (g_audioState[si].decoders && g_audioState[si].decoders[t]) {
                                BINKAUDIO* audio = (BINKAUDIO*)g_audioState[si].decoders[t];
                                if (g_binkLog && audioSize > 0 && bink->FrameNum < 20) {
                                    BINK_LOG( "  audio[%d]: frame=%u size=%u first16=", t, bink->FrameNum, audioSize);
                                    for (int j = 0; j < 16 && j < (int)audioSize; j++)
                                        BINK_LOG( "%02x", videoData[j]);
                                    BINK_LOG( " sr=%d ch=%d dct=%d\n",
                                        audio->sampleRate, audio->channels, audio->useDct);
                                    BINK_FFLUSH();
                                }
                                if (audioSize >= 8) {
                                    int decoded = bink_audio_decode(audio, videoData + 4, audioSize - 4);
                                    // Store decoded PCM for BinkGetTrackData —
                                    // orig lazily decodes there (GetTrackData
                                    // :16810, sub_100289B0 per block) but our
                                    // decode is eager in DoFrame; the bytes
                                    // must be available to both consumers.
                                    // decoded = samples per channel (all blocks
                                    // in the packet; orig frame0 emits 18).
                                    int samplesPerChannel = decoded;
                                    int channels = audio->channels;
                                    s16* trackPcm = g_audioState[si].buffers ?
                                        (s16*)g_audioState[si].buffers[t] : NULL;
                                    u32 cap = g_audioState[si].trackCaps ?
                                        g_audioState[si].trackCaps[t] : g_audioState[si].bufSize;
                                    if (trackPcm) {
                                        // Clamp to per-track buffer capacity
                                        int maxSamples = (int)(cap / (channels * sizeof(s16)));
                                        if (samplesPerChannel > maxSamples)
                                            samplesPerChannel = maxSamples;
                                        // Duration cap: orig truncates the final
                                        // block so total PCM == track duration
                                        // (bik_1.0m frame19: 900 not 960 samples).
                                        if (g_audioState[si].trackTotal &&
                                            g_audioState[si].trackTotal[t] > 0 &&
                                            g_audioState[si].trackOut) {
                                            u32 already = g_audioState[si].trackOut[t];
                                            u32 total = g_audioState[si].trackTotal[t];
                                            if (already >= total) {
                                                samplesPerChannel = 0;
                                            } else if (already + (u32)samplesPerChannel > total) {
                                                samplesPerChannel = (int)(total - already);
                                            }
                                        }
                                        for (int s = 0; s < samplesPerChannel; s++) {
                                            for (int ch = 0; ch < channels; ch++) {
                                                float* plane = bink_audio_get_output(audio, ch);
                                                float sample = plane[s] * 32768.0f;
                                                // round-to-nearest-even —
                                                // BINK_RNE_F = CVTSS2SI on
                                                // the default FP rounding
                                                // mode; orig matches this,
                                                // not C truncation
                                                long r = BINK_RNE_F(sample);
                                                if (r > 32767) r = 32767;
                                                if (r < -32768) r = -32768;
                                                trackPcm[s * channels + ch] = (s16)r;
                                            }
                                        }
                                        if (g_audioState[si].trackBytes)
                                            g_audioState[si].trackBytes[t] = (u32)(samplesPerChannel * channels * sizeof(s16));
                                        if (g_audioState[si].trackOut)
                                            g_audioState[si].trackOut[t] += (u32)samplesPerChannel;
                                    }
                                    // The device itself is opened by the
                                    // DEVOPEN during BinkOpen (orig
                                    // 10008922); g_waveOut (winmm) / g_dsDev
                                    // (DirectSound) / g_milesDev (Miles) is the
                                    // "a sound system is live" switch here.
                                    // Output decoded audio to pending buffer
                                    // (suppressed during BinkGoto catch-up)
                                    if ((g_waveOut || g_dsDev || g_milesDev) &&
                                        !g_gotoAudioSuppress && trackPcm) {
                                        bink_audio_pending_write(trackPcm, samplesPerChannel);
                                    }
                                }
                            }
                            videoData += audioSize;
                            videoSize -= audioSize;
                        }

                        BINKBITSTREAM bs = {0};
                        bs.buffer = videoData;
                        bs.bufferRemaining = videoSize;
                        if (g_binkLog && bink->FrameNum <= 5) {
                            u32 h = 2166136261u, k;
                            const u8* pp = videoData;
                            for (k = 0; k < videoSize; k++) { h ^= pp[k]; h *= 16777619u; }
                            BINK_LOG("  BS F=%u size=%u fnv=%08X buf=%p first8=", bink->FrameNum,
                                videoSize, h, (void*)videoData);
                            for (k = 0; k < 8 && k < videoSize; k++) BINK_LOG("%02x", pp[k]);
                            BINK_LOG("\n"); BINK_FFLUSH();
                        }
                        int isKeyframe = bink->FrameOffsets ? (bink->FrameOffsets[bink->FrameNum] & 1) : 1;
                        /* Split timing: u[144] (+576) = audio, u[143] (+572)
                         * = video — matches orig BinkDoFrame :15816-15819.
                         * Audio decomp time is only accumulated when a sound
                         * system is present (+492 != -1), so noaudio reports
                         * TotalAudioDecompTime = 0 exactly like orig (the audio
                         * bytes are still decoded — abytes unchanged). */
                        u32* u = (u32*)bink;
                        u32 tAudio = (u32)RADTimerRead();
                        if (((s32*)bink)[492/4] != -1)
                            u[144] += tAudio - t0;
                        // orig :15783-15791 — dirty-rect map: clear before the
                        // video expand and hand it to the decoder (orig
                        // ExpandBink marks written blocks inside sub_10002860).
                        // Video-off (u[141]==0) freezes clear+marking like
                        // orig; u[217] (skipped status) suppresses only the
                        // clear. u[55]=map, u[56]=stride (cells/row).
                        u8* dmap = (u8*)(uintptr_t)u[55];
                        if (u[141] && !u[217] && dmap)
                            memset(dmap, 0, bink_dirty_map_bytes(bink));
                        dec->dirtyMap = (u[141] && dmap) ? dmap : NULL;
                        dec->dirtyStride = (int)u[56];
                        // Bound marking by the map allocation, not by the
                        // header height: a wrapped u32 map is smaller than
                        // (u[52]>>4) rows (see bink_dirty_map_rows).
                        dec->dirtyRows = bink_dirty_map_rows_i(bink);
                        // origref BinkDoFrame :9F61-9FA0 — pacing wait: one
                        // Sleep(1) when threaded IO left the ring under 75%
                        // full ((unread+1)*100/(available+1) < 75), yielding
                        // a timer tick so the bg thread prefetches before the
                        // decode. NOTHREADEDIO / preload / inRead skip it;
                        // single call, no recheck loop.
                        if (!(bink->OpenFlags & BINKNOTHREADEDIO) &&
                            !((u32*)bink)[66] && !bink->io.inReadFlag &&
                            (bink->io.unread + 1) * 100u /
                                (bink->io.available + 1) < 75)
                            Sleep(1);
                        bink_video_decoder_decode_frame(dec, &bs, isKeyframe);
                        dec->dirtyMap = NULL;
                        u32 tVideo = (u32)RADTimerRead();
                        u[143] += tVideo - tAudio;

                        int W = (int)bink_native_w(bink);
                        int H = (int)bink_native_h(bink);
                        int yS = dec->yStride;
                        int uvS = dec->uvStride;
                        int uvW = (W + 1) / 2, uvH = (H + 1) / 2;

                        if (g_binkConfig.deblocking) {
                            // Deblock rewrites pixels in place while the decoder's
                            // prev-frame refs must stay pristine, so keep the private
                            // stable buffers and publish by copy.
                            for (int y = 0; y < H; y++)
                                memcpy(bink->YPlane + y * yS, dec->yPlane + y * yS, W);
                            for (int y = 0; y < uvH; y++) {
                                memcpy(bink->UPlane + y * uvS, dec->uPlane + y * uvS, uvW);
                                memcpy(bink->VPlane + y * uvS, dec->vPlane + y * uvS, uvW);
                            }
                            deblock_plane(bink->YPlane, yS, W, H);
                            deblock_plane(bink->UPlane, uvS, uvW, uvH);
                            deblock_plane(bink->VPlane, uvS, uvW, uvH);
                        } else {
                            // orig BinkCopyToBuffer resolves the current plane set
                            // by index (param_1[param_1[0x2e]+0x2f]) instead of a
                            // per-frame full-frame copy; publish the pointers.
                            if (!dec->pubY) {
                                dec->pubY = bink->YPlane;
                                dec->pubU = bink->UPlane;
                                dec->pubV = bink->VPlane;
                            }
                            bink->YPlane = dec->yPlane;
                            bink->UPlane = dec->uPlane;
                            bink->VPlane = dec->vPlane;
                        }

                        bink->LastDecoded = (s32)bink->FrameNum;
                        if (frameOwned) bink_free(frameBuf);
                    }
                }
            }

        }
    } else {
        // The stub gray-fills bink->YPlane; when publication is live the
        // fields alias the decoder's current planes, so repoint them at the
        // transferred pub* buffers first (keeps prev-frame history intact
        // for a later Goto-back decode — matches pre-publication behavior).
        if (!bink->useFFmpeg && bink->VideoDecoder) {
            BINKVIDEODECODER* d = (BINKVIDEODECODER*)bink->VideoDecoder;
            if (d->pubY && (bink->YPlane == d->yPlane || bink->YPlane == d->refY)) bink->YPlane = d->pubY;
            if (d->pubU && (bink->UPlane == d->uPlane || bink->UPlane == d->refU)) bink->UPlane = d->pubU;
            if (d->pubV && (bink->VPlane == d->vPlane || bink->VPlane == d->refV)) bink->VPlane = d->pubV;
        }
        bink_video_decode_frame(bink);
        // The stub gray-fills the whole frame → every cell dirty (no block
        // info to mark with, same as the FFmpeg path above).
        {
            u32* u = (u32*)bink;
            u8* m = (u8*)(uintptr_t)u[55];
            if (u[141] && !u[217] && m)
                memset(m, 1, bink_dirty_map_bytes(bink));
        }
        bink->LastDecoded = (s32)bink->FrameNum;
        ((u32*)bink)[143] += (u32)RADTimerRead() - t0;
    }

    // orig 10008BB0 tail: call the device's service (slot0) so the waveOut
    // ring keeps flowing. Returns 0 when paused / no device / all blocks
    // busy — harmless either way; our eager path already refilled above.
    // In DirectSound mode the service mutates the shared pending-ring
    // pointers the bg flush thread reads, so it must run under audio_cs.
    if (((s32*)bink)[492/4] != -1) {               // playingtrack != -1
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (dev->service) {
            if (g_dsDev) { audio_cs_enter(); dev->service(dev); audio_cs_leave(); }
            else         { dev->service(dev); }
        }
    }
    // orig 10009D6C-10009F0E (BinkDoFrame tail, immediately after the
    // 10008BB0 device-service call above): on the success path orig reloads
    // the staged-frame pointer from +260 (u[65], loaded UNCHECKED at
    // 10009D72) and walks the per-track audio size list for NumTracks steps
    // — every step reads a u32 at [esi] (10009DB0) and advances 4+size
    // (10009DB8 + 10009F00) with NO bounds check whatsoever. Our own audio
    // loop above consumes the same bytes but IS guarded (videoSize checks,
    // the 1MB frame guard), so corrupt inputs never fault there: this
    // guard-free read is exactly the orig AV on div_0018 (wild u[65] from a
    // corrupt preload delta). Pure parity read — the loaded sizes feed
    // nothing here because the real audio work already happened above.
    // The bound test is orig's `test ecx,ecx / jle` at 10009DA5 — SIGNED,
    // so a corrupt NT with bit31 set (div_0015 NT=0x84000001) skips the
    // walk entirely instead of running 2.2G steps off the block.
    if ((s32)bink->NumTracks > 0) {
        u32* u = (u32*)bink;
        u32 ptr = u[65];
        if (ptr) {
            volatile u32 sink = 0;
            s32 t;
            for (t = 0; t < (s32)bink->NumTracks; t++) {
                u32 sz = *(const u32*)(uintptr_t)ptr;
                sink += sz;
                ptr += 4u + sz;
            }
            (void)sink;
        }
    }
    if (bink->LastDecoded == (s32)bink->FrameNum) bink_do_frame_stats(bink, t0);
    // orig :15812 — unconditional (every DoFrame, dataless frames included):
    // the GetRects rect-count cache must recompute from the current map.
    ((u32*)bink)[45] = 0xFFFFFFFF;
    bink->io.prefetchFlag = 0;          // orig :15822 (tail of the decode gate)
    return 0;
}

s32 __stdcall BinkDoFramePlane(HBINK bink, s32 plane) {
    if (!bink) return 0;
    return bink_video_decode_plane(bink, plane);
}

void __stdcall BinkNextFrame(HBINK bink) { LOG_ORD(33);
    if (!bink) return;
    // orig :15836/:15845 — wrap the advance in the prefetchFlag latch so bg
    // prefetch during the call counts as BackReadTime, not IdleReadTime.
    bink->io.prefetchFlag = 1;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:15838)
    bink->LastFrameNum = bink->FrameNum + 1;
    bink->FrameNum++;
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        bink->FrameNum = 0;
    }
    // orig :15844 — sub_10008AF0(a1, FrameNum): stage the frame the next
    // DoFrame will decode (the read sits inside the prefetchFlag window so
    // bg counts it as BackReadTime, exactly like orig).
    bink_stage_frame(bink, (u32)bink->FrameNum, 1);
    bink->io.prefetchFlag = 0;   // orig :15845
}

s32 __stdcall BinkWait(HBINK bink) { LOG_ORD(53);
    if (!bink) return 0;
    u32* u = (u32*)bink;
    if (((u[128] == 0) && !bink->Paused) || bink->ReadError)
        return 0;
    bink_inittimer(bink);
    // orig :16049 — pump pending audio (sub_10008BB0) when a sound track is
    // assigned, BEFORE the timer is sampled.
    if (((s32*)bink)[492/4] != -1)
        bink_audio_pending_flush();
    u32 timer = (u32)RADTimerRead();
    bink_timeblitframe(bink, timer);
    bink_slowest_frame(bink, timer);
    // orig :16058 — idle if paused, or a sound track is assigned but sound is
    // disabled (+560/u[140]==0): BinkSetSoundOnOff(0) clears +560 but leaves
    // +492 valid, so this must key off BOTH flags.
    if (bink->Paused || (((s32*)bink)[492/4] != -1 && u[140] == 0))
        return 1;   // idle
    if (bink->FrameRate == 0)
        return 0;
    s32 waittime = (s32)bink_mult64anddiv((u[128] - bink->playSyncFrame) * 1000,
                                          bink->FrameRateDiv, bink->FrameRate);
    s32 curtime = (s32)timer - (s32)bink->playSyncTime;
    curtime -= waittime;
    if (curtime >= 0) {
        // orig :16068 — resync only when the overrun exceeds ONE twoframes
        // (+536 == playTwoFramesTime) AND there is no sound track (+492 == -1).
        // Re-anchors to (now, played-1) directly; playPausedDiff is untouched.
        if (curtime > (s32)bink->playTwoFramesTime && ((s32*)bink)[492/4] == -1) {
            bink->playSyncTime = timer;
            bink->playSyncFrame = u[128] - 1;
        }
        return 0;
    }
    return 1;
}

s32 __stdcall BinkGoto(HBINK bink, s32 frame, s32 flags) { LOG_ORD(30);
    if (!bink) return 0;
    // orig :15959 — latch on entry; every exit path clears it
    // (:15967 LABEL_15 ×3, :15990 tail).
    bink->io.prefetchFlag = 1;
    // Original BinkGoto is 1-based: goto(N) positions so the next BinkDoFrame
    // decodes frame N-1. Verified against the original DLL (probes 2026-09-28):
    //   goto(1)->frame0, goto(2)->frame1; absolute (not relative), idempotent;
    //   frame > NumFrames clamps to NumFrames; frame < 1 infinite-loops the
    //   original (not replicated — we clamp to frame 0);
    //   returns 0 after catch-up, NumFrames when FrameNum already equals the
    //   target (repeat early-out, checked BEFORE the LastFrameNum write),
    //   garbage after BINKGOTOQUICK (we return 0);
    //   LastFrameNum (+16) = old FrameNum (+12) on entry otherwise;
    //   BINKGOTOQUICK positions only — no keyframe re-sync, LastDecoded (+640)
    //   stays stale (verified: +16 moved 10->1, +640 untouched).
    s32 target = frame - 1;
    if (target < 0) target = 0;
    if (bink->NumFrames > 0 && target >= (s32)bink->NumFrames)
        target = (s32)bink->NumFrames - 1;
    if (flags & 1) {  // BINKGOTOQUICK — orig :15963: 8AF0(clamped) stages target
        bink_stage_frame(bink, (u32)target, 1);   // 8AF0 always reads (no cache)
        bink->LastFrameNum = bink->FrameNum + 1;
        bink->FrameNum = (u32)target;
#ifdef USE_FFMPEG
        if (bink->useFFmpeg && bink->LastDecoded != target) {
            int ffHandle = (int)(intptr_t)bink->VideoDecoder;
            if (ffHandle > 0)
                bink_ffmpeg_seek(ffHandle, target);
        }
#endif
        bink->io.prefetchFlag = 0;   // orig :15967 (LABEL_15)
        return 0;
    }
    if ((s32)bink->FrameNum == target) {
        // orig :15970 early-out — no 8AF0: staged already holds target
        // (invariant staged == FrameNum), so no io either.
        bink->io.prefetchFlag = 0;   // orig :15967 (LABEL_15)
        return (s32)bink->NumFrames;
    }
    bink->LastFrameNum = bink->FrameNum + 1;
#ifdef USE_FFMPEG
    if (bink->useFFmpeg) {
        int ffHandle = (int)(intptr_t)bink->VideoDecoder;
        if (ffHandle > 0)
            bink_ffmpeg_seek(ffHandle, target);
        if (target > 0) bink->LastDecoded = target - 1;
        bink->FrameNum = (u32)target;
        bink->io.prefetchFlag = 0;   // orig :15967 (LABEL_15)
        return 0;
    }
#endif
    // orig :15972-15979 (hr_close.txt): keyframe re-sync — when going
    // backwards, or when the target's keyframe sits ahead of the current
    // position, 8AF0 stages the keyframe first (goto1's lr/unrd move IS
    // this read_block's hard seek; there is no separate goto seek). If the
    // keyframe IS the target we are done. Otherwise fall into the Do/Next
    // catch-up loop: every NextFrame stages the following frame, so goto
    // ends holding frame target in +260 with no explicit positioning.
    s32 ld = bink->LastDecoded;
    s32 kf = target;
    if (bink->FrameOffsets)
        while (kf > 0 && !(bink->FrameOffsets[kf] & 1)) kf--;
    s32 first;
    if (target < (s32)bink->FrameNum || kf > (s32)bink->FrameNum) {
        bink_stage_frame(bink, (u32)kf, 1);   // orig 8AF0(KeyFrame)
        bink->FrameNum = (u32)kf;             // 8AF0: FrameNum = v2+1
        if (kf == target) {
            bink->io.prefetchFlag = 0;   // orig :15967 (LABEL_15)
            return 0;
        }
        first = kf;
    } else {
        first = ld + 1;   // ld >= -1: continue from the last decoded frame
    }
    g_gotoAudioSuppress = 1;
    for (s32 k = first; k <= target - 1; k++) {
        bink->FrameNum = (u32)k;
        bink_stage_frame(bink, (u32)k, 0);   // cache: never re-read a held frame
        bink_do_frame_impl(bink);
    }
    g_gotoAudioSuppress = 0;
    bink->FrameNum = (u32)target;
    bink_stage_frame(bink, (u32)target, 0);  // orig's final NextFrame staged it
    bink->io.prefetchFlag = 0;          // orig :15990 (Goto tail)
    return 0;
}

s32 __stdcall BinkGetKeyFrame(HBINK bink, s32 frame, s32 flags) {
    if (!bink || !bink->FrameOffsets || bink->NumFrames == 0) return 0;
    // Original: 1-based in, 1-based out (keyframe index+1). Measured against the
    // original DLL (getkey_probe, ra2mdre00.bik — only keyframe = frame 0):
    //   PREV(0) = keyframe <= frame-1, none -> -1
    //   NEXT(1) = keyframe >= frame-1, none -> 0
    //   CLOSEST(2) = nearest by |kf - (frame-1)|
    //   NOTEQUAL(bit7) excludes the input frame when it IS a keyframe;
    //   not-found on that path returns 0 (e.g. gkf(1,128) = 0, gkf(1,129) = 0)
    //   gkf(0,0)=-1 gkf(0,1)=1 gkf(1,0)=1 gkf(2..,0)=1 gkf(2..,1)=0
    //   gkf(*,CLOSEST)=1 gkf(3580,*): frame > NumFrames clamps the scan range.
    s32 nf = (s32)bink->NumFrames;
    s32 f0 = frame - 1;
    s32 mode = flags & 3;
    int exclude = (flags & 128) != 0 && f0 >= 0 && f0 < nf &&
                  (bink->FrameOffsets[f0] & 1);
    if (mode == 1) {  // NEXT: at-or-after f0
        s32 start = exclude ? f0 + 1 : f0;
        if (start < 0) start = 0;
        for (s32 k = start; k < nf; k++)
            if (bink->FrameOffsets[k] & 1) return k + 1;
        return 0;
    }
    if (mode == 2) {  // CLOSEST
        s32 best = -1, bestd = 0;
        for (s32 k = 0; k < nf; k++) {
            if (exclude && k == f0) continue;
            if (!(bink->FrameOffsets[k] & 1)) continue;
            s32 d = k - f0;
            if (d < 0) d = -d;
            if (best < 0 || d < bestd) { best = k; bestd = d; }
        }
        if (best >= 0) return best + 1;
        return exclude ? 0 : -1;
    }
    // PREV (and undefined mode 3): at-or-before f0
    s32 start = exclude ? f0 - 1 : f0;
    if (start >= nf) start = nf - 1;
    for (s32 k = start; k >= 0; k--)
        if (bink->FrameOffsets[k] & 1) return k + 1;
    return exclude ? 0 : -1;
}

// ============================================================================
// Core API: Copy to buffer
// ============================================================================

// orig binkread.c:2840 "see if we should skip" — runs once per frame (guarded
// by skipped_status_this_frame==0) immediately before the blit, so a late
// frame decodes but never reaches the destination buffer. Returns 1 to
// suppress the blit. On the BINKNOSKIP / last-frame path the timing is still
// evaluated (so skipped_in_a_row advances) but the blit always happens and
// the caller reports 1.
static s32 bink_suppress_blit(HBINK bink, s32 flags, s32* ret) {
    // binkw32_1.0q hexrays:15124-15143 — the binary gates on a track being
    // ASSIGNED (sel/+492), NOT on playingtracks/soundon, and has no
    // FrameNum>=Frames clause (that is source-only, added later).
    if (((s32*)bink)[492 / 4] == -1        // no track assigned => no pacing
        || bink->FrameRate == 0 || bink->Paused
        || bink->playSkipStatus != 0)
        return 0;
    if ((flags & BINKNOSKIP) || (bink->OpenFlags & BINKNOSKIP)) {
        if (bink_shouldskip(bink, 1)) *ret = 1;
        return 0;
    }
    return bink_shouldskip(bink, 0);
}

s32 __stdcall BinkCopyToBuffer(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 flags) {
    LOG_ORD(18);
    s32 ret = 0;
    if (!bink || !buffer) return 0;
    BINK_LOG("CopyToBuffer bink=%p buf=%p pitch=%d h=%d x=%d y=%d flags=0x%08X surf=%d\n",
        (void*)bink, buffer, (int)pitch, (int)height, (int)x, (int)y,
        (unsigned)flags, (int)(flags & BINKSURFACEMASK));
    BINK_FFLUSH();
    // orig hexrays:15108 — latch io->prefetchFlag (+312 = io+40) for the whole
    // blit window: bg/main prefetch sampled while it is set accumulates into
    // prefetchTimeB (b[82]/+328 = TotalBackReadTime / backT), otherwise into
    // prefetchTimeA (idleT). Cleared on every exit (:15191, :15619).
    bink->io.prefetchFlag = 1;
    // orig (binkread.c:2811-2814): a skipped frame (playSkipStatus==2) is not
    // blitted — the last shown frame freezes — and CopyToBuffer returns 1.
    if (bink->playSkipStatus == 2) {
        bink->io.prefetchFlag = 0;
        return 1;
    }
    bink_audio_service(bink);
    if (bink_suppress_blit(bink, flags, &ret)) {
        bink->io.prefetchFlag = 0;
        return 1;
    }
    // orig :15109/:15206 — v8 = (OpenFlags & 0x70030000) | copy flags,
    // latched into +636 on the main path only (early-return skip/suppress
    // paths never reach the write). BinkGetRects reads u[159] & 0x70000000
    // as its rect scale factor — 0 for our surfaces, like orig with the
    // scale bits clear.
    ((u32*)bink)[159] = (bink->OpenFlags & 0x70030000u) | (u32)flags;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    // Close the blit-timer window BEFORE flushing audio: orig's TotalBlitTime
    // (+580) measures decode-end -> blit only, and orig's audio push is async,
    // so waveOut back-pressure must not land in blitT. (bink_timeblitframe is a
    // no-op if u[131] is already 0.)
    bink_timeblitframe(bink, (u32)RADTimerRead());
    bink_audio_pending_flush();  // Output audio AFTER video frame displayed
    bink->io.prefetchFlag = 0;   // orig :15619
    return ret;
}

s32 __stdcall BinkCopyToBufferRect(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 srcX, s32 srcY,
    s32 srcWidth, s32 srcHeight, s32 flags) {
    s32 ret = 0;
    if (!bink || !buffer) return 0;
    (void)srcX; (void)srcY; (void)srcWidth; (void)srcHeight;
    if (bink->playSkipStatus == 2)
        return 1;
    if (bink_suppress_blit(bink, flags, &ret))
        return 1;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    bink_timeblitframe(bink, (u32)RADTimerRead());
    bink_audio_pending_flush();
    return ret;
}

// ============================================================================
// BinkGetRects — dirty-rect count (orig :16263, sub_1000AC90 trim,
// sub_1000ADF0 split scoring)
//
// The dirty map (u[55], 1 byte per 16x16 cell, stride u[56]) is cleared and
// re-marked by bink_do_frame_impl around every video decode. GetRects trims
// the full frame to the bounding box of marked cells (AC90), then greedily
// splits the rect with the highest score (area - trimmed half areas, ADF0)
// until no split gains area or 8 rects are reached — orig caps at v9==7.
//
// The emitted rects are written back into handle byte52..179 (u[13..44],
// up to 8) exactly like orig; the count lands in u[45] (+0xB4). Our typed
// fields no longer live in that window (relocated to +0x2D4 in binkw32.h),
// so the handle carries orig's rect bytes verbatim — probe_rects/seqprobe
// compare them byte-for-byte against orig.
// ============================================================================
static int bink_rects_trim(const u8* map, int stride, const int in[4], int out[4]) {
    int cx0 = in[0] >> 4, cy0 = in[1] >> 4;
    int cw = in[2] >> 4, ch = in[3] >> 4;
    int minx = -1, maxx = -1, miny = -1, maxy = -1;
    for (int r = 0; r < ch; r++) {
        const u8* row = map + (cy0 + r) * stride + cx0;
        for (int c = 0; c < cw; c++) {
            if (!row[c]) continue;
            if (minx < 0 || c < minx) minx = c;
            if (c > maxx) maxx = c;
            if (miny < 0 || r < miny) miny = r;
            if (r > maxy) maxy = r;
        }
    }
    if (minx < 0) return 0;   // orig: empty → no write, return 0
    out[0] = (cx0 + minx) << 4;
    out[1] = (cy0 + miny) << 4;
    out[2] = (maxx - minx + 1) << 4;
    out[3] = (maxy - miny + 1) << 4;
    return 1;
}

static int bink_rects_score(int outA[4], int outB[4], const int in[4],
                            const u8* map, int stride) {
    int score = 0;
    if (in[2] >= 32) {
        int sx = ((in[2] / 2) + 15) & ~15;
        int a[4] = { in[0], in[1], sx, in[3] };
        int b[4] = { in[0] + sx, in[1], in[2] - sx, in[3] };
        int ra = bink_rects_trim(map, stride, a, outA);
        int rb = bink_rects_trim(map, stride, b, outB);
        // Tight-bbox invariant: every working rect is the trim of its own
        // dirty cells and the split lands strictly inside it, so both halves
        // are always non-empty and both trims always write.
        score = in[2] * in[3]
              - (ra ? outA[2] * outA[3] : 0)
              - (rb ? outB[2] * outB[3] : 0);
    }
    if (in[3] < 32) return score;
    {
        int sy = ((in[3] / 2) + 15) & ~15;
        int c[4] = { in[0], in[1], in[2], sy };
        int d[4] = { in[0], in[1] + sy, in[2], in[3] - sy };
        int hA[4] = { 0, 0, 0, 0 }, hB[4] = { 0, 0, 0, 0 };
        int rc = bink_rects_trim(map, stride, c, hA);
        int rd = bink_rects_trim(map, stride, d, hB);
        int hscore = in[2] * in[3]
                   - (rc ? hA[2] * hA[3] : 0)
                   - (rd ? hB[2] * hB[3] : 0);
        if (hscore > score) {
            outA[0] = hA[0]; outA[1] = hA[1]; outA[2] = hA[2]; outA[3] = hA[3];
            outB[0] = hB[0]; outB[1] = hB[1]; outB[2] = hB[2]; outB[3] = hB[3];
            score = hscore;
        }
    }
    return score;
}

s32 __stdcall BinkGetRects(HBINK bink, s32 flags) {
    if (!bink) return 0;
    u32* u = (u32*)bink;
    // orig :16263-16275 — flag gates run before the count cache.
    if (flags & 0x4000000) return 0;  // BINKFROMMEMORY: orig bails out
    if (!(flags & 0x80000) && !(u[8] & 0x80000) && u[217])
        return 0;                      // skipped-status gate
    if ((s32)u[45] != -1) return (s32)u[45];   // count cache
    const u8* map = (const u8*)(uintptr_t)u[55];
    int count = 0;
    int work[8][4], outA[8][4], outB[8][4], score[8];
    if (map) {
        int stride = (int)u[56];
        // The trim loop walks map rows, so its height must come from the
        // allocation's row count. u[52] alone overruns a wrapped dirty map
        // (h17: 166M rows vs 5.6M actually allocated). rows*16 stays in int
        // because rows_i caps at 0x07FFFFFF.
        int in[4] = { 0, 0, (int)u[51], bink_dirty_map_rows_i(bink) << 4 };
        count = bink_rects_trim(map, stride, in, work[0]);
        // orig :16296 — subdivision: greedy max-score split, capped at 8
        // rects (orig breaks when the pre-increment count was 7). Flag
        // 0x8000000 returns the plain bounding box (count 0 or 1).
        if (count && !(flags & 0x8000000)) {
            score[0] = bink_rects_score(outA[0], outB[0], work[0], map, stride);
            for (;;) {
                int best = -1, bestScore = 0;
                for (int i = 0; i < count; i++)
                    if (score[i] > bestScore) { bestScore = score[i]; best = i; }
                if (best < 0) break;
                int old = count;
                work[best][0] = outA[best][0]; work[best][1] = outA[best][1];
                work[best][2] = outA[best][2]; work[best][3] = outA[best][3];
                work[count][0] = outB[best][0]; work[count][1] = outB[best][1];
                work[count][2] = outB[best][2]; work[count][3] = outB[best][3];
                count++;
                if (old == 7) break;
                score[best] = bink_rects_score(outA[best], outB[best],
                                               work[best], map, stride);
                score[count - 1] = bink_rects_score(outA[count - 1],
                                                    outB[count - 1],
                                                    work[count - 1], map, stride);
            }
        }
    }
    u[45] = (u32)count;
    // orig :16391-16449 emit loop — write the working rects into the handle
    // rect area (+52, u[13..]) in min(x + (y<<16)) order (y-major, x
    // secondary; consumed entries key out at y=0x7FFFFFFF), scaled by
    // u[159]&0x70000000 and clamped against the unpadded W/H. Only `count`
    // slots are written; the rest of the area keeps its previous bytes
    // (orig leaves stale rects there too).
    if (count > 0) {
        u32* dst = u + 13;
        u32 scale = u[159] & 0x70000000u;
        for (int emitted = 0; emitted < count; emitted++) {
            int best = -1;
            unsigned bestKey = 2147418112u;   // orig v25 init (0x7FFF8000)
            for (int i = 0; i < count; i++) {
                int key = work[i][0] + (work[i][1] << 16);
                if ((unsigned)key < bestKey) { bestKey = (unsigned)key; best = i; }
            }
            if (best < 0) break;
            int x = work[best][0], y = work[best][1];
            int w = work[best][2], h = work[best][3];
            // orig scale cases (:16417-16459), verbatim:
            if (scale == 0x30000000u) { x *= 2; w *= 2; }
            else if (scale == 0x10000000u || scale == 0x20000000u) { y *= 2; h *= 2; }
            else if (scale == 0x40000000u || scale == 0x50000000u) {
                x *= 2; w *= 2; y *= 2; h *= 2;
            }
            // orig LABEL_37 clamps (signed): w := W - x, h := H - y on overflow
            { int xe = x + w; if (xe > (int)u[0]) w += (int)u[0] - xe; }
            { int ye = y + h; if (ye > (int)u[1]) h += (int)u[1] - ye; }
            dst[0] = (u32)x; dst[1] = (u32)y;
            dst[2] = (u32)w; dst[3] = (u32)h;
            dst += 4;
            // consume the selected working rect (orig :16445-16446)
            work[best][0] = 0;
            work[best][1] = 0x7FFFFFFF;
        }
    }
    return count;
}

// ============================================================================
// Info API
// ============================================================================

void __stdcall BinkGetSummary(HBINK bink, BINKSUMMARY* summary) { if (!bink || !summary) return;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:16169)
    bink_slowest_frame(bink, (u32)RADTimerRead());  // orig A530 (:16170)
    memset(summary, 0, 0x7C);
    s32* b = (s32*)bink;
    u32* u = (u32*)bink;
    s32* s = (s32*)summary;
    s[0] = b[0];                                  // Width
    s[1] = b[1];                                  // Height
    s[2] = (s32)((u32)RADTimerRead() - u[129]);   // TotalTime
    s[3] = (s32)u[147];                           // FileFrameRate
    s[4] = (s32)u[148];                           // FileFrameRateDiv
    s[5] = b[5];                                  // FrameRate
    s[6] = b[6];                                  // FrameRateDiv
    s[7] = b[146];                                // TotalOpenTime
    s[8] = b[2];                                  // TotalFrames
    s[9] = b[128];                                // TotalPlayedFrames
    s[11] = b[218];                               // SkippedBlits
    s[12] = b[219];                               // SoundSkips
    s[13] = b[145];                               // TotalBlitTime
    s[14] = b[80];                                // TotalReadTime
    s[15] = b[143];                               // TotalVideoDecompTime
    s[16] = b[144];                               // TotalAudioDecompTime
    s[17] = b[81];                                // TotalIdleReadTime
    s[18] = b[82];                                // TotalBackReadTime
    // rdp / TotalReadSpeed — orig 1000A709-1000A71F:
    //   rdp = (+0x134) * 1000 / ((+0x13C) + 1)   (64-bit intermediate)
    // Byte-identical to orig; the residual run-to-run difference vs the
    // original DLL comes only from the (+0x134)/(+0x13C) read-progress
    // counters, which are wall-clock dependent by nature.
    s[19] = b[77] > 0
        ? (s32)(1000ULL * (u32)b[77] / ((u32)b[79] + 1))
        : 0;                                      // TotalReadSpeed
    s[20] = b[136];                               // SlowestFrameTime
    s[21] = b[138];                               // Slowest2FrameTime
    s[22] = b[137];                               // SlowestFrameNum
    s[23] = b[139];                               // Slowest2FrameNum
    if (u[10] >= 8 && u[2] > 0 && u[148] > 0 && bink->FrameOffsets) {
        // orig (+40) is hdr.Size; our u[10] FileSize = hdr.Size + 8 (container
        // :155), so subtract 8 to reproduce orig's AverageDataRate exactly.
        u32 v4 = (u[10] - 8) - (bink->FrameOffsets[0] & 0xFFFFFFFE);
        s[24] = (s32)((unsigned long long)u[147] * v4
            / (unsigned int)(u[2] * u[148]));     // AverageDataRate
        s[25] = (s32)(v4 / u[2]);                 // AverageFrameSize
    }
    s[26] = b[142];                               // HighestMemAmount
    s[27] = b[83];                                // TotalIOMemory
    s[28] = b[84];                                // HighestIOUsed
    s[29] = b[61];                                // Highest1SecRate
    s[30] = b[62] + 1;                            // Highest1SecFrame
}

s32 __stdcall BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran) {
    u32 *u, *s, v4, v5, i;
    u32 *r152, *r154, *r153, *r155, *r156, *r157, *r158;
    s32 ret = 0;
    if (!bink || !summary) return 0;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:16223)
    bink_slowest_frame(bink, (u32)RADTimerRead());  // orig A530 (:16224)
    u = (u32*)bink;
    s = (u32*)summary;
    v4 = (u32)gran;
    if (v4 == 0 || v4 >= u[150]) v4 = u[150] - 1;   // orig :16226-16227
    v5 = u[3] + 1;            // orig reads the 1-based frame number at +12
    if (v4 > v5) {            // orig :16229-16233 — never look back past frame 1
        v4 = v5 - 1;
        if (v5 == 1) v4 = 1;
    }
    s[0] = u[4];
    s[1] = u[5];
    s[2] = u[5];
    s[3] = v4;
    s[11] = u[85];
    s[12] = u[86];
    // s[13] = realtime read rate = FileFR * bytes of the last v4 frames /
    // (v4 * FRdiv) — orig :16240-16244 indexes FrameOffsets by the 1-based
    // frame number (ours u[3]+1); the bounds restrict the reachable domain.
    s[13] = 0;
    if (bink->FrameOffsets && v4 > 0 && u[148] > 0) {
        i = u[3] + 1;
        if (i >= v4 && i <= u[2]) {
            u32 d = bink->FrameOffsets[i] - bink->FrameOffsets[i - v4];
            s[13] = (u32)((unsigned long long)u[147] * d
                / ((unsigned long long)v4 * u[148]));
        }
    }
    // Window deltas from the7 rings (orig :16246-16258): current cumulative
    // counter minus the counter v4 frames ago. s[4] (DoFrame-stamp delta) is
    // forced to 1 when both samples are equal (orig :16247-16250). The
    // function returns the OLDEST BackRead sample (orig :16256-16259).
    r152 = (u32*)(uintptr_t)u[152];   // +520  DoFrame stamp
    r154 = (u32*)(uintptr_t)u[154];   // +572  TotalVideoDecompTime
    r153 = (u32*)(uintptr_t)u[153];   // +576  TotalAudioDecompTime
    r155 = (u32*)(uintptr_t)u[155];   // +580  TotalBlitTime
    r156 = (u32*)(uintptr_t)u[156];   // +320  TotalReadTime
    r157 = (u32*)(uintptr_t)u[157];   // +324  TotalIdleReadTime
    r158 = (u32*)(uintptr_t)u[158];   // +328  TotalBackReadTime
    s[4] = 0;
    if (r152) {
        u32 newest = r152[0], oldest = r152[v4];
        s[4] = newest - oldest;
        if (newest == oldest) s[4] = 1;
    }
    s[5] = 0; if (r154) s[5] = r154[0] - r154[v4];
    s[6] = 0; if (r153) s[6] = r153[0] - r153[v4];
    s[10] = 0; if (r155) s[10] = r155[0] - r155[v4];
    s[7] = 0; if (r156) s[7] = r156[0] - r156[v4];
    s[8] = 0; if (r157) s[8] = r157[0] - r157[v4];
    if (r158) {
        ret = (s32)r158[v4];
        s[9] = r158[0] - r158[v4];
    } else {
        s[9] = 0;
    }
    return ret;
}

void __stdcall BinkGetPalette(HBINK bink) { (void)bink; }

s32 __stdcall BinkGetFrameBuffersInfo(HBINK bink, void* info) {
    if (!bink || !info) return 0;
    memset(info, 0, 64);
    return 1;
}

s32 __stdcall BinkRegisterFrameBuffers(HBINK bink, void* buffers) {
    if (!bink) return 0;
    (void)buffers;
    return 1;
}

// ============================================================================
// Stubs
// ============================================================================

// Embedded Bink logo movie, copied VERBATIM from the original 1.0q DLL:
// RVA 0x3A080, length 0x3A00. BIKi file image: dword[4] + 8 == total size
// (verified against real .bik headers), [20]/[24] = 224x252, [8] = 1 frame.
static const u8 g_logoData[0x3A00] = {
    0x42, 0x49, 0x4B, 0x69, 0xF8, 0x39, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xCC, 0x39, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0xE0, 0x00, 0x00, 0x00, 0xFC, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x35, 0x00, 0x00, 0x00,
    0x00, 0x3A, 0x00, 0x00, 0xEC, 0x2B, 0x00, 0x00, 0xBE, 0x63, 0x15, 0xEC, 0x38, 0xC6, 0xB0, 0xCE,
    0x70, 0x2C, 0x6C, 0x80, 0x1E, 0x7D, 0x12, 0x43, 0xBE, 0x13, 0x42, 0x65, 0x9F, 0x14, 0x53, 0xA2,
    0x59, 0x64, 0x31, 0xB3, 0x51, 0x76, 0xC4, 0xF4, 0x61, 0x87, 0xB9, 0xE5, 0xF4, 0x78, 0x91, 0x6E,
    0xBC, 0xF4, 0x19, 0x8E, 0x7A, 0xCD, 0xB3, 0xBE, 0xA1, 0x9C, 0xB3, 0xBE, 0xAD, 0x1C, 0xB3, 0xCE,
    0xD1, 0xBA, 0xF9, 0xCE, 0x3D, 0xBA, 0x49, 0xBE, 0xDE, 0xBC, 0x1A, 0x20, 0x97, 0x70, 0xE8, 0x09,
    0x1C, 0x43, 0x00, 0x9A, 0x1F, 0x27, 0x03, 0xA1, 0x97, 0xEB, 0x42, 0xC4, 0x11, 0x88, 0x10, 0x10,
    0x22, 0x8E, 0x10, 0x84, 0x40, 0x42, 0x84, 0x88, 0x38, 0x42, 0x44, 0x12, 0x22, 0x8E, 0x80, 0x84,
    0x10, 0x10, 0x41, 0x88, 0x23, 0x7E, 0xC4, 0x0F, 0x02, 0x6D, 0x1D, 0x71, 0xE9, 0x29, 0xC4, 0xA1,
    0xAF, 0x9E, 0xB6, 0x45, 0x21, 0x71, 0xF4, 0xB4, 0xAD, 0x96, 0x24, 0x41, 0xD0, 0xD3, 0x16, 0xF4,
    0xF5, 0x4A, 0x1C, 0x81, 0x3A, 0xDA, 0x56, 0xD1, 0x42, 0x42, 0x46, 0xDA, 0x16, 0x3D, 0x45, 0x16,
    0x32, 0xF4, 0xB4, 0x55, 0x42, 0xB2, 0x90, 0xD1, 0x53, 0x78, 0x95, 0xDA, 0x42, 0x16, 0xD0, 0xB6,
    0x68, 0xB1, 0x85, 0x6C, 0xA1, 0xA7, 0x2D, 0xB6, 0x85, 0x6C, 0xD1, 0xB6, 0x50, 0x6C, 0x0B, 0xD9,
    0x96, 0x68, 0x69, 0xC9, 0xB6, 0x90, 0x6D, 0xA1, 0x6D, 0x49, 0xB2, 0x2D, 0x32, 0xE0, 0x7B, 0xC1,
    0x50, 0x38, 0xA6, 0x09, 0x00, 0x26, 0xA0, 0xA7, 0x74, 0x18, 0xFE, 0xFB, 0xC0, 0x7A, 0x79, 0x06,
    0x98, 0x40, 0x4A, 0x47, 0x9C, 0x13, 0x48, 0xE9, 0x88, 0x73, 0x02, 0x29, 0x1D, 0x71, 0x4E, 0x20,
    0xA5, 0x7A, 0x6D, 0x0D, 0x3B, 0xEF, 0xE4, 0xE7, 0xD5, 0x76, 0xE4, 0x98, 0xB1, 0x36, 0x1C, 0xFB,
    0xCE, 0xFE, 0x74, 0x24, 0x60, 0x02, 0x85, 0x09, 0x00, 0x26, 0x90, 0x5F, 0xA5, 0x43, 0x7F, 0xBD,
    0xD8, 0x76, 0x1F, 0x26, 0x90, 0xD2, 0x5D, 0xC4, 0x89, 0x09, 0x13, 0xF8, 0x3D, 0x9C, 0xC8, 0xF7,
    0x61, 0x62, 0x2B, 0x2F, 0x98, 0x30, 0x61, 0x22, 0xFF, 0xF9, 0xF8, 0xEC, 0x7B, 0xD0, 0xDE, 0xDF,
    0x73, 0x0B, 0xE3, 0xBD, 0x70, 0x8F, 0xF1, 0xAF, 0xE6, 0x85, 0x73, 0x02, 0x40, 0x3B, 0x13, 0x00,
    0x4C, 0x00, 0x38, 0x01, 0x27, 0x62, 0x43, 0x1E, 0x4C, 0xA4, 0x74, 0xA8, 0x71, 0x4E, 0x20, 0xA5,
    0x23, 0x4E, 0x62, 0xF7, 0x98, 0xE7, 0xD4, 0xB7, 0x23, 0x13, 0x40, 0x3A, 0xD2, 0x61, 0xC0, 0x44,
    0x4A, 0x87, 0xB1, 0x9B, 0x15, 0xF3, 0xFD, 0x26, 0x90, 0xD2, 0x11, 0x27, 0xC0, 0x65, 0xC6, 0xB7,
    0x70, 0x32, 0x01, 0xE0, 0x72, 0x0F, 0xD0, 0x3E, 0xEF, 0x75, 0xC0, 0x44, 0x4E, 0x95, 0x0E, 0xF5,
    0x0A, 0x9C, 0x13, 0x48, 0xE9, 0x88, 0x73, 0x02, 0x29, 0xF5, 0xB0, 0xDD, 0xB3, 0x11, 0x57, 0x57,
    0x87, 0xFA, 0xAD, 0x72, 0x4E, 0x00, 0x30, 0x61, 0xC2, 0x84, 0x0A, 0x13, 0x00, 0x80, 0x8D, 0x92,
    0x24, 0x49, 0xF6, 0xAA, 0x37, 0x8B, 0x92, 0x7C, 0x5B, 0x8F, 0x5C, 0x96, 0x64, 0x44, 0x24, 0x39,
    0xF2, 0x5D, 0x23, 0xC8, 0xF3, 0x6C, 0xAE, 0x1F, 0x69, 0x6B, 0x9E, 0x56, 0xEE, 0xA1, 0xEF, 0x05,
    0x00, 0xE7, 0x58, 0x92, 0x5C, 0x4F, 0x00, 0xD0, 0x72, 0x6A, 0xEC, 0x46, 0x36, 0x33, 0x91, 0x64,
    0xBC, 0xE7, 0xAF, 0x8F, 0xCF, 0xB8, 0xCB, 0xE6, 0x8D, 0xF5, 0x4F, 0xD2, 0x90, 0x8A, 0xAD, 0x35,
    0x4B, 0x4E, 0x80, 0x3C, 0xF9, 0x1B, 0x29, 0x1C, 0xFD, 0xB3, 0xF2, 0x00, 0x80, 0x13, 0x96, 0x64,
    0x9C, 0xAE, 0x6F, 0x49, 0xD6, 0x03, 0x00, 0x48, 0xEF, 0x17, 0x49, 0xF2, 0x14, 0x00, 0x00, 0xFD,
    0x60, 0xDF, 0x7C, 0x0B, 0x9D, 0xBB, 0x61, 0xFE, 0xD7, 0xA2, 0x03, 0x6D, 0xC1, 0xE3, 0xEC, 0x92,
    0x99, 0x91, 0x24, 0x19, 0x2D, 0xEE, 0x64, 0xFC, 0x0A, 0xAD, 0xDB, 0x22, 0xF1, 0x4C, 0xBC, 0xED,
    0xF7, 0xE9, 0x15, 0x80, 0x14, 0xBC, 0xF7, 0x5D, 0x00, 0x00, 0xA8, 0x30, 0x01, 0x00, 0xD8, 0x28,
    0x49, 0x0E, 0xBE, 0x07, 0x00, 0x00, 0xA4, 0xCE, 0x03, 0xDA, 0x17, 0xF9, 0x5A, 0x11, 0xBB, 0x6E,
    0x95, 0x31, 0xE6, 0xD0, 0x5C, 0xE7, 0x10, 0x73, 0x45, 0x92, 0x24, 0x47, 0xD1, 0xFC, 0x0F, 0xEA,
    0x81, 0x48, 0x9D, 0xF5, 0x35, 0x0F, 0xEC, 0x00, 0x38, 0xC7, 0x92, 0xE4, 0xBA, 0x02, 0x40, 0x4A,
    0xDF, 0x35, 0x25, 0x49, 0x92, 0x49, 0xDC, 0x91, 0x13, 0x92, 0x4F, 0xC7, 0x77, 0x05, 0xFA, 0x77,
    0x06, 0x09, 0xE0, 0xAC, 0xEC, 0x63, 0x9D, 0x57, 0xBE, 0x3B, 0xF7, 0x5D, 0x28, 0x80, 0x13, 0x96,
    0xE4, 0x79, 0x4A, 0x00, 0x80, 0xF4, 0x7E, 0x91, 0x24, 0x8F, 0x00, 0xE5, 0xF7, 0x68, 0xED, 0xD7,
    0x81, 0x33, 0xA0, 0x3D, 0xE2, 0x5E, 0x7B, 0xC8, 0x9C, 0x91, 0xBC, 0xB3, 0xCB, 0x47, 0x4B, 0x0E,
    0xF4, 0x3E, 0xCF, 0x82, 0xF4, 0xB7, 0x41, 0xAE, 0x4F, 0xEF, 0xD6, 0xF7, 0x63, 0x35, 0xE8, 0x07,
    0x20, 0xD7, 0xF8, 0x12, 0x00, 0x80, 0x0A, 0x1C, 0xBE, 0xFF, 0xAA, 0xAA, 0xAA, 0x9A, 0x99, 0x99,
    0xE1, 0xFF, 0x80, 0x2C, 0x83, 0x2C, 0x13, 0x91, 0x3C, 0x45, 0x9E, 0x39, 0xC9, 0x3F, 0x7F, 0x33,
    0x48, 0x92, 0xAA, 0xAA, 0xAA, 0xC1, 0x71, 0x1C, 0xC7, 0x71, 0xDC, 0x01, 0x00, 0x00, 0x34, 0xB4,
    0xA8, 0x42, 0x55, 0x24, 0x57, 0x0C, 0xFA, 0xA1, 0x71, 0x0F, 0x60, 0x8A, 0x59, 0x41, 0x07, 0x25,
    0xF4, 0x79, 0x54, 0x28, 0x3D, 0x4A, 0xA1, 0xFA, 0xE8, 0xF4, 0x18, 0x2E, 0xDA, 0x11, 0x2E, 0x94,
    0xF0, 0x83, 0x0A, 0x26, 0x47, 0xE8, 0xF3, 0xC3, 0xAB, 0xE2, 0x77, 0x5E, 0x2B, 0xA3, 0x7F, 0xB4,
    0xC7, 0x61, 0x12, 0x09, 0x5B, 0x0D, 0xE5, 0x1C, 0x53, 0x99, 0xBC, 0xB5, 0x4A, 0x7A, 0xD2, 0xE4,
    0x58, 0x74, 0xEA, 0xA8, 0xE6, 0x0C, 0x49, 0x1A, 0x5E, 0x20, 0x99, 0x37, 0x06, 0x24, 0xCF, 0x99,
    0x28, 0xCD, 0x1C, 0x81, 0x92, 0x96, 0x8C, 0x95, 0x80, 0xA9, 0xD1, 0x52, 0xF2, 0x55, 0x67, 0xD1,
    0xC3, 0xA6, 0x86, 0xA2, 0x0A, 0x69, 0x7A, 0x80, 0x01, 0xE0, 0xC3, 0x69, 0xBE, 0xD9, 0xD9, 0xA0,
    0x3C, 0x3D, 0x63, 0x21, 0xA4, 0x62, 0xA0, 0xDB, 0x26, 0x6A, 0xE3, 0x7A, 0xD0, 0x5B, 0xD5, 0x54,
    0x06, 0x04, 0x6E, 0x07, 0x60, 0x59, 0xA1, 0xD6, 0x98, 0xE0, 0x05, 0x68, 0x45, 0x60, 0xB1, 0x3E,
    0x08, 0x00, 0x26, 0x09, 0x90, 0x70, 0xC6, 0xEA, 0x72, 0x3C, 0x86, 0x24, 0x84, 0x24, 0x84, 0x24,
    0x84, 0x58, 0x15, 0x46, 0x75, 0x0D, 0xC2, 0x1D, 0x20, 0x21, 0x63, 0xAF, 0xFA, 0x42, 0x32, 0x36,
    0xD5, 0x4F, 0x73, 0xFA, 0x19, 0x65, 0x55, 0x8F, 0x54, 0xDB, 0x76, 0xF7, 0xE8, 0xD2, 0x00, 0x3B,
    0x40, 0x02, 0x64, 0x2C, 0xD7, 0x78, 0xF2, 0x74, 0x8D, 0x84, 0x24, 0xB4, 0xEA, 0x29, 0xC8, 0x58,
    0xAE, 0xF1, 0xE4, 0x69, 0x6B, 0x85, 0x24, 0x00, 0xAB, 0x6A, 0x54, 0x80, 0xD8, 0x45, 0xE5, 0x19,
    0xA5, 0x09, 0x49, 0x08, 0x99, 0xA3, 0xED, 0x76, 0x5A, 0x01, 0x32, 0x3E, 0x3F, 0xFF, 0x24, 0x40,
    0x12, 0x00, 0xC8, 0x12, 0x88, 0x0B, 0xF8, 0x81, 0x55, 0x35, 0xAC, 0xB2, 0x80, 0x19, 0x20, 0x01,
    0x32, 0xBA, 0x1C, 0x3D, 0x80, 0x95, 0xAA, 0xAB, 0xF9, 0xE0, 0xED, 0xAA, 0x43, 0x02, 0x77, 0xDB,
    0x05, 0x21, 0x09, 0x21, 0x01, 0x58, 0xF3, 0x38, 0xCB, 0xC9, 0x19, 0x00, 0xCF, 0x58, 0x55, 0x96,
    0xD5, 0xCC, 0x06, 0x20, 0x09, 0x90, 0x04, 0x48, 0x00, 0xE0, 0x1F, 0xF3, 0xB2, 0xE1, 0x02, 0xFE,
    0x19, 0x07, 0x10, 0x20, 0x01, 0x92, 0x25, 0x00, 0xF4, 0xD0, 0x6A, 0x9A, 0xD9, 0x4F, 0x15, 0x09,
    0xD0, 0x0D, 0x21, 0x09, 0x21, 0x61, 0xCD, 0xE9, 0xEE, 0x33, 0x60, 0x15, 0x64, 0xBC, 0x73, 0xBA,
    0xFB, 0x0C, 0x58, 0x05, 0x24, 0x01, 0x92, 0x00, 0x2E, 0x20, 0xB3, 0x80, 0xAC, 0x79, 0x9C, 0x65,
    0x9D, 0xAE, 0xB2, 0x66, 0x80, 0x04, 0x48, 0x02, 0x00, 0x3F, 0xF0, 0x03, 0x9F, 0xAD, 0x13, 0x28,
    0x02, 0x21, 0x09, 0xA1, 0x46, 0xF6, 0x5D, 0x3F, 0xF4, 0xD6, 0xD1, 0x6B, 0x01, 0xC9, 0xFD, 0xBB,
    0xD5, 0xFD, 0xF7, 0xDF, 0x7F, 0xAF, 0xA1, 0xFE, 0xFE, 0xDD, 0xDE, 0xBB, 0x7F, 0x57, 0x77, 0x55,
    0xDF, 0xBF, 0x7F, 0x3F, 0xD4, 0xF7, 0x7E, 0x68, 0x3F, 0xDC, 0xF7, 0x7E, 0xFF, 0xBD, 0x1F, 0x7A,
    0x7B, 0xFF, 0xBD, 0xD6, 0xFB, 0xE0, 0x0F, 0x1F, 0xFE, 0x7D, 0xF7, 0xDE, 0xF3, 0x2B, 0xD4, 0xC3,
    0x87, 0x0F, 0xAE, 0x53, 0xB5, 0x5D, 0xE1, 0xC3, 0x3E, 0xFC, 0xF0, 0xE1, 0xEA, 0xDB, 0x71, 0xD5,
    0xB7, 0xE1, 0xC3, 0x87, 0x0F, 0xBF, 0x1E, 0xD4, 0xEB, 0xA1, 0x0E, 0x1F, 0x3E, 0xFC, 0xFC, 0xCA,
    0x5A, 0xE1, 0xC3, 0x0F, 0x3F, 0x7C, 0x49, 0x1D, 0x5C, 0x49, 0x1D, 0xFC, 0x5D, 0x61, 0x02, 0x00,
    0xB0, 0x51, 0x92, 0xCC, 0xF5, 0x6A, 0x71, 0x2C, 0xC9, 0x7D, 0xEA, 0xD9, 0x3D, 0x94, 0x24, 0x19,
    0xEB, 0x3D, 0x61, 0x6D, 0x44, 0x7C, 0x56, 0x75, 0xC8, 0x1D, 0x6B, 0x77, 0xAC, 0x99, 0x8B, 0x82,
    0xDE, 0xEC, 0xE7, 0xD5, 0x28, 0xE3, 0x3F, 0x46, 0x6D, 0x30, 0xCE, 0x1C, 0x2F, 0x4E, 0xCE, 0xB1,
    0x24, 0xB9, 0x9E, 0x00, 0x10, 0xFB, 0x44, 0x92, 0x24, 0xC7, 0x55, 0x92, 0xB7, 0x25, 0xC9, 0x7C,
    0xEF, 0x46, 0xFC, 0x86, 0xC8, 0xC7, 0x89, 0xD8, 0xA7, 0xBF, 0x7A, 0xAF, 0x55, 0x21, 0x49, 0xF2,
    0x24, 0x00, 0x40, 0x7A, 0xFF, 0x48, 0x92, 0x3A, 0xF3, 0xBF, 0x8A, 0xA6, 0x0A, 0xA4, 0xBF, 0x0B,
    0x8E, 0xFB, 0xDE, 0x3D, 0x22, 0xC9, 0x2C, 0xAF, 0x8C, 0x36, 0x4E, 0xAC, 0x7E, 0x13, 0x06, 0xF0,
    0x94, 0x11, 0xB1, 0xCA, 0x0D, 0x00, 0x00, 0x40, 0x85, 0x09, 0x00, 0xC0, 0x46, 0x49, 0x92, 0xEB,
    0xA2, 0xAF, 0x3E, 0xBE, 0x1F, 0x39, 0x9B, 0xEF, 0x41, 0xCE, 0xE6, 0x7B, 0x90, 0xB3, 0xD1, 0xE7,
    0xAF, 0x89, 0x2B, 0x54, 0x00, 0x97, 0x2D, 0x24, 0x9F, 0x89, 0xCF, 0xAA, 0x46, 0x11, 0xE6, 0xB7,
    0x61, 0x24, 0xBD, 0x45, 0x92, 0x24, 0xD7, 0x52, 0xFF, 0x3D, 0xFA, 0x94, 0x73, 0x08, 0xE4, 0xCD,
    0x72, 0x72, 0xB7, 0x95, 0x4F, 0x8B, 0x69, 0x00, 0x38, 0xC7, 0x92, 0xE4, 0x7A, 0x02, 0x40, 0x4A,
    0xDF, 0x48, 0x92, 0x64, 0x75, 0xE5, 0x3D, 0x27, 0x7B, 0x52, 0x83, 0x06, 0x0D, 0x1A, 0x34, 0x68,
    0x10, 0xEB, 0x6F, 0xD2, 0x31, 0xB4, 0xF7, 0xB1, 0xC9, 0x85, 0x39, 0x5F, 0xA1, 0x24, 0x47, 0x3B,
    0xA3, 0x12, 0xB2, 0x56, 0xA1, 0x24, 0x4F, 0xEA, 0x01, 0x00, 0xA4, 0xF7, 0x8F, 0x24, 0x49, 0x3E,
    0x1F, 0xC9, 0x05, 0x4D, 0x63, 0x0D, 0xB5, 0xF7, 0x33, 0x20, 0x57, 0xFB, 0xC6, 0xAD, 0x36, 0x8D,
    0x64, 0x8D, 0x75, 0x3F, 0x3B, 0x0B, 0xA8, 0x38, 0x01, 0x68, 0x5F, 0x95, 0x61, 0xB7, 0x74, 0xBE,
    0x2D, 0x54, 0x74, 0x8F, 0x73, 0x9F, 0x70, 0x02, 0xB4, 0xAB, 0x8E, 0xB7, 0xE4, 0xD6, 0x0F, 0xA0,
    0xA5, 0x77, 0xBF, 0xF9, 0x03, 0xD8, 0xF3, 0x42, 0xAF, 0xEB, 0x9C, 0x00, 0x00, 0x6C, 0x94, 0x24,
    0xBF, 0x83, 0x9C, 0xCD, 0x4E, 0xAC, 0x54, 0x6D, 0x3E, 0x09, 0x2B, 0x1B, 0x64, 0xE8, 0xF8, 0x24,
    0x6F, 0x1E, 0xE5, 0x43, 0x8F, 0x5F, 0xAD, 0xB0, 0xE6, 0x76, 0xAF, 0x54, 0x24, 0x49, 0xBE, 0x6D,
    0x66, 0xCC, 0x71, 0xF6, 0xE9, 0x3D, 0x18, 0xC8, 0xCF, 0xAF, 0xAB, 0x00, 0x9C, 0x63, 0x49, 0x72,
    0x3D, 0x01, 0x20, 0xA5, 0x46, 0x51, 0xE7, 0x4E, 0x2F, 0x2D, 0x2F, 0x92, 0x24, 0x59, 0xBD, 0x1B,
    0x00, 0xC0, 0x5C, 0x01, 0x20, 0x7B, 0xA9, 0x58, 0x2B, 0x9F, 0x5D, 0x7B, 0x56, 0xE5, 0x58, 0xCA,
    0x88, 0xB8, 0x56, 0xD6, 0xF7, 0x73, 0x60, 0xD7, 0xE3, 0x5E, 0xBB, 0x4B, 0x32, 0x4E, 0x6D, 0x8F,
    0xE7, 0x65, 0x17, 0x00, 0x00, 0xE9, 0xFD, 0x23, 0x49, 0x32, 0xC7, 0x49, 0xF2, 0x2D, 0x68, 0x1F,
    0x2F, 0x72, 0xED, 0x37, 0xC0, 0xFC, 0x7D, 0xE5, 0x1E, 0x99, 0xD4, 0xC5, 0xB7, 0x74, 0x2F, 0xE3,
    0x65, 0x3C, 0x7F, 0x56, 0x9C, 0xFD, 0xEF, 0x74, 0xB8, 0xDE, 0x71, 0x83, 0xC7, 0x23, 0x48, 0xC3,
    0x8E, 0xF3, 0x6B, 0x1C, 0x91, 0xB9, 0xF5, 0x95, 0x6A, 0x15, 0x6B, 0x68, 0xF1, 0xAF, 0xFA, 0x26,
    0xA9, 0x7C, 0x26, 0x5F, 0x1F, 0xA9, 0xF1, 0xE3, 0x7D, 0xEE, 0x03, 0xD9, 0xA7, 0xF9, 0xAE, 0x19,
    0x63, 0xBF, 0x19, 0x49, 0x92, 0xA4, 0xA7, 0x64, 0x3D, 0xD5, 0xDE, 0xCB, 0x61, 0x75, 0x8D, 0x77,
    0x30, 0x81, 0x43, 0xD8, 0x7C, 0x8C, 0xD8, 0xA2, 0x67, 0x2C, 0x89, 0x36, 0x82, 0x45, 0xA1, 0xF9,
    0x80, 0xDF, 0xCA, 0xF0, 0x31, 0x09, 0x92, 0x4B, 0x00, 0x9D, 0xC6, 0xA4, 0x51, 0x6D, 0x71, 0x1A,
    0xEE, 0x2A, 0x95, 0x46, 0xA4, 0x76, 0xA5, 0x66, 0x9C, 0xBD, 0x4E, 0x20, 0x8C, 0x9C, 0xDC, 0x8A,
    0x77, 0xF2, 0xB3, 0xDC, 0x6B, 0x02, 0x2A, 0xE0, 0xC3, 0x3F, 0xFF, 0xFA, 0xAB, 0xAA, 0xC2, 0x87,
    0x0F, 0xBF, 0xFE, 0xFE, 0x9F, 0xDA, 0xC3, 0x87, 0x1F, 0x56, 0x61, 0x55, 0xF8, 0x27, 0x12, 0x20,
    0x09, 0x90, 0xD5, 0xCF, 0x70, 0x3C, 0xC3, 0xF1, 0x18, 0xD7, 0x1E, 0x10, 0xC7, 0x71, 0x1E, 0x68,
    0xE0, 0xF7, 0xAA, 0x0E, 0xCC, 0x00, 0x09, 0x90, 0x04, 0x00, 0xB2, 0xFF, 0xBB, 0xF6, 0xBA, 0xEA,
    0xC0, 0xBF, 0x6E, 0x66, 0x41, 0x48, 0x42, 0x80, 0x1F, 0x4E, 0xCD, 0xEE, 0x5D, 0x3D, 0x8B, 0x69,
    0xAC, 0x17, 0xD8, 0xB6, 0x40, 0xC6, 0x14, 0x70, 0x5C, 0xC3, 0x00, 0x49, 0x00, 0x63, 0x8F, 0xC7,
    0xC1, 0x78, 0x8A, 0xB8, 0x96, 0xA4, 0x67, 0x03, 0x15, 0xCF, 0xAC, 0x12, 0x02, 0x24, 0x40, 0xEC,
    0x6E, 0x01, 0x20, 0x09, 0x90, 0x16, 0xDE, 0x5E, 0x85, 0xEC, 0x95, 0x9E, 0xA9, 0x39, 0x87, 0x10,
    0x92, 0x10, 0xE0, 0x73, 0xD2, 0xCE, 0x6B, 0x5D, 0xEA, 0x19, 0xAB, 0x1C, 0xBD, 0x66, 0x8F, 0x1A,
    0x9E, 0xEA, 0x39, 0x81, 0x05, 0xF4, 0xA9, 0x5E, 0xDD, 0x35, 0xD4, 0xA9, 0x5D, 0x3D, 0x7E, 0x9D,
    0xCE, 0x39, 0x4F, 0x35, 0xA5, 0x7E, 0x7C, 0x49, 0x80, 0x3C, 0xB6, 0x44, 0x47, 0xAF, 0x12, 0x48,
    0x80, 0x04, 0x48, 0x20, 0x63, 0x77, 0x27, 0xE3, 0x9D, 0xA9, 0x35, 0xFF, 0x02, 0x5E, 0x9F, 0x5E,
    0x8E, 0xB6, 0x8B, 0x00, 0xC9, 0x1A, 0xC0, 0xD1, 0x54, 0xD9, 0x4E, 0xBB, 0xC8, 0xF6, 0xF3, 0x73,
    0xEF, 0x91, 0x05, 0x5C, 0xC0, 0x5B, 0x7F, 0x1F, 0xA7, 0xED, 0x31, 0xAE, 0x68, 0xB7, 0xDD, 0xAA,
    0xCB, 0xA1, 0xA5, 0xF6, 0xD2, 0x2E, 0x97, 0x35, 0x5C, 0x0E, 0xBB, 0xDB, 0x33, 0xEB, 0xDC, 0x45,
    0x0D, 0x05, 0x96, 0x56, 0x95, 0xC5, 0x98, 0x66, 0xCC, 0xE1, 0xB4, 0xDA, 0x2E, 0x6D, 0xBB, 0xA6,
    0x75, 0x89, 0xF0, 0x25, 0xF0, 0xE1, 0xDF, 0xAA, 0xBA, 0x76, 0xA8, 0x0E, 0x0F, 0xEA, 0xF0, 0xE1,
    0xC3, 0x87, 0xFF, 0xAA, 0x76, 0xE1, 0x87, 0xBF, 0x9E, 0xAE, 0xA8, 0xAE, 0xF7, 0xBE, 0xF7, 0xBD,
    0xC2, 0x87, 0x2F, 0x6F, 0x7D, 0xDB, 0xA3, 0x87, 0xEA, 0xF0, 0xE1, 0xC3, 0x3E, 0x7C, 0xF8, 0xDC,
    0x65, 0xAD, 0xD0, 0x1E, 0xFE, 0x7A, 0x66, 0x75, 0xAE, 0x5E, 0x05, 0x3D, 0xBF, 0x72, 0x55, 0x77,
    0xEE, 0x3B, 0xE8, 0x3D, 0x85, 0x09, 0x00, 0xB8, 0x3C, 0x03, 0x36, 0x4A, 0x9E, 0x0E, 0xE9, 0x38,
    0x1B, 0xCE, 0x86, 0xB3, 0xE1, 0x6C, 0xB8, 0x24, 0xF7, 0x86, 0x4B, 0x72, 0x6F, 0xB8, 0x24, 0xF7,
    0x86, 0x4B, 0x32, 0x89, 0x7B, 0xC7, 0xD7, 0xCE, 0x1A, 0x03, 0x97, 0x69, 0xCC, 0xF7, 0x06, 0xBA,
    0x4E, 0xC0, 0x87, 0x23, 0x42, 0xD9, 0x7F, 0xF5, 0xEE, 0x27, 0x9E, 0xE3, 0xBD, 0xF2, 0x03, 0x80,
    0x73, 0xEC, 0x3E, 0x76, 0xAF, 0x7C, 0x70, 0x36, 0x9C, 0x6D, 0x49, 0x72, 0x6F, 0xF8, 0xBD, 0xFE,
    0x00, 0x20, 0xE7, 0xCE, 0xF2, 0x59, 0x8E, 0xD7, 0xCC, 0x77, 0x78, 0xE1, 0x26, 0x3B, 0x9C, 0x0D,
    0x67, 0x5B, 0xB2, 0x3A, 0xAC, 0x0E, 0xAB, 0xF3, 0xE1, 0xDE, 0xBA, 0xA0, 0x01, 0x00, 0x00, 0xA0,
    0x2B, 0xF7, 0x2C, 0x5A, 0xA5, 0xFD, 0xBD, 0x35, 0xE2, 0x33, 0xAA, 0x41, 0xD6, 0x9A, 0xF4, 0x19,
    0x25, 0x98, 0xFD, 0xAF, 0x3F, 0xF4, 0x72, 0xEA, 0xC7, 0xD2, 0xE4, 0xE5, 0x5A, 0x2F, 0x34, 0x62,
    0xAF, 0xD6, 0xDB, 0x53, 0xBA, 0x3F, 0x28, 0xA3, 0xD7, 0xC8, 0x2D, 0xDD, 0x20, 0x61, 0xB4, 0xE5,
    0x8B, 0xA3, 0x49, 0x85, 0x4C, 0x8C, 0x15, 0x27, 0x56, 0xCC, 0x4C, 0x12, 0xA7, 0x47, 0x46, 0x57,
    0x46, 0xD4, 0x7F, 0x91, 0x2F, 0xB6, 0x89, 0x74, 0x64, 0xF4, 0x8B, 0x59, 0x62, 0xEE, 0x33, 0x53,
    0xE2, 0x47, 0xC5, 0x8F, 0x56, 0x27, 0x5A, 0xBD, 0x68, 0xF5, 0xA3, 0x59, 0x64, 0x39, 0x7F, 0x05,
    0x5F, 0xF4, 0xBA, 0xF9, 0x9A, 0x19, 0x1A, 0x3D, 0x77, 0xD5, 0x63, 0x9C, 0xBE, 0x53, 0x18, 0x34,
    0x57, 0xDE, 0x69, 0x25, 0x99, 0x47, 0x9A, 0xEB, 0xBC, 0xFA, 0x9C, 0xF7, 0x6F, 0x8E, 0x68, 0xC6,
    0x6C, 0x31, 0x22, 0x46, 0x99, 0xCC, 0xB4, 0xCD, 0xFC, 0x18, 0x6D, 0xEE, 0x3C, 0xE7, 0x1A, 0xB1,
    0x38, 0x3D, 0x05, 0xFD, 0x39, 0xA8, 0xF9, 0x71, 0x39, 0xCF, 0x2A, 0x83, 0x9A, 0xDE, 0xBC, 0x7B,
    0x7E, 0x52, 0x5D, 0x9E, 0xBE, 0xBA, 0xB2, 0x7A, 0xD7, 0x7E, 0x34, 0x98, 0x5D, 0xB0, 0xE6, 0x07,
    0x40, 0x85, 0x09, 0x00, 0x00, 0x04, 0xD4, 0xAC, 0x5C, 0x80, 0x9A, 0x5B, 0x2B, 0xE6, 0xA9, 0xEB,
    0x19, 0x00, 0x31, 0xB3, 0xBE, 0x7A, 0x9C, 0x68, 0x15, 0x70, 0xE7, 0x39, 0x83, 0x06, 0x10, 0xA6,
    0x7E, 0x8E, 0x66, 0x56, 0x4D, 0xDD, 0xA0, 0xAE, 0xF2, 0x79, 0xBC, 0x1E, 0x6A, 0x4E, 0x7A, 0x9B,
    0xC9, 0xFC, 0x01, 0x35, 0xA7, 0x56, 0xCD, 0xDC, 0xF9, 0xFA, 0x96, 0x16, 0x81, 0xE7, 0x13, 0x73,
    0xB6, 0x16, 0xFA, 0x07, 0x3A, 0xEA, 0x0B, 0x0D, 0xD5, 0xB8, 0x31, 0xEA, 0xAC, 0xED, 0xAD, 0xB6,
    0xA0, 0xBF, 0xF5, 0x03, 0x39, 0xF5, 0x55, 0x03, 0xBF, 0x40, 0xF5, 0x82, 0x5C, 0xEA, 0xFC, 0xDE,
    0x99, 0x79, 0x8E, 0xDC, 0x6B, 0xA5, 0xA3, 0xF7, 0x87, 0xDC, 0xCD, 0xD0, 0x8E, 0x5A, 0xF1, 0x28,
    0xB0, 0x31, 0x4E, 0x73, 0xB7, 0x7D, 0x09, 0xF9, 0xBB, 0x11, 0x31, 0x55, 0x94, 0xA3, 0x9E, 0x4E,
    0xFB, 0xD2, 0xFC, 0x4E, 0x6C, 0x8B, 0x89, 0xB3, 0xCE, 0x66, 0x3B, 0xFD, 0x43, 0xC2, 0xE0, 0xA7,
    0x6A, 0xEA, 0xEF, 0x6C, 0xA3, 0xD2, 0xA8, 0x1F, 0x0C, 0xCF, 0xF4, 0x89, 0xBA, 0x57, 0x0B, 0xD3,
    0x5D, 0x3F, 0xB2, 0x9E, 0xC8, 0x07, 0x6D, 0x9E, 0xD6, 0x18, 0xE9, 0xEB, 0xFF, 0x86, 0x0C, 0xC2,
    0xFB, 0xB9, 0xC9, 0x23, 0x8B, 0xEA, 0xFB, 0x38, 0xBC, 0xFC, 0x1C, 0x19, 0x94, 0xE4, 0xCE, 0x59,
    0xE2, 0x05, 0x3D, 0x54, 0xEA, 0xC4, 0xAF, 0xE3, 0xC8, 0x2F, 0xAE, 0xA3, 0xA1, 0xA3, 0x9F, 0xAD,
    0x9E, 0x8E, 0x12, 0x8C, 0xBC, 0xAA, 0x45, 0x5E, 0xB5, 0xB7, 0x1C, 0xCC, 0x73, 0xB5, 0x73, 0xE9,
    0x2B, 0xC3, 0xE4, 0xF8, 0x7B, 0x85, 0xC3, 0x61, 0x11, 0x4C, 0xEA, 0xEA, 0x75, 0x98, 0xEE, 0xD3,
    0x95, 0xBC, 0x51, 0xFD, 0xB3, 0x53, 0x19, 0x5E, 0x46, 0xF6, 0xBB, 0xDE, 0x3C, 0x4B, 0x89, 0xCA,
    0x30, 0xCE, 0x3A, 0x4F, 0x4F, 0x0F, 0x99, 0x15, 0xDF, 0x7D, 0x2B, 0x23, 0xAC, 0xA5, 0xC8, 0x8D,
    0xF7, 0x7C, 0xF2, 0xE9, 0x38, 0x52, 0x73, 0x6E, 0x7D, 0xAC, 0x1C, 0xEB, 0x9C, 0x53, 0x44, 0x72,
    0xC6, 0x9D, 0x67, 0xF6, 0x59, 0xE5, 0x76, 0xEE, 0xD9, 0xCD, 0xC3, 0x84, 0x99, 0x01, 0x68, 0x19,
    0x09, 0x19, 0x17, 0x00, 0x00, 0x40, 0x05, 0x7C, 0xFB, 0xD7, 0xF7, 0xEF, 0xDF, 0xBF, 0xDB, 0xAB,
    0xAA, 0x1E, 0xBF, 0xFF, 0x3E, 0xF4, 0x78, 0xF5, 0xDF, 0xB7, 0xF0, 0xFF, 0x5D, 0xD5, 0x42, 0x6B,
    0xDB, 0x8E, 0xEB, 0xAA, 0x7F, 0xF0, 0x3A, 0xA9, 0x5E, 0x0C, 0x16, 0xB2, 0xB5, 0x4E, 0x82, 0x41,
    0x99, 0x26, 0x00, 0x26, 0x23, 0x5A, 0x84, 0x22, 0x3F, 0xDD, 0xA6, 0xE6, 0xC1, 0x11, 0x93, 0xE6,
    0x35, 0x39, 0x3E, 0xD5, 0x55, 0x75, 0x03, 0x81, 0xE1, 0x81, 0xEA, 0xF9, 0x4A, 0xEF, 0x18, 0x1E,
    0x82, 0x74, 0xAC, 0xD4, 0xC0, 0xA6, 0x31, 0x3B, 0xE2, 0xE6, 0xC1, 0x67, 0x08, 0xC3, 0x63, 0x07,
    0xC4, 0x58, 0xC6, 0x59, 0x24, 0x1F, 0x02, 0x08, 0x30, 0xFA, 0x8F, 0xFA, 0xC7, 0xFD, 0xCE, 0xEC,
    0x76, 0x4E, 0x08, 0xAB, 0xF6, 0x7D, 0x87, 0xAA, 0xEA, 0xED, 0x55, 0xC1, 0xF7, 0x92, 0x00, 0xE1,
    0xB2, 0x89, 0x0B, 0xC8, 0x12, 0x54, 0x1F, 0x75, 0x82, 0x6A, 0x56, 0x2F, 0x48, 0xD7, 0x68, 0x57,
    0x13, 0xD5, 0x58, 0x0E, 0xA3, 0x92, 0xA1, 0x76, 0xB9, 0x07, 0x9D, 0x67, 0xD4, 0x70, 0x84, 0x90,
    0x1A, 0xEA, 0x22, 0x9D, 0xEE, 0xAE, 0xD1, 0xE9, 0xA4, 0x71, 0xCD, 0x61, 0x18, 0xD5, 0x24, 0xC7,
    0x59, 0xD3, 0xC5, 0x58, 0xDD, 0xE5, 0x67, 0xA9, 0xC5, 0xD2, 0x78, 0x76, 0x5A, 0x39, 0x93, 0xAE,
    0xD2, 0xD3, 0x39, 0xDA, 0x3B, 0x95, 0x21, 0x1E, 0x79, 0x4B, 0xE0, 0x03, 0x92, 0x00, 0x81, 0x2A,
    0xAE, 0x35, 0x6A, 0xE8, 0x59, 0xBE, 0x6D, 0x5D, 0x59, 0x3A, 0xBB, 0x99, 0x9D, 0x33, 0x78, 0x7B,
    0xD0, 0xE4, 0x2D, 0x32, 0xF6, 0x1E, 0x67, 0x1D, 0xB2, 0x39, 0xCB, 0x71, 0xA6, 0x1B, 0xD6, 0xD2,
    0xD6, 0xAD, 0xD1, 0xBE, 0xD6, 0xA9, 0x4E, 0x5B, 0xF5, 0x74, 0x1C, 0xD3, 0x51, 0xA3, 0x47, 0x27,
    0x35, 0xAA, 0x8E, 0x0E, 0xA8, 0x2A, 0xAB, 0xAA, 0x6B, 0xD7, 0xAA, 0xFA, 0x81, 0x24, 0xE0, 0x6D,
    0xD9, 0x6B, 0xAD, 0x4A, 0xF3, 0xEB, 0xAE, 0x65, 0xD5, 0xA5, 0xAF, 0x1B, 0xC6, 0xCE, 0x98, 0xAB,
    0x88, 0x4B, 0xAB, 0xD4, 0xEA, 0x9E, 0xFC, 0x83, 0xE3, 0xD4, 0x6E, 0x9D, 0x5D, 0x95, 0x41, 0x26,
    0xF7, 0xE0, 0x27, 0x73, 0xB7, 0xB5, 0x35, 0x5E, 0x1F, 0xAC, 0x33, 0x62, 0x59, 0xD0, 0x40, 0xE2,
    0xAD, 0xDE, 0xD2, 0x65, 0xF5, 0x78, 0xF5, 0xD1, 0x75, 0xEC, 0xD9, 0x75, 0xED, 0xA4, 0x6A, 0xBA,
    0x56, 0xA5, 0x6B, 0x40, 0x3F, 0x73, 0x9F, 0x72, 0xF3, 0x2B, 0x71, 0x8D, 0xB3, 0xEC, 0xAA, 0x3A,
    0x40, 0x0B, 0xEC, 0x29, 0xBA, 0x1C, 0x54, 0x75, 0xB5, 0x31, 0xB5, 0xB5, 0xE6, 0xE8, 0xD1, 0xAE,
    0x76, 0x14, 0x67, 0x0F, 0xDA, 0xE9, 0xA8, 0xB9, 0xCA, 0x51, 0x3A, 0xB4, 0x9C, 0xB3, 0x46, 0x8D,
    0xD5, 0xF7, 0x00, 0x80, 0x04, 0x7E, 0xDD, 0xDD, 0x75, 0xBF, 0xBF, 0xD7, 0x6F, 0xFB, 0x7B, 0xDD,
    0xBF, 0xDD, 0xBD, 0xAB, 0xDF, 0xF5, 0xF7, 0xFB, 0xEF, 0xDD, 0xF7, 0xD7, 0x55, 0xFD, 0xF7, 0x7E,
    0xA1, 0x8A, 0xE8, 0x82, 0x20, 0xDE, 0x71, 0x83, 0x0B, 0x0A, 0x73, 0xAC, 0x6B, 0xDF, 0x76, 0x26,
    0x77, 0xA4, 0xB0, 0x21, 0x24, 0x22, 0x2D, 0xA6, 0x51, 0x20, 0x28, 0xA8, 0xA3, 0x38, 0x51, 0xF9,
    0xAC, 0x30, 0xC7, 0x1C, 0x2C, 0xD1, 0x79, 0x66, 0x12, 0x70, 0x8A, 0x36, 0x74, 0xC8, 0x36, 0xAD,
    0x5C, 0x4D, 0xB7, 0x1D, 0x80, 0x30, 0xE3, 0xA3, 0xFE, 0x3F, 0x6F, 0x66, 0xF3, 0x1C, 0x60, 0x30,
    0x83, 0x86, 0x46, 0xCA, 0xF8, 0x61, 0x33, 0x24, 0x05, 0x70, 0x54, 0x7F, 0xE6, 0x83, 0x1E, 0xD7,
    0x9D, 0x61, 0x0C, 0x01, 0x34, 0xCE, 0x16, 0x58, 0x01, 0x4C, 0xEB, 0xB1, 0x78, 0x1C, 0xCD, 0xB7,
    0x66, 0x27, 0x52, 0x34, 0xBC, 0x2F, 0x03, 0x42, 0x68, 0x80, 0x3F, 0x0E, 0x20, 0x00, 0x72, 0x09,
    0x5F, 0xDD, 0xAD, 0x4E, 0x5A, 0x79, 0xF8, 0x78, 0xC2, 0x04, 0x00, 0x40, 0x74, 0x83, 0x0A, 0xE4,
    0xE4, 0xBE, 0x8C, 0xB9, 0x0C, 0xF2, 0xE9, 0x55, 0xE7, 0x6D, 0xFA, 0xCE, 0x9B, 0xEF, 0x1E, 0x1E,
    0x47, 0x5F, 0x27, 0x65, 0x4D, 0x47, 0xDF, 0x84, 0x30, 0x7E, 0xA4, 0x55, 0x28, 0x48, 0xFA, 0xDA,
    0xDD, 0xED, 0xEE, 0x76, 0x06, 0x52, 0x68, 0x04, 0x8D, 0xC6, 0x24, 0x11, 0x69, 0x34, 0x64, 0xD1,
    0x68, 0x34, 0xDF, 0x6B, 0x16, 0x98, 0x38, 0xE8, 0x68, 0xD0, 0x07, 0x1B, 0x0B, 0x13, 0x15, 0x85,
    0x9B, 0x2F, 0x9E, 0x76, 0x3D, 0xD7, 0x85, 0xBA, 0xBA, 0x86, 0x1A, 0xF7, 0xD8, 0x5B, 0x5D, 0x89,
    0x28, 0x1A, 0x92, 0x4D, 0xC3, 0xB6, 0x2F, 0xDA, 0x1A, 0xCE, 0xD5, 0x5C, 0xDD, 0xB4, 0xC0, 0xBD,
    0xEA, 0x96, 0x65, 0x57, 0x9A, 0x8A, 0x35, 0xAD, 0xD5, 0xF3, 0x5B, 0x8D, 0x26, 0x64, 0x5F, 0xBF,
    0xE6, 0x7B, 0x68, 0xEF, 0x16, 0xD2, 0xD7, 0x7C, 0x4F, 0xF5, 0x94, 0xAA, 0x76, 0x4A, 0xEA, 0xBE,
    0xEE, 0x19, 0xA6, 0xA7, 0x49, 0xF9, 0x1B, 0xA9, 0x77, 0xCE, 0x78, 0x94, 0xF7, 0xD6, 0x9A, 0x21,
    0xCD, 0xB9, 0xB4, 0x65, 0x6E, 0xF4, 0xBC, 0xBB, 0x2C, 0xA3, 0xBD, 0xE9, 0x81, 0xD4, 0xBB, 0xD7,
    0x8B, 0xF6, 0x20, 0x2A, 0xFA, 0xF6, 0xAC, 0x06, 0x00, 0x00, 0x15, 0x26, 0xF0, 0xDD, 0xAF, 0xA3,
    0xB9, 0x66, 0x79, 0xCF, 0xE7, 0x03, 0xCC, 0xDE, 0xC1, 0x9D, 0x2C, 0x06, 0x99, 0xEB, 0x9F, 0x51,
    0x8E, 0xFF, 0x5A, 0x94, 0x4F, 0x87, 0xDC, 0x71, 0xD8, 0xAD, 0xC5, 0xE3, 0xB7, 0x19, 0x8C, 0xEA,
    0xDB, 0xD1, 0x62, 0xCC, 0xF6, 0x2C, 0x7A, 0x06, 0xEF, 0x42, 0xE9, 0x58, 0xF8, 0x8C, 0x50, 0x57,
    0x12, 0x77, 0x41, 0x3A, 0x3A, 0x28, 0x39, 0x6A, 0xB7, 0x96, 0x1F, 0xCB, 0x6F, 0xED, 0xFE, 0x5C,
    0xBD, 0xDA, 0xB6, 0xCC, 0x53, 0xCD, 0xB8, 0x87, 0x75, 0xEF, 0x27, 0xD1, 0xBC, 0x4F, 0x0B, 0x71,
    0xBC, 0x5C, 0x30, 0x51, 0x5C, 0x73, 0x69, 0xF6, 0x29, 0x8E, 0xE1, 0x59, 0x9E, 0xF7, 0x28, 0x9C,
    0x6C, 0xF9, 0x72, 0x9A, 0xB2, 0xB3, 0x29, 0xA5, 0x94, 0x52, 0x4A, 0xA1, 0x1B, 0x4C, 0xF7, 0x74,
    0x83, 0xBA, 0x0C, 0x21, 0x85, 0x6E, 0xCA, 0x8D, 0xF7, 0x02, 0x3D, 0x99, 0x79, 0xFA, 0x52, 0x3F,
    0x75, 0x19, 0xED, 0x6D, 0x27, 0xBE, 0x7F, 0x3F, 0x25, 0x27, 0x9D, 0x60, 0xFC, 0x86, 0xAB, 0x60,
    0xDE, 0x77, 0xF5, 0x00, 0x00, 0x00, 0x2A, 0x4C, 0x98, 0x30, 0x61, 0x02, 0x19, 0x48, 0x7F, 0xC0,
    0xDA, 0x6F, 0xC2, 0x78, 0x77, 0x8C, 0xAE, 0xE6, 0xD1, 0xCB, 0x33, 0x77, 0xCE, 0xE8, 0xDD, 0xD6,
    0x6D, 0xC2, 0x54, 0x52, 0x9E, 0xAA, 0xF7, 0x9A, 0x03, 0x29, 0x78, 0xF7, 0x5B, 0x67, 0xD1, 0x54,
    0x55, 0xA8, 0x2A, 0xB4, 0xA2, 0xC7, 0x57, 0x97, 0xB1, 0xEA, 0xA3, 0x7A, 0xE4, 0xD7, 0xB2, 0x32,
    0x7A, 0xF2, 0xB2, 0xF4, 0xAE, 0xEE, 0x70, 0x3E, 0x54, 0x95, 0x3A, 0x91, 0x95, 0x9E, 0x6C, 0xBB,
    0x7C, 0x8A, 0x86, 0xAC, 0x19, 0x54, 0xAC, 0x7D, 0x66, 0xD6, 0x6C, 0x5E, 0xB1, 0x34, 0xD7, 0xEE,
    0xE3, 0x7C, 0x42, 0x4B, 0x5B, 0x29, 0xCB, 0x31, 0x4F, 0x59, 0x2D, 0x8C, 0xA1, 0x91, 0x45, 0x71,
    0x1E, 0x5B, 0x92, 0x84, 0x65, 0x5B, 0x70, 0x2C, 0x58, 0xCE, 0xF3, 0xB8, 0xA4, 0xA3, 0x99, 0xA6,
    0x69, 0xB2, 0xDF, 0x77, 0xA5, 0xDC, 0xA5, 0x2D, 0xA5, 0x94, 0xCD, 0x55, 0x82, 0x42, 0xD6, 0x99,
    0xA2, 0x73, 0x35, 0x4B, 0xB5, 0x9A, 0xB2, 0xA5, 0xDB, 0x54, 0x5B, 0x1B, 0x39, 0x11, 0x5A, 0xAE,
    0xA0, 0x88, 0xCC, 0x63, 0x18, 0xF5, 0x30, 0x23, 0xAA, 0x54, 0x99, 0x46, 0x25, 0x4C, 0xF1, 0x7D,
    0xC5, 0xA7, 0x4E, 0xDD, 0xD3, 0xC3, 0xF4, 0x30, 0xD3, 0xD3, 0x3D, 0x3D, 0x8C, 0xB9, 0xE2, 0x5A,
    0xB5, 0xB0, 0xB7, 0x1B, 0xC6, 0xFB, 0xC4, 0xDB, 0x77, 0x0C, 0xA3, 0x4E, 0x9D, 0x95, 0x27, 0x73,
    0x53, 0x60, 0x00, 0x00, 0x00, 0x15, 0xF0, 0xFF, 0xB2, 0xEA, 0x35, 0xF6, 0x7F, 0xDD, 0xF8, 0x0F,
    0x0A, 0x7F, 0x56, 0xA7, 0x4F, 0x9C, 0x1B, 0xD2, 0x46, 0x90, 0xA6, 0x4C, 0xCD, 0xC1, 0xDA, 0x6A,
    0xD0, 0x71, 0x8C, 0xFB, 0x58, 0xCC, 0xFA, 0x5E, 0x73, 0x7F, 0xFA, 0x23, 0x61, 0x30, 0xA6, 0x73,
    0x00, 0xFE, 0xFA, 0x66, 0x34, 0x09, 0x6D, 0x65, 0xA4, 0x8B, 0x8C, 0x47, 0x7C, 0xDF, 0x69, 0xCD,
    0x7E, 0x27, 0x0C, 0xF2, 0x90, 0x32, 0x60, 0x81, 0xB3, 0x56, 0x48, 0x3F, 0x67, 0x51, 0xD7, 0x67,
    0xBE, 0xD0, 0x6B, 0xE6, 0x20, 0x99, 0xD6, 0xB3, 0x54, 0x00, 0x8A, 0x09, 0x11, 0x81, 0x1F, 0x67,
    0x63, 0x3E, 0x47, 0x86, 0xAC, 0xEA, 0x12, 0x27, 0xA9, 0x2E, 0x6E, 0x0F, 0x41, 0x98, 0xC0, 0x33,
    0xCE, 0x72, 0x9F, 0x26, 0xAF, 0x86, 0x1B, 0x37, 0x30, 0x4F, 0x0A, 0xF3, 0x29, 0x50, 0x15, 0x50,
    0x57, 0xA7, 0xFC, 0xD4, 0xC9, 0x1B, 0xB9, 0x28, 0xDC, 0x21, 0x51, 0x18, 0x58, 0xAE, 0xD0, 0xF2,
    0xF4, 0xE7, 0xF2, 0x63, 0x18, 0x0D, 0xAA, 0xA9, 0x87, 0x14, 0xD2, 0x9A, 0xE2, 0x48, 0x01, 0x8E,
    0xF6, 0x20, 0x8E, 0xC5, 0x75, 0x6F, 0x7B, 0x6F, 0xF6, 0x88, 0x21, 0x00, 0xC4, 0xE1, 0x0D, 0x67,
    0x71, 0x00, 0xDA, 0xFD, 0x2D, 0x8E, 0x0A, 0x67, 0xEC, 0x92, 0x4A, 0x41, 0xF9, 0xD9, 0x89, 0xC2,
    0x34, 0xD0, 0x04, 0x81, 0xE1, 0x06, 0x57, 0x19, 0x93, 0x9F, 0x1B, 0xB3, 0x2C, 0xB7, 0xCD, 0x20,
    0xB0, 0x0F, 0xDF, 0xDE, 0xAD, 0x08, 0x35, 0x00, 0x7C, 0xD8, 0x46, 0xDF, 0x18, 0x48, 0x77, 0x72,
    0x50, 0x39, 0x3C, 0x1C, 0x09, 0x14, 0x62, 0x8A, 0x30, 0xA5, 0x60, 0x5C, 0x3B, 0xD3, 0x6E, 0xAD,
    0x7F, 0x7A, 0x79, 0x96, 0x6E, 0x66, 0xB8, 0xED, 0x5F, 0x6E, 0xAB, 0x6F, 0xDF, 0xA1, 0x5D, 0x85,
    0x0F, 0x57, 0xAF, 0xFA, 0xAC, 0xDA, 0xDB, 0x7E, 0xFF, 0x7F, 0x83, 0x00, 0xE0, 0x36, 0x13, 0x61,
    0x4C, 0xA0, 0x3C, 0xBA, 0xE5, 0xE0, 0x87, 0xEF, 0x7D, 0xFA, 0x4E, 0xEE, 0x27, 0x3D, 0x29, 0xBC,
    0x09, 0xC1, 0xA7, 0x07, 0x16, 0x28, 0x5B, 0x11, 0xF9, 0x2F, 0x4B, 0xDB, 0x03, 0x22, 0xAF, 0x1E,
    0x30, 0x5C, 0x01, 0x02, 0xFB, 0xED, 0x24, 0xD8, 0xB9, 0x4C, 0x38, 0xAE, 0xF7, 0x39, 0xEC, 0xC6,
    0xAB, 0x3B, 0xC1, 0xCF, 0xA6, 0xD2, 0x4A, 0xE6, 0xF7, 0x7A, 0x07, 0x4C, 0xC5, 0xA9, 0xA6, 0xB9,
    0x81, 0x68, 0x77, 0x0D, 0xBF, 0x01, 0xD3, 0x4E, 0x36, 0x20, 0xAB, 0xAE, 0x80, 0xEE, 0x7A, 0xC4,
    0xC1, 0x26, 0xA0, 0x76, 0x7E, 0x17, 0xD3, 0x83, 0xA8, 0x70, 0x94, 0x75, 0x41, 0x11, 0xE5, 0x55,
    0xC6, 0x6B, 0xAD, 0x6B, 0x42, 0x0E, 0xFA, 0x61, 0xCC, 0x80, 0x16, 0x38, 0xA6, 0x41, 0x9B, 0xE5,
    0x2F, 0x97, 0x2D, 0xC5, 0xE6, 0xEE, 0xCE, 0x4B, 0x1D, 0xBF, 0x5E, 0x79, 0xEE, 0x67, 0xE0, 0x60,
    0x94, 0xD0, 0xD3, 0x04, 0x8C, 0xE7, 0x72, 0x02, 0x82, 0x23, 0xDC, 0x31, 0x30, 0xB3, 0x9B, 0x62,
    0xF6, 0x8D, 0x38, 0xDD, 0xCD, 0x40, 0xA1, 0x0E, 0x89, 0x25, 0xCD, 0x7D, 0x3B, 0x0E, 0x7D, 0x72,
    0x8E, 0x79, 0x9E, 0x7E, 0x4D, 0x2F, 0x8C, 0x18, 0x2C, 0x20, 0x07, 0x54, 0x3B, 0x54, 0xE2, 0x99,
    0xB0, 0x0F, 0xE0, 0xD1, 0xE3, 0xD6, 0x25, 0x71, 0x81, 0x03, 0xC1, 0x45, 0x12, 0x56, 0xBC, 0xBF,
    0x43, 0x43, 0xFE, 0x9F, 0xEF, 0x32, 0x5C, 0x11, 0x9F, 0x3A, 0xCF, 0x9F, 0x21, 0xF5, 0x29, 0xFF,
    0xC7, 0x07, 0x2B, 0x67, 0x40, 0x58, 0x03, 0x38, 0x34, 0x2B, 0x76, 0xEE, 0x0C, 0x1C, 0x10, 0x2E,
    0x4F, 0x57, 0x12, 0x7D, 0xDE, 0xA9, 0xCB, 0x42, 0x45, 0x52, 0xE2, 0x8B, 0xCD, 0xE7, 0x0A, 0x5C,
    0xEF, 0x17, 0x9D, 0xCA, 0xC9, 0xDD, 0xDE, 0x65, 0xCF, 0x6D, 0x4F, 0x9F, 0xD6, 0xE1, 0xF3, 0x7F,
    0x23, 0x7B, 0x65, 0xB0, 0x07, 0xDC, 0x65, 0x82, 0xE7, 0x0A, 0x28, 0x7F, 0x9C, 0x2B, 0x79, 0x06,
    0xA9, 0x0F, 0xFF, 0x49, 0x70, 0x23, 0x84, 0xB6, 0x80, 0x8B, 0x52, 0x06, 0x0F, 0x06, 0x3C, 0xE1,
    0x42, 0x79, 0x21, 0xBC, 0xF9, 0x75, 0x34, 0xE0, 0xC7, 0x2E, 0xC9, 0x91, 0x79, 0x7E, 0x8C, 0xE7,
    0x19, 0xA0, 0xE3, 0x2F, 0x24, 0xC0, 0xDC, 0x86, 0x83, 0x68, 0x40, 0x3A, 0x70, 0xE2, 0x7A, 0x00,
    0xC0, 0x52, 0xD5, 0x0E, 0x3D, 0xA6, 0x80, 0x12, 0xF5, 0x85, 0x11, 0x7D, 0xF2, 0xBE, 0x5F, 0x39,
    0xE8, 0xA6, 0xFA, 0x34, 0x01, 0xCA, 0x67, 0x92, 0x35, 0xE1, 0xA0, 0xE1, 0x1E, 0x4B, 0x4F, 0xF6,
    0xBC, 0x49, 0xAD, 0xCD, 0x74, 0x7A, 0xF5, 0xE2, 0x20, 0x95, 0xF2, 0xD6, 0x84, 0x61, 0xF8, 0x5A,
    0x8C, 0xCA, 0x06, 0x63, 0x9E, 0xF0, 0x69, 0x53, 0x51, 0x7E, 0x1F, 0x15, 0x78, 0x23, 0xF2, 0x12,
    0x33, 0x14, 0x7A, 0x84, 0x70, 0x62, 0xFD, 0x37, 0x33, 0x2A, 0x64, 0x96, 0x27, 0xB9, 0xFF, 0x7F,
    0xAD, 0xB6, 0x9E, 0x20, 0x44, 0x00, 0xC8, 0xC7, 0x01, 0x44, 0x42, 0x21, 0x24, 0x4E, 0xCE, 0xA1,
    0xD9, 0x44, 0xE3, 0x25, 0x4C, 0x91, 0x6F, 0xED, 0xD4, 0x59, 0xF0, 0xDB, 0x9F, 0xE5, 0x1E, 0x71,
    0xBF, 0x15, 0xB5, 0x77, 0x7D, 0xBB, 0xFF, 0xFC, 0xF8, 0x11, 0x65, 0x26, 0xBC, 0xD2, 0xFD, 0xEF,
    0xBE, 0xBE, 0x7B, 0x8F, 0x6D, 0x57, 0x55, 0xD0, 0xE1, 0x57, 0x0A, 0x13, 0x00, 0x00, 0xA0, 0x40,
    0x59, 0x83, 0xE8, 0xBE, 0x1A, 0x4F, 0x3C, 0x0B, 0xBA, 0x66, 0x27, 0xB9, 0x95, 0x4E, 0x50, 0xFD,
    0x5C, 0x92, 0x9E, 0x1C, 0x1C, 0x7E, 0xA5, 0x13, 0x54, 0x2F, 0x33, 0xFF, 0x5A, 0xF7, 0xA7, 0x65,
    0xBB, 0xC9, 0x4A, 0x35, 0xA8, 0xCF, 0x8A, 0x56, 0x59, 0xDF, 0x04, 0xDE, 0x3F, 0xE0, 0x8F, 0xE4,
    0xF7, 0x89, 0xAE, 0xCD, 0xBA, 0x5A, 0xB5, 0xA0, 0x06, 0xC9, 0xAF, 0x1D, 0x57, 0xCF, 0x0D, 0x9F,
    0xEF, 0x8E, 0x44, 0xE7, 0x73, 0x47, 0xA0, 0xA2, 0xF0, 0x69, 0xA9, 0xF1, 0xAB, 0xA6, 0xA8, 0xEC,
    0xEB, 0xE2, 0xEB, 0x9A, 0x43, 0xDF, 0x03, 0x2B, 0xD3, 0x55, 0x1F, 0x29, 0x67, 0x62, 0xE1, 0xE3,
    0x02, 0x74, 0xE8, 0x8B, 0x44, 0xE1, 0x52, 0x67, 0x4A, 0x1A, 0x2F, 0x4F, 0xE2, 0x55, 0xEB, 0x21,
    0xF7, 0x2E, 0x79, 0x11, 0x6E, 0xD8, 0x6E, 0x60, 0x3F, 0x0E, 0x9F, 0xCD, 0xE7, 0xF2, 0x9F, 0xE2,
    0xC1, 0xE4, 0x52, 0x37, 0xD9, 0xC0, 0xE6, 0xB0, 0x59, 0x40, 0x02, 0x8B, 0xCD, 0x02, 0x16, 0x3B,
    0x69, 0x1A, 0xA6, 0xC1, 0xFE, 0xDA, 0x03, 0xFB, 0x8C, 0x96, 0xBD, 0xFA, 0xD9, 0xD6, 0x8E, 0x8C,
    0xA3, 0xD9, 0x9F, 0xED, 0x7B, 0x96, 0xEF, 0x88, 0xF1, 0x5C, 0x34, 0x97, 0x3C, 0x79, 0xC7, 0xAD,
    0xAF, 0x7F, 0xEC, 0x28, 0x31, 0x62, 0xAB, 0x8A, 0x9E, 0x52, 0x34, 0xF7, 0xEE, 0xCA, 0xAF, 0xCA,
    0x96, 0x73, 0x79, 0x11, 0xDB, 0x58, 0x1F, 0x80, 0x01, 0xD1, 0x11, 0x38, 0x2E, 0x18, 0x48, 0x3C,
    0x1C, 0x24, 0x2A, 0xF4, 0x46, 0xA2, 0x43, 0x6E, 0x77, 0x24, 0x8E, 0x0B, 0x1A, 0x12, 0x67, 0x9B,
    0x2D, 0x4C, 0xB5, 0xBF, 0x4D, 0xE9, 0x6E, 0xA9, 0xBE, 0x63, 0x5B, 0x42, 0x13, 0xB6, 0x67, 0x0B,
    0x43, 0x38, 0xD2, 0x16, 0x99, 0xEA, 0x3B, 0xD7, 0x4B, 0x8D, 0x66, 0x67, 0x30, 0xFA, 0xB5, 0xF7,
    0x7C, 0x05, 0x6A, 0xE7, 0x9B, 0xE7, 0x54, 0x8D, 0x9A, 0xAF, 0x87, 0x29, 0x7E, 0x54, 0xC6, 0xE4,
    0x31, 0x6B, 0x90, 0xDD, 0xAF, 0xEE, 0xB0, 0x44, 0x8D, 0xCF, 0xDC, 0xF3, 0x75, 0xE4, 0xCF, 0x0B,
    0x97, 0x6F, 0xD4, 0xB9, 0x56, 0x07, 0x00, 0x00, 0x00, 0x15, 0x26, 0x00, 0x00, 0x00, 0x20, 0x3A,
    0xD6, 0xBD, 0x5C, 0xEE, 0x75, 0xF3, 0x3D, 0x15, 0x09, 0x7E, 0xF7, 0x2B, 0xC8, 0x4C, 0xCF, 0x71,
    0x6A, 0xB9, 0x4A, 0x15, 0x0A, 0xC5, 0x4A, 0x45, 0x4A, 0x3B, 0x37, 0x31, 0x8E, 0xE3, 0x7A, 0x27,
    0xD2, 0xFC, 0xE3, 0x38, 0xDC, 0xBC, 0xD0, 0xB8, 0xD5, 0xE2, 0x60, 0xE2, 0x79, 0x70, 0xB0, 0xA9,
    0xF4, 0x01, 0x4E, 0x4F, 0x8B, 0x7D, 0x7A, 0x1D, 0xD4, 0xA8, 0x3D, 0x1B, 0xDE, 0x60, 0x90, 0x34,
    0x02, 0xF3, 0x57, 0x99, 0xF9, 0x66, 0xB3, 0x67, 0x25, 0xB3, 0xD9, 0x07, 0xA7, 0xF1, 0x18, 0x8F,
    0xD1, 0xC7, 0x6F, 0x74, 0x3A, 0xD2, 0x70, 0x1B, 0xD7, 0xAD, 0x0E, 0x7A, 0xE2, 0x5B, 0x33, 0x5A,
    0x3B, 0xF7, 0xDE, 0x95, 0x01, 0x51, 0xF6, 0x3B, 0xC7, 0x17, 0x00, 0x00, 0x00, 0x50, 0x61, 0x02,
    0x00, 0xA0, 0xC3, 0x58, 0x7B, 0x41, 0xDF, 0x77, 0x1B, 0x15, 0x97, 0x8C, 0x15, 0xDF, 0x58, 0x7C,
    0x4E, 0x76, 0x10, 0xE8, 0x82, 0x4B, 0xDE, 0xE7, 0x2C, 0x91, 0x9B, 0xFA, 0x4E, 0x96, 0xFD, 0x28,
    0xD5, 0x91, 0x16, 0xB5, 0x18, 0x69, 0xE4, 0x5D, 0xA4, 0xBA, 0x89, 0x3C, 0x44, 0x44, 0x77, 0xF4,
    0x7C, 0x3D, 0xD4, 0x24, 0x33, 0xB5, 0x22, 0xE6, 0x2B, 0x69, 0x58, 0x66, 0xAB, 0x86, 0xA9, 0x61,
    0x6A, 0x98, 0xA8, 0x78, 0x3B, 0xD7, 0xBC, 0x67, 0xDB, 0x07, 0x89, 0x01, 0x70, 0x50, 0xD8, 0xEA,
    0x6F, 0x59, 0x6B, 0xA6, 0x46, 0x57, 0xE8, 0xEC, 0xDC, 0x11, 0x9E, 0xED, 0xFA, 0xA7, 0xF3, 0x4B,
    0xCF, 0x97, 0xA2, 0xBB, 0xB9, 0xDB, 0x13, 0xFC, 0x7D, 0x3C, 0x75, 0xFD, 0xB4, 0x85, 0x23, 0xA5,
    0x94, 0x52, 0x18, 0x6A, 0xD4, 0xA2, 0xC9, 0xF3, 0x26, 0xF7, 0xCB, 0x7B, 0xDA, 0x0C, 0x19, 0xE3,
    0x5F, 0x6F, 0x0B, 0x6A, 0xDA, 0x3C, 0x20, 0x72, 0xD7, 0x53, 0x60, 0xAD, 0xC7, 0x55, 0x6E, 0x07,
    0x22, 0x96, 0x63, 0xFF, 0x00, 0x00, 0xA8, 0x20, 0x90, 0x00, 0x01, 0xFA, 0x29, 0x47, 0x7B, 0x75,
    0xF9, 0x51, 0x73, 0x27, 0xDD, 0x35, 0x1C, 0x3A, 0xE6, 0x5C, 0xF6, 0xAC, 0xAE, 0xA5, 0x53, 0xF7,
    0xA0, 0x4F, 0x6A, 0x68, 0x15, 0xAF, 0x55, 0x53, 0x77, 0x2B, 0xAC, 0x6B, 0xAD, 0x24, 0xA7, 0xE6,
    0x4E, 0x5A, 0xED, 0x51, 0x6D, 0x14, 0xE8, 0x87, 0x33, 0x54, 0x96, 0x35, 0xB7, 0x67, 0x8D, 0x63,
    0xAD, 0xAA, 0x6A, 0x95, 0x76, 0xD7, 0x96, 0x5D, 0xEF, 0x99, 0x7A, 0xDA, 0x3D, 0x56, 0x3B, 0x6A,
    0xB4, 0x56, 0xB9, 0xB5, 0x1D, 0xBD, 0x7A, 0x56, 0xAB, 0x73, 0x58, 0x96, 0xF3, 0x12, 0x1B, 0xB8,
    0x80, 0x24, 0x40, 0x80, 0xA7, 0x3C, 0x65, 0x77, 0xFA, 0x1A, 0x00, 0x6F, 0x01, 0x35, 0xCB, 0xAA,
    0xB2, 0x61, 0x96, 0xE6, 0x38, 0xCB, 0x5E, 0x7B, 0xEB, 0xF8, 0xF4, 0x8C, 0x1E, 0xDD, 0x4E, 0xED,
    0xB6, 0xA3, 0x02, 0x1F, 0x90, 0x04, 0xC8, 0x19, 0x57, 0x59, 0xCD, 0x9E, 0xCD, 0xF5, 0xB4, 0x22,
    0x63, 0xB7, 0xD5, 0x43, 0x67, 0x95, 0x4E, 0x9B, 0x6F, 0xB8, 0x5C, 0x56, 0x97, 0xD6, 0xB0, 0xAA,
    0xCB, 0xD2, 0xF6, 0x3A, 0x2A, 0x3D, 0xAA, 0xCA, 0xAE, 0x41, 0xA0, 0xCA, 0x9E, 0xF5, 0xCC, 0xBD,
    0xBA, 0x87, 0x72, 0xC6, 0x14, 0x48, 0x02, 0x64, 0x0E, 0xA8, 0x71, 0xDA, 0x51, 0xE5, 0x54, 0x7D,
    0xD4, 0xA1, 0x3A, 0xAD, 0xC7, 0x73, 0xAA, 0xE7, 0x3A, 0xE3, 0x4C, 0x67, 0x8D, 0x55, 0x6B, 0x16,
    0x90, 0xEE, 0xE6, 0x19, 0x0E, 0x31, 0x1D, 0x7A, 0x00, 0xA7, 0xAC, 0x9A, 0x93, 0x4B, 0x2D, 0xCB,
    0xF6, 0x8C, 0x3D, 0xEC, 0xEA, 0x7F, 0xA5, 0x81, 0x04, 0x3E, 0xBF, 0xD3, 0x6A, 0x84, 0xDC, 0xB4,
    0x39, 0xC0, 0xCE, 0x03, 0x22, 0x20, 0x06, 0xC0, 0x75, 0x1C, 0x05, 0x01, 0x38, 0x93, 0x04, 0x57,
    0xCF, 0x1B, 0xD4, 0xC3, 0x88, 0xFB, 0x6B, 0xBD, 0xFF, 0xEB, 0xBD, 0xFB, 0x7E, 0xFB, 0xFA, 0x9F,
    0x6F, 0x3F, 0xE1, 0x00, 0xE2, 0x60, 0xCF, 0x5F, 0xA8, 0x13, 0x82, 0x51, 0x06, 0x14, 0x08, 0x1B,
    0x1C, 0x60, 0x5F, 0x06, 0x08, 0xFC, 0xF8, 0x11, 0x65, 0xA6, 0xB6, 0x77, 0xEF, 0xDA, 0x77, 0xC5,
    0xB4, 0x1F, 0xDD, 0xAF, 0x92, 0x0F, 0x00, 0xBE, 0x2B, 0xB8, 0x57, 0x1D, 0x41, 0x51, 0x5E, 0x59,
    0x02, 0xBA, 0xBE, 0x4E, 0x66, 0x3A, 0x22, 0xD5, 0x0E, 0x8F, 0x38, 0x19, 0x5F, 0x77, 0x61, 0xC8,
    0x80, 0x09, 0xC2, 0x82, 0xCD, 0x18, 0x17, 0x43, 0xD9, 0xD1, 0x74, 0xF6, 0xBC, 0xA8, 0xCD, 0x3C,
    0xD7, 0x05, 0xFC, 0xEF, 0xAD, 0xBF, 0xAA, 0xDB, 0x55, 0xAD, 0x1E, 0x3E, 0x7C, 0xFC, 0xAA, 0x55,
    0xC1, 0x88, 0xEF, 0x39, 0x88, 0x60, 0x00, 0x1B, 0x1C, 0xA0, 0x5F, 0xCE, 0x19, 0x82, 0xF0, 0x08,
    0x07, 0x00, 0x98, 0x97, 0xA1, 0x0E, 0xD4, 0xBB, 0xB7, 0xB8, 0x2B, 0xC2, 0x5B, 0xC0, 0x01, 0x29,
    0x93, 0xF5, 0x26, 0x0E, 0xBE, 0xDF, 0xE0, 0x01, 0xD1, 0xBB, 0xEF, 0x9C, 0xFE, 0xF2, 0xA6, 0xD8,
    0x66, 0x31, 0x22, 0xEE, 0x18, 0xC5, 0x02, 0x05, 0x56, 0x07, 0xC6, 0x12, 0x84, 0xA8, 0xD4, 0x3D,
    0xA3, 0xE4, 0xE1, 0x1A, 0x30, 0xC8, 0xB5, 0x80, 0x8B, 0x8E, 0x32, 0xDB, 0x28, 0x62, 0x33, 0xED,
    0x1B, 0x0A, 0x18, 0xA3, 0x8E, 0xBE, 0x5D, 0xEA, 0x3D, 0xAB, 0x28, 0x22, 0xB9, 0x17, 0x35, 0xB2,
    0x3A, 0x0F, 0xC3, 0xE3, 0xA2, 0x78, 0xDD, 0xD3, 0xEB, 0xDF, 0xE5, 0xB2, 0x15, 0x1E, 0x2C, 0xC9,
    0xB5, 0x7A, 0x68, 0x0B, 0xB5, 0xEF, 0x0C, 0x7B, 0xFF, 0x9F, 0xFD, 0x7D, 0x83, 0x1C, 0x96, 0xBE,
    0x80, 0x1E, 0x98, 0x44, 0xB5, 0x1E, 0x29, 0xC1, 0x01, 0xD3, 0x0E, 0x0D, 0xC7, 0x3B, 0x42, 0xFD,
    0xA2, 0x1A, 0x77, 0x04, 0x06, 0xBF, 0x28, 0x8F, 0x3E, 0xE6, 0x80, 0x21, 0x84, 0xC0, 0x49, 0x38,
    0x03, 0xAF, 0x6C, 0x77, 0x0C, 0x37, 0x63, 0x77, 0xF3, 0xBC, 0x2D, 0x54, 0xBE, 0x19, 0x7B, 0x4E,
    0x0C, 0x05, 0x30, 0x50, 0x0B, 0x92, 0xDE, 0xE6, 0x2B, 0x35, 0xA9, 0x65, 0x3D, 0x7F, 0xA7, 0x8E,
    0x3E, 0x5D, 0x5F, 0x6A, 0xCE, 0xF2, 0x23, 0xD1, 0x5F, 0xA1, 0xAA, 0x6A, 0xE5, 0xE1, 0xC3, 0xD7,
    0x6A, 0xC5, 0xFA, 0x75, 0xFD, 0x23, 0x28, 0x80, 0xFB, 0xA3, 0x07, 0x00, 0x6E, 0x59, 0x50, 0xC0,
    0x1C, 0xCE, 0xF8, 0x14, 0x42, 0x1A, 0xC7, 0x4D, 0xB0, 0xC7, 0xDB, 0xE6, 0x7D, 0xD9, 0x26, 0x85,
    0x3B, 0x2D, 0xDC, 0xE7, 0xD2, 0xB8, 0x73, 0xA1, 0x9D, 0xBC, 0x61, 0xBF, 0x8F, 0x8B, 0x0C, 0x6A,
    0x94, 0xBB, 0x3D, 0xF9, 0xDD, 0x8B, 0x83, 0x69, 0x2E, 0x4F, 0x1F, 0x8B, 0x37, 0x03, 0x81, 0xC9,
    0x33, 0x19, 0x7A, 0x62, 0xDE, 0x48, 0x9D, 0x42, 0x23, 0xDA, 0xCF, 0xE1, 0x98, 0x3F, 0xC2, 0x00,
    0x00, 0x1C, 0xF4, 0x92, 0x70, 0xD2, 0x42, 0x20, 0x32, 0x3F, 0x50, 0x06, 0xA2, 0x6F, 0xCD, 0x9A,
    0xCB, 0x6B, 0x74, 0xFA, 0x6A, 0xC2, 0xFB, 0xDC, 0x7B, 0x88, 0x83, 0x55, 0x28, 0x72, 0x24, 0x24,
    0x0E, 0x07, 0x1E, 0xE3, 0xAC, 0x61, 0x42, 0x20, 0xEE, 0xAE, 0x67, 0xD8, 0x91, 0xDD, 0x1D, 0xC2,
    0x20, 0x4B, 0xF3, 0xDC, 0x80, 0x78, 0x8C, 0x5B, 0x00, 0x02, 0x1C, 0xE7, 0x9D, 0xC4, 0xA6, 0xDB,
    0x5C, 0x59, 0x4E, 0x0C, 0x45, 0x90, 0x92, 0x4B, 0x9B, 0xDF, 0x66, 0xC4, 0xA0, 0x9D, 0x8E, 0xAE,
    0x60, 0xFF, 0x4D, 0xED, 0x40, 0x9C, 0x40, 0xD8, 0x2F, 0x22, 0x42, 0x3F, 0x1A, 0x1F, 0x1F, 0x49,
    0x60, 0x8D, 0x44, 0x41, 0x8C, 0xEC, 0x62, 0x37, 0xDA, 0x22, 0xF4, 0x51, 0x0B, 0xF8, 0xF6, 0xF5,
    0x3B, 0x87, 0x61, 0x50, 0x2A, 0x83, 0xCF, 0x2D, 0x6A, 0x8C, 0xE3, 0x5C, 0xEB, 0x5F, 0xF7, 0x5A,
    0x4D, 0xF0, 0x6B, 0xFB, 0x8E, 0xB5, 0xC6, 0xD5, 0x51, 0xB5, 0xE0, 0xDB, 0x08, 0x13, 0x00, 0x00,
    0x28, 0x00, 0x08, 0xF5, 0x7B, 0xA2, 0x7E, 0x97, 0x8C, 0x15, 0xDF, 0x13, 0xF5, 0xBB, 0x54, 0x62,
    0xD8, 0x32, 0x25, 0x32, 0x25, 0x32, 0x25, 0x56, 0x4A, 0xEC, 0x66, 0x5A, 0x7E, 0x77, 0x85, 0x4A,
    0x67, 0xB0, 0xD8, 0x3C, 0x7E, 0x2B, 0x32, 0x19, 0x14, 0x3F, 0x9B, 0x41, 0x1D, 0x79, 0xEF, 0x44,
    0xBE, 0x0F, 0xE5, 0x3B, 0xEE, 0xEE, 0x79, 0xE7, 0xAE, 0x9D, 0xDE, 0x16, 0x86, 0x8B, 0x7C, 0x4F,
    0xA1, 0xD0, 0xD2, 0x7D, 0x2D, 0x7A, 0x7C, 0x45, 0xCC, 0xBA, 0x7E, 0xBC, 0x9C, 0x2A, 0x7D, 0x8F,
    0x7D, 0x1D, 0xEF, 0xFD, 0xB2, 0x57, 0x66, 0xA9, 0xA3, 0x11, 0x54, 0xBA, 0xE6, 0xCA, 0x95, 0xDC,
    0xBD, 0x74, 0x5D, 0xDB, 0x12, 0xE6, 0x65, 0xAC, 0x88, 0x58, 0x19, 0x95, 0x31, 0xEF, 0xC9, 0x37,
    0xA6, 0xB1, 0x97, 0xD6, 0x5F, 0x35, 0x4D, 0x57, 0x15, 0x55, 0x65, 0xFF, 0xEA, 0x52, 0x4A, 0xD9,
    0xBD, 0xD5, 0xC9, 0xA1, 0x3B, 0x59, 0xFC, 0x36, 0x61, 0xB2, 0x99, 0xD9, 0x0D, 0x29, 0x45, 0xB3,
    0x21, 0xBB, 0x57, 0x29, 0x99, 0xF6, 0x0A, 0x81, 0xD9, 0xA6, 0x62, 0xAF, 0xA8, 0xCE, 0xBB, 0x97,
    0xBA, 0xE2, 0xE9, 0x7C, 0xC7, 0xF9, 0xEF, 0xCC, 0x82, 0xEC, 0xD4, 0xAC, 0x87, 0xC6, 0x40, 0x62,
    0xDE, 0x79, 0x74, 0x02, 0x00, 0x50, 0x61, 0x02, 0x00, 0x00, 0xE8, 0x29, 0xC0, 0x5E, 0x50, 0x38,
    0x21, 0xE7, 0x1B, 0xB5, 0x24, 0x20, 0x3F, 0x53, 0x97, 0xC5, 0xBB, 0x5A, 0x4C, 0x69, 0xEE, 0xCE,
    0xFF, 0x7C, 0x4D, 0x28, 0xA7, 0xBE, 0xA7, 0x03, 0xDF, 0xC2, 0x2B, 0xF6, 0x69, 0xA6, 0xE6, 0x63,
    0xF3, 0x38, 0x5C, 0xB8, 0xF3, 0xB5, 0xF7, 0xEC, 0x7D, 0xAE, 0xBA, 0xF8, 0xA9, 0x5C, 0x5A, 0x6E,
    0x92, 0xCD, 0x06, 0xC8, 0x14, 0xA6, 0xA9, 0x5E, 0x73, 0x0E, 0xFF, 0xD5, 0x34, 0xAD, 0xE7, 0x71,
    0xF2, 0xCB, 0x56, 0x3B, 0x6B, 0xED, 0x88, 0xD8, 0x5A, 0x59, 0x84, 0x9E, 0xB2, 0x62, 0xA8, 0xF4,
    0x59, 0xC6, 0xBD, 0x99, 0x79, 0x36, 0x2D, 0xAF, 0xA5, 0x77, 0xFF, 0x64, 0x56, 0x17, 0x6C, 0x24,
    0x6E, 0x18, 0x3D, 0x76, 0xFD, 0x37, 0x55, 0x63, 0xC7, 0x8C, 0x5A, 0x07, 0x23, 0x87, 0xBB, 0x0B,
    0x6E, 0xCC, 0x78, 0xAA, 0x4B, 0x17, 0x2D, 0x57, 0x2B, 0x4E, 0xBB, 0x3B, 0x5A, 0x7A, 0x1B, 0xBD,
    0x56, 0x6A, 0xEC, 0x16, 0x43, 0xE9, 0x15, 0xF1, 0xF6, 0xCD, 0xE9, 0xE9, 0xAB, 0xA5, 0x46, 0x6B,
    0x0F, 0xF7, 0x3D, 0xA7, 0x61, 0xC8, 0x9C, 0xF1, 0x46, 0x4D, 0xC9, 0xDD, 0x91, 0x88, 0xA1, 0x1A,
    0x2A, 0x45, 0x06, 0xDF, 0x59, 0x93, 0x81, 0x6F, 0xAB, 0xE9, 0x12, 0xC1, 0x74, 0x8E, 0xF7, 0x58,
    0x4D, 0x02, 0x02, 0xBD, 0x6F, 0xC7, 0xA1, 0x01, 0x00, 0x00, 0xA8, 0x30, 0x01, 0x00, 0x00, 0x9E,
    0xFD, 0x23, 0xFC, 0x06, 0x7D, 0xEF, 0x7B, 0x30, 0x81, 0x9F, 0x2D, 0x0D, 0x3B, 0xA7, 0x40, 0x9D,
    0xBA, 0xAF, 0xF3, 0x6E, 0xEF, 0x4E, 0x49, 0x4F, 0x66, 0xF5, 0x91, 0x2D, 0xBB, 0xE4, 0x46, 0x36,
    0x3D, 0x35, 0x35, 0xE6, 0x82, 0x93, 0xA3, 0x87, 0xD0, 0xE2, 0x35, 0x5C, 0x74, 0xA2, 0xA7, 0x55,
    0xF8, 0xDB, 0x09, 0x8A, 0x6D, 0x47, 0x78, 0xFE, 0xF9, 0xD0, 0xB2, 0x27, 0xD6, 0x33, 0xB7, 0x39,
    0x6C, 0x92, 0x41, 0x25, 0x29, 0xCB, 0xCE, 0xC6, 0x06, 0x2D, 0xB7, 0x43, 0xDC, 0x14, 0xCF, 0xA9,
    0xA0, 0xC1, 0x84, 0x2C, 0x51, 0xDF, 0x16, 0x73, 0x86, 0x5C, 0x2E, 0x5E, 0x31, 0xA2, 0xF9, 0xFC,
    0xF5, 0x05, 0x00, 0x00, 0x00, 0x00, 0x15, 0xF0, 0xB9, 0xAB, 0xAC, 0x56, 0x6F, 0xA7, 0xE6, 0x19,
    0xAC, 0x67, 0x09, 0x00, 0x4C, 0x9B, 0x68, 0x4E, 0xA1, 0x44, 0x1F, 0x08, 0x8B, 0x8D, 0x27, 0x58,
    0xF6, 0x0E, 0x30, 0xA6, 0xAA, 0xCD, 0x5B, 0xC9, 0xDE, 0x09, 0x30, 0xCF, 0x70, 0x2A, 0x1E, 0xD3,
    0x6C, 0xA1, 0x0E, 0xA3, 0x07, 0x00, 0x38, 0x37, 0xCA, 0x97, 0x6B, 0x05, 0x86, 0x0C, 0xD5, 0x1E,
    0x40, 0xF1, 0xF3, 0x48, 0x31, 0x0F, 0xC0, 0x14, 0x9E, 0xE6, 0x96, 0x9D, 0xD1, 0x03, 0x9B, 0xCA,
    0x86, 0x6C, 0xF4, 0x53, 0xE6, 0xB0, 0x78, 0xED, 0xA2, 0x64, 0x1E, 0x26, 0x08, 0x1D, 0x75, 0x1D,
    0x4F, 0xE3, 0xD0, 0x97, 0x47, 0xDE, 0xCC, 0x0D, 0xE8, 0x91, 0x09, 0x3C, 0x36, 0x54, 0x2C, 0x9E,
    0x12, 0x0A, 0x09, 0xE0, 0x39, 0xF1, 0x60, 0xF1, 0xCF, 0xC8, 0xAA, 0xC7, 0xE1, 0xBB, 0x05, 0x75,
    0xE2, 0x53, 0x83, 0x10, 0x00, 0xD0, 0x7F, 0x90, 0xC0, 0xB0, 0x36, 0xAE, 0x71, 0x88, 0x23, 0xDC,
    0x65, 0x7B, 0xBC, 0xB8, 0xA9, 0x9C, 0x41, 0x83, 0xCD, 0xA6, 0x3C, 0x9A, 0xDC, 0xAB, 0xDF, 0xD6,
    0xB1, 0x66, 0xFD, 0x0F, 0x0A, 0x70, 0x7B, 0x75, 0x38, 0xC2, 0x1B, 0x7A, 0x55, 0xC3, 0x0E, 0x20,
    0x3C, 0xA0, 0x02, 0x5F, 0xED, 0xF1, 0x31, 0x95, 0x87, 0x43, 0xCC, 0x3B, 0x5B, 0x6F, 0x4F, 0x7C,
    0xF2, 0xB8, 0x3D, 0x71, 0xBC, 0xF7, 0xFD, 0x3D, 0x38, 0x32, 0xC7, 0xC2, 0x54, 0x15, 0xFC, 0x0B,
    0x09, 0x10, 0x90, 0xC7, 0x9A, 0x25, 0x50, 0x2E, 0xED, 0xB6, 0x86, 0x57, 0xB3, 0xA6, 0x63, 0xD9,
    0xE9, 0x33, 0xFB, 0x2E, 0xDD, 0x83, 0x06, 0xE0, 0x74, 0xC1, 0xB2, 0xAA, 0x7A, 0x0E, 0x0B, 0x7B,
    0xB9, 0xB5, 0x6A, 0x1A, 0xED, 0x76, 0x4D, 0xAB, 0x54, 0x77, 0xCD, 0x5D, 0xDB, 0xF2, 0xA7, 0xC7,
    0xA3, 0xC0, 0x07, 0x24, 0x01, 0x62, 0xF7, 0x1C, 0x3C, 0xEB, 0xB3, 0x87, 0xE3, 0xEC, 0x36, 0x63,
    0x9E, 0x39, 0x4A, 0x6B, 0x68, 0xCF, 0x35, 0x39, 0xD5, 0x5E, 0xF9, 0x56, 0xCD, 0xEE, 0x28, 0xF0,
    0x00, 0x49, 0x80, 0x0C, 0xC8, 0x38, 0x76, 0xF5, 0x5C, 0xDD, 0xE5, 0x98, 0xEE, 0x0C, 0xE8, 0xDD,
    0x3D, 0xBB, 0x06, 0x76, 0xAC, 0x82, 0xAB, 0x1F, 0xAF, 0xF5, 0xD8, 0x69, 0x07, 0x78, 0xA6, 0xE5,
    0xB0, 0xE6, 0xB0, 0x9C, 0xC3, 0xA1, 0x9D, 0x35, 0xD6, 0x5B, 0xC0, 0x78, 0x80, 0x24, 0x40, 0xBA,
    0xC6, 0xAE, 0xB2, 0x8A, 0xD3, 0x55, 0x9C, 0x35, 0x78, 0x1A, 0x66, 0x55, 0xB9, 0x7A, 0x6D, 0x97,
    0xD0, 0xA9, 0xEE, 0x61, 0xCF, 0xE2, 0x1A, 0x67, 0x02, 0x49, 0x80, 0x40, 0xCD, 0x57, 0xA7, 0x76,
    0xFA, 0xB6, 0x44, 0x97, 0x5A, 0xAB, 0xBA, 0xAC, 0xC1, 0xA9, 0xB1, 0x1C, 0x05, 0xED, 0xBE, 0x05,
    0x92, 0x00, 0x01, 0x9F, 0x35, 0xBB, 0xEA, 0xD4, 0xAC, 0x53, 0x3D, 0xD3, 0xDD, 0xC0, 0x9C, 0x76,
    0x69, 0xC9, 0xEF, 0xD0, 0xE1, 0xDD, 0x6B, 0xF7, 0xE8, 0xD1, 0xA3, 0x1C, 0xAD, 0xD5, 0x29, 0x20,
    0x09, 0x10, 0x61, 0xD7, 0xDC, 0x8E, 0x12, 0xCA, 0xD7, 0xB4, 0xCB, 0xD6, 0xDE, 0xF1, 0xB4, 0x57,
    0xBB, 0x9D, 0xA7, 0xBF, 0x81, 0xC0, 0x07, 0x24, 0xF0, 0x7F, 0x3B, 0xFF, 0xBB, 0xB5, 0x6F, 0x7D,
    0x55, 0x3D, 0x21, 0x00, 0x40, 0x78, 0x0E, 0x98, 0x41, 0x31, 0x9E, 0x07, 0x90, 0x17, 0xB6, 0x7E,
    0x07, 0x12, 0xC7, 0x50, 0x7A, 0x37, 0x87, 0x20, 0x00, 0xAB, 0xEF, 0xDE, 0xEA, 0xAE, 0xD5, 0xD3,
    0xF6, 0x00, 0xB0, 0x5F, 0x77, 0xF8, 0x84, 0x04, 0x96, 0x49, 0x75, 0xE4, 0x87, 0xC3, 0xC7, 0x88,
    0x5C, 0x3B, 0xF1, 0x47, 0x32, 0xD3, 0xE3, 0xB1, 0xF3, 0x71, 0x28, 0x6D, 0x74, 0x2E, 0xF0, 0x25,
    0x0E, 0x11, 0x25, 0xC0, 0x30, 0x1A, 0xDF, 0x71, 0x95, 0xE7, 0x32, 0x60, 0xDB, 0xD3, 0x6F, 0xD6,
    0xEB, 0xC3, 0x61, 0x3F, 0xB6, 0xD9, 0x81, 0x7C, 0xEC, 0x7E, 0xED, 0xB7, 0xEB, 0x1E, 0x5C, 0xEB,
    0x55, 0xA4, 0x56, 0x79, 0xF8, 0xF0, 0x43, 0x6D, 0xAC, 0xAA, 0x16, 0x54, 0xF4, 0xA7, 0x2E, 0xB7,
    0xDE, 0xD3, 0xCE, 0x7D, 0x01, 0xBA, 0xBC, 0xE6, 0xA6, 0x87, 0x10, 0xEC, 0xE0, 0x92, 0x2F, 0xE6,
    0xA1, 0x11, 0x33, 0x43, 0x28, 0xD0, 0x41, 0x20, 0x80, 0x96, 0x8B, 0x4F, 0x7B, 0xF0, 0x45, 0x80,
    0x4D, 0x38, 0xDC, 0x45, 0x8C, 0x28, 0x68, 0x46, 0x71, 0x63, 0x10, 0xAA, 0x02, 0xFE, 0x80, 0x4B,
    0x03, 0x10, 0x02, 0x9B, 0x74, 0x13, 0x07, 0x2A, 0x20, 0x24, 0xBF, 0x46, 0x0C, 0x17, 0x60, 0x12,
    0x0C, 0xD0, 0xDD, 0x4D, 0x20, 0xC4, 0x26, 0xE5, 0xD9, 0xA5, 0x0F, 0xB0, 0x8F, 0xC5, 0xCC, 0xC0,
    0x74, 0x4C, 0x76, 0x42, 0x88, 0x2B, 0x87, 0xCA, 0x39, 0xB6, 0xE7, 0x51, 0x3F, 0x6A, 0x45, 0x33,
    0x6C, 0x75, 0x9B, 0xBC, 0xAB, 0xD6, 0xC1, 0x10, 0x05, 0xFF, 0xAA, 0x95, 0xE1, 0x50, 0x0E, 0xFF,
    0x5D, 0x8F, 0x78, 0xB4, 0xEF, 0x7C, 0x76, 0x7D, 0xE0, 0xDF, 0xCF, 0xCC, 0x20, 0xDE, 0x00, 0x1C,
    0x90, 0xDD, 0x75, 0x07, 0x47, 0x4C, 0x1E, 0x7E, 0x6C, 0x0C, 0xAF, 0x0F, 0xCA, 0x63, 0x14, 0x34,
    0xEA, 0xB9, 0x45, 0x4D, 0x23, 0x22, 0x24, 0x46, 0xE7, 0xEF, 0xC7, 0x61, 0x44, 0xC0, 0xE1, 0xE6,
    0x89, 0xDC, 0xA3, 0xFA, 0x80, 0xEC, 0xAE, 0x33, 0x2E, 0x02, 0x18, 0xD2, 0x09, 0xEF, 0x37, 0x08,
    0x00, 0xD7, 0x06, 0x40, 0x7B, 0x48, 0xED, 0xDC, 0xB9, 0x0B, 0xBF, 0x6F, 0xA9, 0x56, 0xF4, 0xE1,
    0x83, 0x09, 0x13, 0x00, 0x80, 0x3D, 0x00, 0x76, 0x60, 0x67, 0x16, 0x5A, 0x62, 0xA6, 0x78, 0xF1,
    0x9C, 0x59, 0xDE, 0x45, 0xA1, 0x12, 0x4F, 0x5D, 0x19, 0x47, 0x5D, 0x46, 0xAF, 0x83, 0xF0, 0x42,
    0xA1, 0x74, 0x9C, 0x53, 0xFB, 0x3A, 0xF7, 0xE1, 0xE1, 0x88, 0xA6, 0xAB, 0xCC, 0xA2, 0x51, 0x5B,
    0x35, 0x66, 0xF5, 0x15, 0x97, 0x83, 0x4F, 0xE8, 0x2A, 0x6B, 0x8F, 0x7B, 0xFE, 0x3A, 0x11, 0x71,
    0xB4, 0xB2, 0x9F, 0xC3, 0x99, 0x99, 0x66, 0x9A, 0xE6, 0x6B, 0xDE, 0x9D, 0x23, 0x4B, 0xAA, 0xAE,
    0xE9, 0x9A, 0xAE, 0xA9, 0xDA, 0x5A, 0xB2, 0xDF, 0x87, 0xEB, 0x99, 0x6E, 0xE9, 0xD5, 0xED, 0x36,
    0xAF, 0xA6, 0x18, 0xF4, 0x74, 0x3A, 0x31, 0xF3, 0x68, 0x22, 0x72, 0x3E, 0x11, 0x5B, 0xDF, 0x2A,
    0xEF, 0x3A, 0x7E, 0x1C, 0xA1, 0xB5, 0xE2, 0x53, 0x9D, 0xBA, 0xC2, 0xF3, 0x7C, 0x9F, 0x4A, 0xD1,
    0xBF, 0x8C, 0x0A, 0x00, 0x74, 0x00, 0x80, 0x0A, 0x13, 0x00, 0x00, 0x00, 0x78, 0xD5, 0x75, 0x4E,
    0xCB, 0x80, 0x1C, 0xB9, 0xB1, 0xFA, 0xBD, 0xA0, 0x6F, 0x67, 0x8E, 0x6B, 0xDD, 0x73, 0xF7, 0x6E,
    0xB4, 0x7A, 0x8D, 0x9C, 0x7B, 0x66, 0xC5, 0x54, 0x38, 0x8E, 0x7D, 0x68, 0x70, 0x65, 0xE0, 0x74,
    0xAC, 0x69, 0x0A, 0xED, 0xD9, 0xB3, 0x55, 0x74, 0x17, 0x7B, 0xE7, 0x88, 0x17, 0x2D, 0xB6, 0x5E,
    0x3E, 0xA1, 0x5E, 0x57, 0xA1, 0x12, 0xB1, 0x2A, 0xCD, 0xA4, 0x65, 0x2B, 0xDD, 0x42, 0x56, 0xB9,
    0x42, 0x56, 0xA6, 0x8F, 0x9A, 0x60, 0xAF, 0x2D, 0x52, 0xA3, 0xBA, 0x55, 0x31, 0xFD, 0x91, 0x6B,
    0x0B, 0xA5, 0x3D, 0x66, 0x7F, 0x18, 0xB3, 0xEB, 0xB5, 0x63, 0x55, 0x3F, 0x59, 0x59, 0xAE, 0x5D,
    0x3B, 0x75, 0xC0, 0xE8, 0xCB, 0x74, 0x67, 0x98, 0x1E, 0x35, 0xC1, 0x37, 0x77, 0xFF, 0xDC, 0x4C,
    0x30, 0xD1, 0x0E, 0xD0, 0xD0, 0x13, 0xF9, 0xB4, 0xD9, 0xE5, 0x04, 0x00, 0x00, 0xA8, 0x30, 0x01,
    0x00, 0x00, 0xE4, 0x19, 0xC4, 0xAF, 0x0B, 0x15, 0xCA, 0xF7, 0xC9, 0x73, 0x4E, 0x99, 0x19, 0x95,
    0x88, 0x95, 0xD0, 0x6A, 0xA8, 0x4C, 0xA7, 0xE2, 0x45, 0xD5, 0x6C, 0xD7, 0x31, 0x99, 0xA1, 0x7B,
    0xD1, 0x95, 0x0D, 0x6E, 0x1B, 0xC9, 0xE5, 0xAD, 0xC2, 0x6F, 0xAC, 0xBA, 0x6B, 0xEF, 0xB1, 0xA3,
    0x9C, 0xBC, 0x93, 0x83, 0xD7, 0xE1, 0xAC, 0xAA, 0xA9, 0x17, 0xB3, 0xBE, 0x90, 0x67, 0xD5, 0x43,
    0x0D, 0xE3, 0x44, 0xBF, 0x97, 0xBD, 0xEE, 0xCE, 0x7C, 0xF9, 0x7A, 0xF3, 0x63, 0xE8, 0xEF, 0x4C,
    0xD5, 0xF4, 0xDD, 0xD4, 0x6B, 0x8C, 0xA3, 0xB0, 0xE7, 0x2E, 0x33, 0xFC, 0xAA, 0xF4, 0x9F, 0x8B,
    0x47, 0x78, 0xF7, 0x7C, 0xC7, 0x78, 0xBC, 0xB7, 0x85, 0x7E, 0x72, 0xFE, 0x2D, 0x7F, 0xA5, 0x03,
    0xE7, 0xD7, 0xEF, 0x7A, 0x17, 0x09, 0x99, 0xBE, 0x98, 0x7D, 0xAD, 0x71, 0x43, 0x40, 0xEF, 0x03,
    0x00, 0x00, 0x54, 0x98, 0x00, 0x00, 0x00, 0x00, 0x80, 0x1D, 0xC8, 0x9B, 0xED, 0xFC, 0x8A, 0x2F,
    0xB3, 0x41, 0xE3, 0x77, 0xE2, 0x8E, 0xEF, 0xB9, 0xCE, 0x63, 0x3D, 0xCC, 0xF4, 0x37, 0xD7, 0xB9,
    0x57, 0xEF, 0xEA, 0x3A, 0xA3, 0x46, 0x3B, 0x7E, 0x71, 0x1D, 0xD7, 0x71, 0x1D, 0xD7, 0x34, 0x4C,
    0xE3, 0x90, 0x13, 0xE9, 0x63, 0x62, 0xD6, 0xF3, 0x27, 0x34, 0x69, 0x24, 0xE3, 0x68, 0x72, 0x69,
    0xFB, 0xF2, 0x34, 0xAD, 0xB7, 0x47, 0x5B, 0xCF, 0xE9, 0x6D, 0xAC, 0xB7, 0x4B, 0xAE, 0xD2, 0x9D,
    0xEA, 0x67, 0x78, 0xDD, 0xCF, 0x56, 0x5D, 0x43, 0xCA, 0x9A, 0x97, 0xF1, 0x3B, 0xAD, 0xC0, 0x7D,
    0x60, 0xAD, 0x8C, 0x96, 0xCF, 0x16, 0xF4, 0xDF, 0xA1, 0x31, 0x62, 0xFC, 0x57, 0x63, 0xA0, 0xFD,
    0x2C, 0x30, 0x01, 0x00, 0x00, 0x50, 0x01, 0x7F, 0xDC, 0x3A, 0xA8, 0x27, 0xE4, 0x20, 0x07, 0xE1,
    0x63, 0x4E, 0x47, 0x7A, 0xAB, 0xA2, 0x2A, 0xDD, 0x25, 0x8C, 0x96, 0x71, 0xF2, 0x75, 0x47, 0xBD,
    0x7B, 0xCF, 0xBC, 0xAE, 0xE1, 0xCE, 0x11, 0xC2, 0x6A, 0xEE, 0x1C, 0x68, 0x41, 0x59, 0x54, 0x46,
    0x20, 0x55, 0xC5, 0x4B, 0x75, 0x8F, 0x4A, 0xEA, 0x73, 0xA0, 0xE4, 0xB9, 0x71, 0x98, 0xF4, 0x44,
    0x05, 0xD4, 0xFC, 0x49, 0xFA, 0xA5, 0x7B, 0xFE, 0xE6, 0x7F, 0xEE, 0xA8, 0x38, 0x2B, 0x94, 0xC1,
    0x69, 0x79, 0x00, 0xF8, 0x31, 0x30, 0x7D, 0xF5, 0x0C, 0x77, 0x02, 0xA2, 0x61, 0xD5, 0xB0, 0x33,
    0x3C, 0x40, 0xBA, 0xA6, 0x38, 0x02, 0x61, 0x06, 0x29, 0x0F, 0x00, 0xF0, 0x66, 0x52, 0xB8, 0xAF,
    0x34, 0x10, 0x5C, 0xAB, 0x4C, 0xC7, 0x10, 0xDA, 0xC8, 0x39, 0x7D, 0x9E, 0xCF, 0x83, 0x4B, 0xB9,
    0x79, 0xEE, 0xB8, 0xDF, 0x1A, 0xBD, 0xDE, 0xFA, 0xF3, 0x3F, 0xC2, 0x77, 0x6A, 0x44, 0xF4, 0xAF,
    0x68, 0x55, 0xD5, 0x2E, 0x7C, 0xF8, 0xA1, 0x6A, 0x0D, 0x8E, 0x35, 0xC8, 0x4B, 0xA1, 0x18, 0x88,
    0x1C, 0x51, 0x75, 0xBB, 0xB7, 0x0E, 0xA2, 0x01, 0x6B, 0x5C, 0xB4, 0x18, 0xF3, 0x2F, 0x03, 0x9C,
    0x47, 0x85, 0x74, 0xF8, 0x18, 0x15, 0xB5, 0x54, 0x47, 0x3E, 0x60, 0xAF, 0x4F, 0x23, 0x93, 0x7F,
    0x12, 0xB6, 0xD3, 0xFB, 0xBB, 0xB1, 0x1F, 0x1C, 0x55, 0x14, 0x22, 0xCF, 0xF9, 0x95, 0x0F, 0x0F,
    0xCC, 0xCD, 0x5C, 0xC3, 0x21, 0xE9, 0x45, 0x11, 0xCE, 0xD5, 0xA8, 0x07, 0x39, 0x38, 0xE4, 0xD5,
    0x33, 0x7B, 0x9C, 0xA2, 0x51, 0x2D, 0xF8, 0xF0, 0xFF, 0xDE, 0xA9, 0xD2, 0x83, 0x75, 0x40, 0x42,
    0xFA, 0xE5, 0x6E, 0x98, 0x49, 0x6C, 0x54, 0xA8, 0x0A, 0xC5, 0x33, 0xED, 0x66, 0x62, 0xD0, 0xC7,
    0x33, 0xE6, 0x45, 0x86, 0x00, 0x2B, 0x35, 0x38, 0x9D, 0xC6, 0x89, 0xE9, 0x3C, 0xC5, 0x3C, 0x11,
    0x94, 0x92, 0xF5, 0x90, 0xF8, 0x40, 0x8E, 0x11, 0xD2, 0x08, 0x33, 0x02, 0x9F, 0x9A, 0xFB, 0xA6,
    0xBD, 0x0B, 0x83, 0xDA, 0x3C, 0xF0, 0x00, 0x8A, 0x22, 0x01, 0xEC, 0x17, 0x24, 0xAB, 0xD5, 0xA1,
    0x5B, 0xE9, 0x96, 0x20, 0x8E, 0x10, 0xDC, 0xB8, 0x5F, 0x63, 0x98, 0xC7, 0x48, 0xE4, 0x5B, 0x8D,
    0x20, 0x1F, 0xCF, 0x91, 0x83, 0x03, 0x0C, 0x68, 0x80, 0x70, 0x88, 0x90, 0x07, 0xE0, 0x61, 0x0A,
    0xEB, 0xE2, 0x2D, 0xDD, 0x8C, 0x9F, 0x99, 0x01, 0x9B, 0xE1, 0xED, 0x70, 0xBA, 0x5E, 0xA6, 0x18,
    0x61, 0x76, 0xFF, 0x3E, 0x7D, 0xDC, 0x6E, 0x1F, 0x99, 0x4B, 0x13, 0xBF, 0xED, 0x42, 0x59, 0xF0,
    0x7D, 0x22, 0xDB, 0x16, 0x8A, 0x6C, 0x5B, 0xC8, 0xB6, 0x45, 0x21, 0xDB, 0x16, 0x10, 0x3F, 0x81,
    0x80, 0x38, 0x10, 0x47, 0xFC, 0x20, 0x8E, 0x20, 0xE2, 0x88, 0x08, 0x02, 0x11, 0xC4, 0x41, 0x44,
    0x90, 0x20, 0xE2, 0x88, 0x1F, 0x5E, 0x49, 0x24, 0x0E, 0x89, 0x9F, 0xBC, 0x72, 0x5D, 0x59, 0x5C,
    0x3F, 0x58, 0x5C, 0x97, 0xFC, 0x12, 0x72, 0x25, 0x81, 0xFF, 0xAB, 0x78, 0xFD, 0x07, 0x07, 0xE8,
    0xC7, 0xA1, 0x4C, 0xDC, 0x2B, 0xD4, 0xAD, 0x53, 0xB5, 0x16, 0x7C, 0x5E, 0x61, 0x02, 0x00, 0x90,
    0x0A, 0x60, 0x13, 0x32, 0x91, 0x92, 0xBF, 0x9B, 0xF7, 0xD8, 0x47, 0x97, 0x7A, 0xBC, 0x7F, 0xA6,
    0x1A, 0xC1, 0xCF, 0x8C, 0x70, 0xF7, 0x8A, 0xA5, 0xA7, 0x16, 0x51, 0xDB, 0x07, 0x85, 0xC9, 0x3B,
    0xA7, 0x2B, 0x7E, 0x84, 0xAA, 0x56, 0x56, 0xA5, 0x96, 0xA6, 0x6A, 0x1D, 0xA5, 0x6A, 0xFC, 0x18,
    0x31, 0xE3, 0xC4, 0xD7, 0x54, 0x97, 0x31, 0xC6, 0x94, 0xBB, 0xE7, 0xF0, 0xF1, 0x8F, 0xBC, 0x95,
    0x3C, 0x73, 0x24, 0xC4, 0x73, 0x6A, 0xA2, 0x5F, 0x4F, 0x33, 0x87, 0x54, 0xCB, 0xA2, 0x1B, 0xE6,
    0xD6, 0xCD, 0xD4, 0x7D, 0xB1, 0x86, 0x30, 0xB7, 0xCE, 0x98, 0x25, 0xF7, 0x0C, 0xCE, 0x1A, 0xD6,
    0xF3, 0x84, 0x2E, 0xEC, 0x9E, 0x26, 0x7E, 0x05, 0x70, 0xAC, 0xA9, 0x99, 0xCA, 0x55, 0xCE, 0x26,
    0xD2, 0xBF, 0x3E, 0x5F, 0xBB, 0x71, 0x1E, 0xDD, 0x95, 0xDD, 0x7E, 0x9E, 0xD3, 0x44, 0x76, 0xCA,
    0x23, 0x6B, 0xB5, 0xA8, 0xCC, 0x2F, 0xA8, 0x90, 0x6D, 0xB3, 0xBF, 0x02, 0x34, 0xD9, 0xA0, 0x03,
    0x00, 0x00, 0x40, 0x85, 0x09, 0x00, 0x00, 0x70, 0xBE, 0xDE, 0x3B, 0xF4, 0xDE, 0xEF, 0x06, 0x70,
    0xBE, 0x9D, 0x00, 0x3A, 0xB6, 0x14, 0xE5, 0x73, 0x5F, 0x05, 0x4E, 0x42, 0x02, 0xC0, 0xF9, 0xB9,
    0xE6, 0xD5, 0x09, 0x70, 0xBE, 0xBD, 0xCB, 0xDD, 0xCA, 0x09, 0x70, 0x9E, 0x16, 0x03, 0x59, 0x50,
    0xDE, 0x05, 0x1F, 0x5E, 0x01, 0x80, 0xF3, 0xED, 0x64, 0xA5, 0xEC, 0x15, 0x0F, 0x00, 0x00, 0x9C,
    0xAF, 0x49, 0x43, 0x5A, 0x8F, 0x38, 0xC6, 0xB7, 0x02, 0xC0, 0xF9, 0x76, 0x02, 0xEC, 0xAA, 0xC6,
    0xB7, 0x13, 0x7E, 0xC7, 0xCA, 0xBB, 0x2F, 0xD0, 0xBF, 0x5E, 0xE7, 0xEA, 0xFB, 0x31, 0x70, 0xEE,
    0x98, 0xCF, 0xA7, 0x06, 0x25, 0x33, 0x48, 0x1B, 0x6B, 0xEF, 0x9C, 0xCB, 0x17, 0x4E, 0xF5, 0x7B,
    0xF6, 0xD1, 0x9C, 0xAA, 0x30, 0xD5, 0x33, 0x6E, 0x19, 0xF2, 0x57, 0x8B, 0x6E, 0xD7, 0x1A, 0xC1,
    0x67, 0x74, 0x51, 0x67, 0x00, 0xBD, 0x20, 0xB2, 0x16, 0xB9, 0x56, 0xF9, 0x01, 0xE0, 0xFC, 0x77,
    0xB3, 0x6C, 0x2F, 0x00, 0xCE, 0xB7, 0x13, 0xE0, 0x7C, 0x3B, 0x01, 0xBA, 0xF3, 0xDB, 0x35, 0xE9,
    0x04, 0x00, 0xB4, 0x01, 0x80, 0xFE, 0x9E, 0x33, 0xEE, 0xC8, 0x11, 0x1B, 0x6A, 0xFB, 0xF3, 0x50,
    0x56, 0x6D, 0x10, 0xF2, 0xA2, 0xD6, 0xBF, 0xB7, 0x35, 0xDB, 0xDF, 0xD5, 0x09, 0xA0, 0xC7, 0xD9,
    0x5F, 0x64, 0x87, 0xF9, 0xEE, 0x9E, 0xFD, 0x3A, 0x7E, 0x7D, 0x87, 0x4E, 0x00, 0x44, 0x00, 0x50,
    0x61, 0x02, 0x00, 0x00, 0x75, 0xB5, 0xAC, 0x92, 0x9F, 0x89, 0xDE, 0x3B, 0x67, 0x44, 0x66, 0x3E,
    0xA9, 0xC4, 0x39, 0xAB, 0x94, 0x24, 0x79, 0xD8, 0x0F, 0xAB, 0xE7, 0xA6, 0x42, 0xDB, 0x3A, 0x05,
    0x56, 0xCB, 0x4D, 0x83, 0x06, 0x00, 0x48, 0x85, 0xD1, 0x75, 0xFF, 0xAE, 0x1A, 0xEB, 0xFE, 0x57,
    0x1A, 0xF2, 0xE7, 0x38, 0x15, 0x3E, 0x22, 0xC9, 0xC7, 0x7B, 0x47, 0xCE, 0xA3, 0x39, 0x9E, 0xA3,
    0x26, 0xBA, 0x6F, 0x91, 0x55, 0xF2, 0x33, 0xA0, 0x01, 0xCA, 0x1B, 0x24, 0x7B, 0x03, 0x80, 0xD4,
    0x3D, 0x94, 0x24, 0xF9, 0xDE, 0x7B, 0x02, 0x68, 0xB5, 0x24, 0xAB, 0x1E, 0xF5, 0xE1, 0x92, 0x74,
    0x9E, 0x57, 0x05, 0xB2, 0xBF, 0x94, 0x93, 0xA5, 0xEB, 0x5D, 0x36, 0x32, 0x46, 0xE4, 0xBD, 0xAF,
    0x7C, 0x0F, 0xEF, 0x59, 0xCD, 0xC6, 0x8F, 0xD1, 0x5F, 0x17, 0xD0, 0x65, 0x49, 0x92, 0xE4, 0xDA,
    0x78, 0xCE, 0x1A, 0xD0, 0x6E, 0xC9, 0xB5, 0xC5, 0xE5, 0x4A, 0xBA, 0x92, 0xAE, 0xDE, 0xDE, 0xF0,
    0x12, 0x00, 0xB0, 0x01, 0xC9, 0xBB, 0x7F, 0x64, 0x43, 0xCB, 0xFD, 0x06, 0x13, 0xEE, 0x36, 0xFA,
    0x8F, 0xCE, 0xD3, 0x20, 0xF9, 0x5E, 0xE6, 0xBB, 0xA7, 0x24, 0xE3, 0xDE, 0xBB, 0x47, 0xCF, 0xDD,
    0x92, 0x64, 0x9C, 0x9E, 0xB8, 0xA7, 0x5E, 0x7E, 0x45, 0xF5, 0xD7, 0xC4, 0x25, 0x79, 0x67, 0x79,
    0x73, 0x17, 0x9F, 0xD3, 0x51, 0x5E, 0xBE, 0x87, 0xF7, 0xAF, 0x65, 0x47, 0xD3, 0x38, 0xEF, 0x2A,
    0x60, 0x23, 0xC7, 0x38, 0xD7, 0xC0, 0x38, 0x91, 0x13, 0x20, 0x17, 0x47, 0x00, 0x54, 0xC0, 0x9F,
    0x57, 0x25, 0x7C, 0x09, 0x00, 0xD4, 0xC3, 0xFE, 0x64, 0x20, 0x70, 0x10, 0x1C, 0xB7, 0xB9, 0x43,
    0xE6, 0x2D, 0x7D, 0x70, 0x4C, 0x24, 0xD3, 0x7E, 0x4D, 0x51, 0x88, 0xA7, 0x13, 0xA9, 0x7D, 0x87,
    0x49, 0x52, 0x1C, 0x9A, 0x54, 0x6B, 0xA7, 0x6A, 0x79, 0xF8, 0x00, 0x08, 0x4A, 0x80, 0x00, 0x5D,
    0x4E, 0x21, 0x01, 0xDE, 0xD6, 0x7B, 0xAC, 0x01, 0x4F, 0xB9, 0x21, 0xD9, 0x6E, 0x88, 0x96, 0x65,
    0xDB, 0x90, 0x30, 0x87, 0x0E, 0x60, 0x42, 0xDA, 0x36, 0x0A, 0x09, 0x10, 0x17, 0xBA, 0xDD, 0x56,
    0x5D, 0xED, 0xB7, 0x3C, 0xFE, 0xCC, 0x71, 0x26, 0x64, 0xFB, 0x41, 0x02, 0x24, 0x40, 0xC6, 0xDE,
    0x6E, 0xE0, 0x13, 0xF6, 0xAA, 0xBE, 0x61, 0xCC, 0x6E, 0x81, 0x7B, 0xD6, 0x5E, 0xC0, 0x0F, 0x24,
    0x01, 0x02, 0xDF, 0xDA, 0x65, 0x2F, 0x60, 0xE1, 0x55, 0x5D, 0xD6, 0x33, 0x02, 0xFC, 0xDD, 0xB6,
    0xF5, 0x0C, 0x60, 0x77, 0x6A, 0x69, 0x3D, 0x90, 0x90, 0x00, 0x24, 0x00, 0xCC, 0x72, 0x4C, 0x88,
    0x0B, 0xF8, 0xD7, 0xBD, 0xF9, 0xE3, 0xF0, 0x0D, 0x10, 0xA0, 0xAD, 0x05, 0x09, 0xDB, 0xCF, 0x4F,
    0x27, 0xC0, 0x3D, 0xD4, 0xD3, 0x73, 0x42, 0x17, 0x70, 0x2D, 0xB8, 0x46, 0x69, 0x55, 0x80, 0xF1,
    0xD4, 0x8A, 0xF5, 0xF5, 0x19, 0x00, 0xE3, 0x03, 0x92, 0x00, 0xF9, 0xEB, 0xAA, 0x2E, 0xEB, 0x19,
    0x01, 0xC3, 0xAA, 0xB2, 0x1E, 0x9F, 0xB2, 0xBA, 0x2E, 0x81, 0xB5, 0xFA, 0xAA, 0x6A, 0xAE, 0x01,
    0x24, 0x24, 0x00, 0x09, 0x00, 0x09, 0xE3, 0x8D, 0x4D, 0x77, 0x2F, 0xC0, 0x00, 0x01, 0x4A, 0xB7,
    0x24, 0x50, 0xFD, 0xE8, 0x99, 0xA3, 0x47, 0x09, 0x74, 0x9B, 0x6F, 0xA6, 0xEB, 0x2A, 0x7E, 0xC6,
    0x3B, 0x53, 0xAB, 0x33, 0xEE, 0x76, 0x09, 0x0B, 0x48, 0x02, 0x04, 0xF0, 0x2E, 0xE4, 0xF4, 0xAC,
    0xD3, 0xC0, 0x93, 0xF1, 0x94, 0xD5, 0x75, 0xFA, 0x87, 0x84, 0x04, 0x20, 0x01, 0x20, 0x61, 0x57,
    0xE6, 0x6C, 0x80, 0xBF, 0xA6, 0x0B, 0x08, 0x10, 0x78, 0xCA, 0xE5, 0x22, 0x81, 0x35, 0x1C, 0x4F,
    0x2F, 0x80, 0xD9, 0x7D, 0x4C, 0x65, 0xF6, 0x7A, 0x07, 0x61, 0xD7, 0x6D, 0x55, 0xF5, 0xB3, 0x7B,
    0xAE, 0x08, 0x40, 0x02, 0x3F, 0xBE, 0xEE, 0xDB, 0x35, 0xF4, 0xDE, 0xF7, 0xDE, 0xF5, 0x3E, 0xB4,
    0xBF, 0x57, 0xEF, 0xDF, 0x7D, 0x55, 0x75, 0x6C, 0xDD, 0x7B, 0xFF, 0xFE, 0xDD, 0xD7, 0xBB, 0xEB,
    0xAD, 0xDE, 0xF5, 0x1E, 0x3E, 0x7C, 0xB8, 0x42, 0x0F, 0x55, 0xAD, 0x87, 0xAA, 0x61, 0x55, 0xF8,
    0xF0, 0xE1, 0xC3, 0xEB, 0xDD, 0x76, 0xC7, 0x1A, 0x7E, 0x7C, 0xEF, 0xDF, 0xF7, 0x7A, 0x91, 0xBA,
    0x78, 0x77, 0xEB, 0x5D, 0x54, 0xF5, 0x2E, 0xFC, 0x6D, 0x61, 0x02, 0x00, 0xA0, 0xBC, 0x4F, 0x15,
    0xE8, 0xBF, 0x39, 0x4B, 0x1C, 0xED, 0xB9, 0xB5, 0xA0, 0xAD, 0xAF, 0x5D, 0x56, 0x42, 0x92, 0x60,
    0xD5, 0x3C, 0x34, 0xEC, 0x9C, 0x0A, 0x39, 0xD1, 0xC6, 0x7E, 0xF8, 0xDC, 0x93, 0x54, 0x68, 0x50,
    0x96, 0xA7, 0xC2, 0x27, 0xF6, 0x7F, 0x07, 0x89, 0x31, 0xD7, 0x2A, 0xC7, 0x7B, 0x0E, 0x25, 0x79,
    0xCF, 0xEB, 0x42, 0x58, 0x77, 0x9D, 0x38, 0xD9, 0xA4, 0x7D, 0x06, 0x8C, 0xF2, 0x88, 0xEA, 0x4C,
    0xA0, 0x0F, 0x00, 0x28, 0x6F, 0x90, 0xEC, 0x0D, 0x00, 0x52, 0xF7, 0x50, 0x92, 0xDC, 0x00, 0x90,
    0x87, 0xB2, 0x3F, 0xE6, 0x7A, 0xD0, 0xDF, 0xA9, 0xE2, 0xFB, 0x90, 0xF9, 0xF2, 0x29, 0x79, 0xB8,
    0xFB, 0x44, 0x13, 0xB7, 0x31, 0x54, 0x75, 0xF2, 0xC5, 0x05, 0x80, 0x2E, 0x4B, 0x92, 0xE4, 0x19,
    0x2F, 0x7A, 0xC2, 0x1A, 0xB4, 0x03, 0xD6, 0x4A, 0x4E, 0xD6, 0x60, 0x55, 0x41, 0xC1, 0x65, 0xFE,
    0x6F, 0xBD, 0x76, 0xCC, 0xEF, 0xC4, 0x09, 0x90, 0x97, 0xAB, 0x51, 0x94, 0x31, 0xCF, 0xD8, 0xA3,
    0xAB, 0x13, 0xBF, 0xB7, 0x9F, 0x92, 0x51, 0xCE, 0x5C, 0xA5, 0x5B, 0x6E, 0x6E, 0xE6, 0x4E, 0xCC,
    0xFB, 0x02, 0xD1, 0x3A, 0xFB, 0x1B, 0x00, 0x90, 0x09, 0x7E, 0x8B, 0x7C, 0xDB, 0x03, 0x39, 0xB3,
    0xAD, 0x5B, 0xDE, 0x7B, 0x9F, 0x7B, 0x35, 0x4B, 0x8E, 0xD0, 0x88, 0xF3, 0x9E, 0x57, 0x0D, 0xF9,
    0xE9, 0xD9, 0xEE, 0x66, 0xE5, 0x78, 0x15, 0x00, 0x00, 0x15, 0x26, 0x00, 0x00, 0x00, 0x12, 0x68,
    0xBE, 0xB1, 0x88, 0x77, 0xBF, 0x2D, 0x99, 0xE5, 0x3E, 0xEE, 0xA0, 0x21, 0x73, 0x95, 0xFD, 0xB5,
    0xDB, 0xA9, 0x79, 0xF7, 0x42, 0x92, 0x7C, 0xC4, 0xC1, 0x6B, 0xBC, 0x8B, 0xF4, 0xE5, 0xBC, 0x31,
    0xFA, 0xFD, 0xEF, 0x02, 0x63, 0x77, 0xEF, 0x27, 0x00, 0x28, 0x6F, 0x90, 0xEC, 0x0D, 0x00, 0x52,
    0xF7, 0x50, 0x92, 0xDC, 0x00, 0x00, 0xF3, 0x7B, 0xDE, 0x80, 0x9A, 0x95, 0xF9, 0x62, 0x6F, 0xBD,
    0x7B, 0xDE, 0x9C, 0x78, 0x92, 0x24, 0x93, 0x18, 0x65, 0xF5, 0xFC, 0x7B, 0xE4, 0x03, 0x23, 0x3D,
    0xA5, 0x5A, 0x44, 0x08, 0x40, 0x97, 0x25, 0x49, 0xF2, 0xAD, 0xF9, 0x6A, 0x40, 0x3B, 0xB4, 0x5B,
    0xBE, 0x35, 0xC0, 0x65, 0xFE, 0x6F, 0xED, 0x1F, 0x23, 0xBE, 0xA5, 0xF2, 0x4B, 0xD4, 0x00, 0xC0,
    0x32, 0x9B, 0x76, 0x2C, 0x03, 0xE9, 0x63, 0x9D, 0xBB, 0xB7, 0x8E, 0xFE, 0x0C, 0xCA, 0xAA, 0xB4,
    0x47, 0xAC, 0x96, 0xC5, 0xA5, 0x9E, 0x06, 0x6D, 0x63, 0x95, 0xF2, 0x9E, 0xCF, 0x81, 0x4E, 0x00,
    0x80, 0xBC, 0xD5, 0x34, 0x90, 0xBF, 0x3A, 0x7D, 0xCE, 0xB9, 0x14, 0x2C, 0xE4, 0xEB, 0x77, 0x22,
    0x99, 0xFB, 0x73, 0xDF, 0x38, 0xB5, 0x7C, 0x9A, 0xDF, 0xE4, 0x16, 0x7D, 0x6F, 0xA8, 0x00, 0x00,
    0x15, 0x26, 0x00, 0x00, 0xD0, 0xCE, 0x07, 0xFC, 0xDA, 0x6A, 0xB1, 0xC6, 0x9D, 0xB0, 0x42, 0x43,
    0xD7, 0x59, 0xF0, 0x9E, 0x6F, 0x9E, 0x66, 0x8F, 0xDC, 0x77, 0xCD, 0x32, 0xEF, 0x73, 0x17, 0x88,
    0x1F, 0x73, 0x45, 0xD6, 0xCC, 0x41, 0x43, 0x3B, 0x01, 0x00, 0x80, 0xF2, 0x5E, 0x48, 0xF6, 0x06,
    0x00, 0xA9, 0x7B, 0x28, 0x49, 0xB2, 0xF6, 0x59, 0x71, 0xE0, 0x00, 0x38, 0x79, 0x4F, 0x4E, 0x24,
    0x27, 0xAD, 0x94, 0xCF, 0x08, 0x28, 0x99, 0x2D, 0x92, 0xEF, 0xA9, 0x37, 0xBB, 0xEE, 0x05, 0xFA,
    0xF7, 0xC9, 0x5A, 0xEF, 0x23, 0xE7, 0x1B, 0x72, 0x94, 0x57, 0xA3, 0xA2, 0xFF, 0xAE, 0xA0, 0xCB,
    0x92, 0x24, 0xC9, 0xD1, 0x6A, 0x39, 0xDE, 0x77, 0x23, 0x77, 0x66, 0x0E, 0x48, 0xEE, 0xAA, 0xE4,
    0x24, 0xD1, 0xFF, 0x60, 0xE8, 0x58, 0x3A, 0x96, 0xCE, 0xCC, 0x00, 0x90, 0x0A, 0xED, 0x30, 0x53,
    0x9F, 0x8E, 0xF5, 0x5F, 0xA0, 0x7F, 0x17, 0xAC, 0xF6, 0x3A, 0x72, 0x57, 0x53, 0x8C, 0x5D, 0x91,
    0x64, 0xAE, 0xE7, 0xAD, 0x29, 0xBF, 0x67, 0x6F, 0xE5, 0xE4, 0x54, 0x7D, 0xF7, 0xCA, 0xAC, 0xEA,
    0x65, 0xEC, 0x95, 0xAC, 0x48, 0xCE, 0xB6, 0x77, 0x0A, 0xE4, 0x73, 0x90, 0x24, 0xEF, 0x3E, 0xD7,
    0xFB, 0xC4, 0x84, 0xB3, 0xEA, 0xD0, 0xF8, 0xF1, 0xFC, 0xC5, 0x47, 0xFA, 0xF7, 0x67, 0x8F, 0xAB,
    0xD6, 0x04, 0x00, 0x00, 0x2A, 0xE0, 0x43, 0x55, 0xE5, 0x86, 0xBA, 0x0A, 0x5E, 0xAB, 0x85, 0x0F,
    0x1F, 0x3E, 0x7C, 0xA8, 0x06, 0x3D, 0x7C, 0xBE, 0xBF, 0xBF, 0x6F, 0x15, 0xAE, 0x50, 0x0D, 0x55,
    0x41, 0x3D, 0x7C, 0xF8, 0x7A, 0x59, 0xEB, 0x78, 0xA8, 0x2A, 0x7C, 0xF8, 0xF0, 0xE1, 0xC3, 0x6A,
    0x3D, 0xD4, 0xE1, 0xC7, 0xFB, 0xFD, 0xAB, 0x0E, 0xAB, 0xA0, 0x1A, 0x56, 0x85, 0x7A, 0xF8, 0xB7,
    0x13, 0x20, 0x4B, 0xE2, 0x6D, 0xA6, 0xEE, 0x01, 0x5E, 0xD5, 0x65, 0x5F, 0x02, 0x90, 0x90, 0x00,
    0x24, 0x00, 0x5C, 0x8B, 0x25, 0x64, 0x82, 0x9C, 0x5D, 0xCF, 0xD0, 0xE3, 0xB4, 0xEB, 0x32, 0x40,
    0x00, 0x87, 0x0E, 0xAB, 0x92, 0x40, 0x92, 0xED, 0xE7, 0xE7, 0x76, 0x41, 0xC6, 0x53, 0x4F, 0xD7,
    0xDC, 0x93, 0x07, 0x16, 0x57, 0xAA, 0xBA, 0x06, 0x5C, 0xC5, 0x3D, 0x80, 0xBB, 0x3F, 0x2B, 0x4B,
    0xE0, 0x03, 0x92, 0x5A, 0x13, 0x6E, 0x67, 0x2B, 0x1B, 0x08, 0xC4, 0x71, 0x0D, 0x01, 0x8D, 0x6D,
    0x43, 0x08, 0x24, 0x63, 0xCF, 0x82, 0xCC, 0x32, 0xF0, 0x8D, 0xAF, 0x16, 0x84, 0x40, 0x08, 0x64,
    0xBB, 0xF7, 0x80, 0x38, 0x80, 0x17, 0xF8, 0x1C, 0x77, 0xD7, 0x86, 0x85, 0xDD, 0x73, 0xC0, 0x5A,
    0x3D, 0xAF, 0x01, 0x03, 0xF8, 0x81, 0x1F, 0x38, 0xC3, 0x1E, 0x0E, 0xE0, 0x14, 0xCF, 0x70, 0xF0,
    0x0E, 0x79, 0x9A, 0x77, 0x08, 0x5C, 0xC3, 0xE2, 0x1F, 0x3C, 0x0A, 0xA4, 0x26, 0x8F, 0xFC, 0x45,
    0xE9, 0xA2, 0x6B, 0x8D, 0x09, 0x9C, 0x61, 0x17, 0x70, 0x54, 0xE0, 0x6A, 0xE0, 0x1A, 0x96, 0xC0,
    0x3D, 0x04, 0x7B, 0xF4, 0xC8, 0x38, 0x0E, 0xE0, 0x6E, 0xE0, 0x2D, 0x4A, 0xFE, 0x5A, 0x05, 0xBF,
    0x7B, 0xA8, 0xC0, 0x2F, 0x70, 0x0F, 0x81, 0xA7, 0x81, 0x0C, 0x47, 0x01, 0x19, 0x4E, 0xE0, 0xB3,
    0xD6, 0x9C, 0xD3, 0x39, 0xA6, 0xCE, 0x1A, 0xBA, 0xDA, 0x1E, 0xE5, 0xAC, 0xBB, 0x4E, 0x39, 0x5A,
    0x47, 0x95, 0x3D, 0xAA, 0x96, 0x6D, 0x77, 0x0D, 0x47, 0xDB, 0xAE, 0x1E, 0x55, 0xD3, 0xF2, 0x1E,
    0xD6, 0xAC, 0x39, 0xAC, 0xD9, 0xA3, 0x75, 0xD4, 0xEC, 0x51, 0xCE, 0xBA, 0x47, 0x0D, 0x87, 0xC3,
    0x51, 0x35, 0x1C, 0x0E, 0xC7, 0x33, 0xD6, 0x1A, 0x8E, 0x6D, 0x8D, 0xED, 0x70, 0x74, 0x2A, 0x8E,
    0x1E, 0x76, 0x8F, 0x39, 0x34, 0x6B, 0x38, 0xA6, 0xED, 0xD1, 0x31, 0x47, 0x8F, 0x35, 0xDC, 0x5A,
    0x0E, 0x1D, 0x7B, 0x38, 0xD6, 0x1A, 0x67, 0xD9, 0x35, 0xA7, 0xE5, 0xF0, 0x3E, 0x63, 0xEF, 0xE3,
    0x1C, 0xDE, 0xB3, 0xD4, 0xEA, 0xD1, 0xA5, 0x66, 0xB4, 0x67, 0x0D, 0xC7, 0x33, 0x1C, 0x3D, 0x1C,
    0x7B, 0xB4, 0x6B, 0x38, 0x66, 0xED, 0xD1, 0x63, 0x0F, 0xC7, 0x1A, 0x73, 0x1C, 0xE7, 0xB0, 0xD4,
    0xB2, 0x87, 0xDA, 0xCE, 0x51, 0xA3, 0xC6, 0x99, 0xB7, 0x19, 0x35, 0xF6, 0x70, 0xEC, 0x61, 0x59,
    0x6A, 0x6D, 0xE7, 0xA8, 0xB1, 0xED, 0xB2, 0xE6, 0x74, 0xD4, 0x70, 0xF4, 0x98, 0xC3, 0xF1, 0x0C,
    0xAB, 0x47, 0x8D, 0xBD, 0xAC, 0xDA, 0x8E, 0x35, 0x7A, 0xCC, 0xE1, 0xB8, 0xC6, 0x5A, 0xC3, 0xB1,
    0x4A, 0x5B, 0xAD, 0xD9, 0xBA, 0x56, 0xAB, 0x23, 0xB5, 0x86, 0x43, 0x4B, 0xC7, 0x1C, 0xCE, 0xB6,
    0x9D, 0xC7, 0xB9, 0xD4, 0xD1, 0x53, 0x2D, 0xC7, 0x1C, 0xA5, 0xE3, 0x58, 0xD5, 0x35, 0xDA, 0xD6,
    0xDD, 0xD6, 0xB8, 0xA6, 0x6B, 0xD4, 0xE8, 0x72, 0xDC, 0x6B, 0x38, 0x9E, 0xE1, 0x68, 0xDD, 0xA3,
    0xC7, 0x1E, 0x8E, 0x59, 0x7B, 0xF4, 0xD8, 0xC3, 0xB1, 0xC6, 0x1C, 0xC0, 0x81, 0x2F, 0xAD, 0x82,
    0x56, 0x55, 0x87, 0x0F, 0x1F, 0xFE, 0xBF, 0xDB, 0xD5, 0x86, 0xAA, 0x0A, 0x3E, 0xBF, 0xED, 0xFE,
    0xBB, 0x0F, 0x5F, 0x58, 0x1D, 0xFB, 0xAA, 0xBF, 0x4D, 0xAB, 0xE0, 0xE1, 0xBF, 0x12, 0x98, 0x00,
    0x7E, 0x59, 0xEB, 0xDE, 0xE5, 0xDB, 0xDE, 0x9E, 0x9F, 0xB1, 0x04, 0x60, 0x67, 0xAF, 0x07, 0x70,
    0x79, 0xFF, 0xF0, 0x0A, 0x4C, 0xEC, 0xC2, 0x1A, 0xAC, 0x03, 0x70, 0x79, 0x3A, 0x00, 0x97, 0xA7,
    0x43, 0x5E, 0x16, 0x00, 0x48, 0xDD, 0x43, 0xE3, 0x7F, 0x2B, 0xB4, 0xA1, 0x0E, 0xC0, 0xE5, 0xE9,
    0x00, 0x5C, 0x46, 0xC4, 0xD3, 0x95, 0x7A, 0xB9, 0x01, 0xB8, 0xBC, 0xEF, 0xA1, 0x0F, 0xE4, 0xA6,
    0xBD, 0x9F, 0x9B, 0x7D, 0xFC, 0x6F, 0xAD, 0x0F, 0x00, 0xE8, 0xB2, 0xBD, 0x28, 0x0B, 0x75, 0x00,
    0x2E, 0x4F, 0x07, 0xE0, 0xF2, 0x74, 0x00, 0x2E, 0xC7, 0x4A, 0xC4, 0xD3, 0xB5, 0x00, 0xC8, 0xD0,
    0x01, 0x00, 0x00, 0x72, 0x46, 0xAC, 0x57, 0x8E, 0xB8, 0x6E, 0x4E, 0x1F, 0xA4, 0xCF, 0x78, 0x23,
    0xAD, 0x78, 0x8F, 0x0E, 0xE0, 0x32, 0x7F, 0x4B, 0x8C, 0xB3, 0xFB, 0x8D, 0x2C, 0x0D, 0x7D, 0xC0,
    0x65, 0x8C, 0x47, 0x8D, 0xD9, 0xF5, 0xF2, 0xFC, 0xF2, 0xFE, 0xBB, 0xDD, 0x91, 0x23, 0x2E, 0x08,
    0x74, 0x00, 0x00, 0x40, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x58, 0x01, 0x00, 0x35, 0xF3, 0x0D, 0x8C, 0xC8, 0x7C, 0x99, 0x6F, 0x00, 0xC0, 0x88, 0x54, 0x01,
    0x64, 0x8C, 0x4C, 0x01, 0x19, 0x23, 0x01, 0x7D, 0x55, 0x22, 0x05, 0x20, 0x63, 0x24, 0x00, 0xE8,
    0xCB, 0x7C, 0x03, 0x15, 0x90, 0x01, 0x9C, 0x4C, 0xCF, 0x6F, 0x00, 0x7C, 0x7E, 0xFC, 0xDA, 0xC8,
    0xF8, 0x56, 0x80, 0xDF, 0xAF, 0x01, 0x64, 0xAF, 0x91, 0xBF, 0xC1, 0x77, 0xDD, 0xB4, 0x13, 0x34,
    0xA0, 0x0F, 0x00, 0x20, 0x63, 0x64, 0xFA, 0x46, 0xFE, 0x18, 0xF9, 0xE3, 0xD7, 0x06, 0x80, 0x8C,
    0xF5, 0xF3, 0x9F, 0x7C, 0x03, 0x00, 0x3E, 0x3F, 0x46, 0x47, 0x26, 0x00, 0xA8, 0xE7, 0x27, 0x1E,
    0xDF, 0xC2, 0x6A, 0x00, 0xC0, 0xCA, 0xF9, 0x0D, 0x1A, 0x99, 0xF0, 0x16, 0x0F, 0x30, 0xE0, 0xBB,
    0xD2, 0x03, 0x00, 0x18, 0x77, 0xF1, 0x7B, 0x05, 0x00, 0xC6, 0x5D, 0xFC, 0x0D, 0xBE, 0xAB, 0x01,
    0x34, 0xEC, 0x04, 0xC0, 0x49, 0xF8, 0x2E, 0xFE, 0x18, 0x1D, 0x70, 0x12, 0x00, 0x34, 0xCE, 0xCF,
    0x02, 0x00, 0x56, 0xCE, 0x6F, 0x00, 0x8C, 0xBB, 0xF8, 0xBD, 0x02, 0x00, 0x8D, 0xCC, 0x37, 0x30,
    0x00, 0x40, 0x3D, 0x3F, 0xF1, 0xF8, 0x16, 0x7F, 0x0C, 0x01, 0x00, 0x8D, 0x37, 0xE8, 0x58, 0x3F,
    0x56, 0xEE, 0xAA, 0x78, 0x83, 0x3E, 0xAE, 0x5F, 0x03, 0x9F, 0x02, 0x3B, 0x62, 0xA0, 0x01, 0x8D,
    0x18, 0xA8, 0x6F, 0xD4, 0x38, 0xAD, 0x02, 0xD7, 0xA0, 0xA7, 0xCC, 0xA5, 0x8F, 0xD8, 0x0F, 0x56,
    0xEE, 0x92, 0x1D, 0x50, 0xDF, 0xA0, 0x55, 0x12, 0x6F, 0x64, 0xAC, 0xD1, 0x01, 0x19, 0xEB, 0x5F,
    0x71, 0x2C, 0xAD, 0xF2, 0x06, 0x1A, 0x76, 0x8D, 0x0E, 0x58, 0xB9, 0x4B, 0x76, 0x40, 0x7D, 0x63,
    0x2F, 0x3D, 0xC5, 0x03, 0x19, 0x6F, 0x81, 0x8F, 0x8F, 0xBE, 0x37, 0x68, 0x07, 0x34, 0xEC, 0xBB,
    0xBA, 0x94, 0x6B, 0xB4, 0x90, 0x3D, 0x39, 0x05, 0x8E, 0xA5, 0x6B, 0x74, 0xC4, 0xC0, 0xDB, 0xF5,
    0x69, 0x95, 0x37, 0x90, 0x81, 0x06, 0x34, 0x20, 0x23, 0xBE, 0x41, 0xD7, 0xA0, 0x63, 0xE9, 0x29,
    0xE5, 0xBB, 0xBA, 0x64, 0xC0, 0x5B, 0xAC, 0xF2, 0x06, 0x1A, 0x76, 0x8D, 0x7E, 0xB0, 0x72, 0x97,
    0xEC, 0x80, 0xFA, 0x06, 0xAD, 0x92, 0x78, 0x23, 0x03, 0xD9, 0x89, 0xD8, 0x68, 0xD8, 0x0E, 0x40,
    0xC3, 0x76, 0x40, 0xC6, 0xC8, 0x37, 0x90, 0x9D, 0xB0, 0x1D, 0xD0, 0xB0, 0x63, 0x3D, 0x23, 0xF2,
    0x0D, 0x54, 0xFB, 0xF8, 0x78, 0x8B, 0x6B, 0xA8, 0xFC, 0x7E, 0xFE, 0x93, 0x6F, 0xA0, 0x01, 0x19,
    0x23, 0xEF, 0xDA, 0x4B, 0xD7, 0x6F, 0xEF, 0x92, 0x1D, 0x70, 0xD2, 0xEE, 0x14, 0x73, 0x5D, 0x05,
    0x76, 0x40, 0xC6, 0xC8, 0x34, 0x36, 0x2E, 0x3B, 0xA0, 0x61, 0xC7, 0xFA, 0xD1, 0x90, 0x31, 0x90,
    0x3D, 0x89, 0xCC, 0x07, 0xBF, 0x41, 0x1F, 0xF1, 0x00, 0x27, 0x6D, 0x95, 0xAB, 0xE2, 0x0D, 0xCA,
    0x6F, 0x2B, 0xD5, 0x1E, 0x20, 0x63, 0xAF, 0x57, 0x9E, 0x02, 0x3B, 0xA0, 0x61, 0x3B, 0x62, 0x23,
    0x7B, 0x12, 0xA9, 0xE2, 0x81, 0x8C, 0xD3, 0x9D, 0xF9, 0xE6, 0xD2, 0xB1, 0xF4, 0xB1, 0xB4, 0x63,
    0x7D, 0xC7, 0xE9, 0x21, 0xE3, 0x7D, 0xFA, 0x6D, 0xE5, 0x53, 0xE8, 0x2B, 0x9F, 0x0F, 0xD7, 0xCF,
    0x0F, 0xD7, 0x88, 0x3C, 0x05, 0x3E, 0x62, 0x07, 0xE0, 0x2D, 0x8E, 0xA5, 0x6B, 0xA8, 0xFC, 0x7E,
    0xFE, 0x93, 0x6F, 0x20, 0x63, 0xE4, 0x5D, 0x7B, 0xE9, 0xFA, 0xED, 0x5D, 0xB2, 0x23, 0xD3, 0xEE,
    0x14, 0x73, 0x69, 0x15, 0xD8, 0x01, 0x19, 0x23, 0xD3, 0xD8, 0x09, 0x40, 0x43, 0xC6, 0x40, 0x23,
    0x36, 0x1A, 0xB6, 0x03, 0x32, 0x46, 0x6E, 0xB1, 0x85, 0xBE, 0xF3, 0xF7, 0x52, 0x76, 0x40, 0xC3,
    0x8E, 0xA5, 0x3B, 0x21, 0x3B, 0xF1, 0x06, 0xED, 0x80, 0x86, 0xED, 0xC8, 0x7C, 0x03, 0xF8, 0x0D,
    0x5A, 0x1F, 0xAE, 0xAF, 0xF2, 0x1B, 0xB4, 0x23, 0xD3, 0x56, 0xD1, 0x57, 0x81, 0x3B, 0x6B, 0xD0,
    0x9D, 0xF9, 0x6C, 0xFD, 0x1B, 0x77, 0xF1, 0x9F, 0xB4, 0xEB, 0x8B, 0xBE, 0xCC, 0x7C, 0x80, 0x46,
    0x66, 0x46, 0x6C, 0x7C, 0x7E, 0x02, 0x27, 0xCF, 0xA7, 0x78, 0x80, 0x93, 0x76, 0x27, 0x54, 0xBB,
    0x13, 0x32, 0x66, 0xF1, 0x46, 0x23, 0x13, 0x1A, 0xF0, 0x1B, 0x74, 0x27, 0x64, 0x9C, 0x1E, 0x20,
    0x63, 0x16, 0xC8, 0x98, 0x25, 0xD2, 0x56, 0xB9, 0x71, 0x0A, 0xEC, 0x90, 0x94, 0xAA, 0xA0, 0x7C,
    0x97, 0x7C, 0x97, 0x5C, 0x83, 0x1E, 0x20, 0x63, 0x64, 0x06, 0x64, 0x8C, 0xCC, 0x80, 0xDF, 0xA0,
    0x07, 0xC8, 0x38, 0x7D, 0x57, 0x85, 0x3C, 0x05, 0x9E, 0x02, 0x27, 0x6D, 0x07, 0xE5, 0x92, 0xEF,
    0xAA, 0x90, 0xA7, 0xC0, 0x53, 0x20, 0xE3, 0x74, 0x0D, 0x7A, 0x80, 0x8C, 0x91, 0x19, 0x90, 0x9D,
    0xB0, 0x1D, 0xD0, 0xB0, 0x3B, 0xA1, 0x61, 0x1F, 0xB1, 0x43, 0x2F, 0xD3, 0xEE, 0x84, 0x93, 0x90,
    0xB1, 0x97, 0x3E, 0xAE, 0xF1, 0x8A, 0x07, 0x4E, 0xC2, 0x78, 0x23, 0xFF, 0x7D, 0x31, 0x4E, 0x3B,
    0xE0, 0xE4, 0x1B, 0xC8, 0x98, 0x25, 0x52, 0xC0, 0xE5, 0xB7, 0x13, 0x90, 0x8D, 0xEC, 0x35, 0xE8,
    0x58, 0xF7, 0xAA, 0x07, 0x8D, 0xD8, 0xC8, 0x46, 0x03, 0x1A, 0x90, 0x81, 0x93, 0x76, 0x92, 0x81,
    0x06, 0x34, 0x00, 0x9F, 0x0F, 0xD7, 0xC8, 0x0F, 0xDF, 0x15, 0x7C, 0x97, 0x6C, 0x33, 0x6D, 0x07,
    0x64, 0x27, 0x62, 0xA3, 0xDA, 0x9D, 0xF9, 0x6C, 0x95, 0x1B, 0xE7, 0xC3, 0x35, 0xE8, 0x4E, 0xE8,
    0xAB, 0x12, 0x99, 0x0F, 0x2E, 0xDF, 0x15, 0xE5, 0xBB, 0xE4, 0x1A, 0x74, 0xD2, 0x80, 0x0C, 0x9C,
    0xB4, 0x1D, 0x92, 0xD2, 0x90, 0xA7, 0xC0, 0x0E, 0x5B, 0x05, 0x1E, 0x3C, 0x30, 0x20, 0x03, 0x2B,
    0x91, 0x2A, 0x70, 0xF9, 0x0D, 0x8C, 0x72, 0x0D, 0xD1, 0xC8, 0x7C, 0x03, 0x8D, 0xD8, 0x68, 0xD8,
    0x0E, 0xC8, 0x18, 0xB9, 0x45, 0xB6, 0xD0, 0x77, 0xFE, 0x5E, 0xDA, 0x01, 0x0D, 0x3B, 0x96, 0xEE,
    0x84, 0xEC, 0xC4, 0x1B, 0xB4, 0x03, 0x1A, 0xB6, 0x23, 0xF3, 0x0D, 0x00, 0x00, 0xEA, 0x5A, 0xFB,
    0x3E, 0xD4, 0x5F, 0xF5, 0xF7, 0xAF, 0xFD, 0xEA, 0xA7, 0xBF, 0x7F, 0xFF, 0xDA, 0xA1, 0xFF, 0x77,
    0xEA, 0x57, 0x7D, 0xD5, 0xE0, 0x01, 0x00, 0xA0, 0xFE, 0x5E, 0xA1, 0x57, 0x6B, 0x6B, 0x7B, 0xAF,
    0xDA, 0xDD, 0x57, 0x9B, 0xFC, 0xF7, 0x5E, 0xE1, 0x0D, 0xEF, 0x5E, 0xE1, 0xF5, 0x55, 0x85, 0x57,
    0x4F, 0xF6, 0xEF, 0xEB, 0x7D, 0x78, 0xEB, 0xDD, 0xEB, 0xBD, 0xE0, 0x61, 0x55, 0x55, 0xA0, 0xAA,
    0x2A, 0x50, 0x55, 0x55, 0xA3, 0xAA, 0x2A, 0x50, 0x55, 0x55, 0x85, 0xAA, 0x56, 0x75, 0xAA, 0xAA,
    0x0A, 0x55, 0x55, 0x05, 0x6A, 0xB5, 0x0A, 0x55, 0xFD, 0x54, 0x55, 0x0D, 0x5A, 0x55, 0x05, 0x55,
    0x55, 0x3D, 0x55, 0xAB, 0x55, 0x50, 0x55, 0x15, 0x76, 0x55, 0x55, 0x50, 0x55, 0x55, 0x50, 0x55,
    0xEB, 0x59, 0xB5, 0xAA, 0xAA, 0xAD, 0xDE, 0x53, 0x55, 0x55, 0xAD, 0xBA, 0xAA, 0x50, 0xB5, 0x2A,
    0x50, 0x55, 0x55, 0xD0, 0x9F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC6, 0x29, 0xF0, 0x5D, 0xF5,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x02, 0x00, 0xFF, 0x28, 0x81, 0x0B, 0xFE, 0xF4,
    0x9F, 0x31, 0x65, 0x8C, 0x63, 0x0C, 0x00, 0x00, 0xC0, 0x75, 0x68, 0x5C, 0x87, 0xE6, 0x89, 0x97,
    0xBA, 0x38, 0x89, 0x7D, 0xBA, 0x98, 0x5C, 0xCB, 0xD8, 0xC7, 0xB8, 0x7D, 0xD5, 0xEC, 0x11, 0x0E,
    0x36, 0xF0, 0x18, 0x00, 0xA0, 0x13, 0xEF, 0x09, 0x7E, 0xF4, 0x5B, 0xA5, 0x4E, 0x4D, 0x82, 0x66,
    0x89, 0x6A, 0x1B, 0x4D, 0xA2, 0x6A, 0x8B, 0x26, 0x31, 0xB1, 0xA0, 0x26, 0x49, 0x2C, 0x60, 0x92,
    0x08, 0xD0, 0x57, 0xF2, 0x14, 0xA0, 0x26, 0x00, 0xB4, 0xCA, 0xEF, 0x37, 0x08, 0x81, 0x38, 0x7D,
    0x2F, 0x68, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4A, 0x00, 0x00, 0x03, 0x05,
    0x20, 0x9C, 0x7A, 0x60, 0x90, 0x8C, 0x16, 0x00, 0xCA, 0xA5, 0x71, 0x8A, 0xF0, 0x9E, 0xF6, 0x86,
    0x50, 0xB6, 0xC8, 0x0B, 0xC0, 0xCA, 0xF6, 0x48, 0x9C, 0x25, 0x15, 0x23, 0x00, 0xEC, 0xD8, 0xF3,
    0xF4, 0xFE, 0x95, 0x56, 0x08, 0x40, 0x8C, 0x35, 0x35, 0x6E, 0x40, 0xBB, 0xC2, 0x00, 0x00, 0x2C,
    0x01, 0xAE, 0xDC, 0x2A, 0xBA, 0x00, 0x87, 0xEB, 0x95, 0x5E, 0x35, 0x00, 0xF0, 0xBD, 0xE0, 0xFB,
    0x99, 0x36, 0xA2, 0x7F, 0x5B, 0x59, 0x7E, 0x53, 0x38, 0xAE, 0x9F, 0xDF, 0x27, 0xBE, 0x67, 0x2B,
    0x4E, 0xB6, 0xC4, 0xD1, 0xF9, 0x16, 0x71, 0xEE, 0x2E, 0x0D, 0xDB, 0xF5, 0xEC, 0x82, 0x2B, 0x0A,
    0x29, 0x94, 0x40, 0x9A, 0xA0, 0x39, 0x88, 0xA6, 0xB3, 0xF0, 0x24, 0xD1, 0xF3, 0xF5, 0x5C, 0x48,
    0x12, 0x2E, 0x9F, 0x43, 0x26, 0x09, 0x8A, 0x50, 0x89, 0xE4, 0xB0, 0x10, 0x90, 0x1C, 0x01, 0x00,
    0xC1, 0xC0, 0x94, 0x6D, 0x29, 0x6E, 0xD9, 0xC6, 0xB2, 0x2D, 0xC3, 0x1B, 0xF7, 0xE8, 0xCE, 0xCC,
    0xEA, 0x27, 0xF9, 0xA7, 0xD0, 0xCA, 0xB2, 0x1D, 0xCB, 0x75, 0x6C, 0xD7, 0xF6, 0xBF, 0x83, 0x74,
    0xE7, 0x59, 0xFB, 0x12, 0x9F, 0xD9, 0xC4, 0xB7, 0xA5, 0xED, 0x93, 0x8A, 0xE7, 0x5B, 0xDC, 0x68,
    0x25, 0xD0, 0xB7, 0x65, 0xBE, 0x96, 0x25, 0x11, 0x46, 0xB7, 0xD2, 0x5C, 0xDA, 0x97, 0x4B, 0x25,
    0x49, 0x42, 0xF1, 0x6D, 0xE4, 0xE2, 0x58, 0x22, 0xCA, 0x92, 0xB6, 0xCC, 0x4D, 0x12, 0x8D, 0xBE,
    0x85, 0x2D, 0x12, 0x1C, 0x00, 0xC0, 0x41, 0xCC, 0x77, 0xD3, 0x0A, 0x27, 0xF5, 0x7E, 0x7F, 0xAF,
    0xA0, 0x80, 0xDF, 0xB7, 0xA5, 0x4D, 0x7C, 0x4B, 0x5A, 0xC4, 0x92, 0x7D, 0xFC, 0xBA, 0xA2, 0xFB,
    0x07, 0x03, 0x46, 0x85, 0xEA, 0x37, 0xCA, 0x4D, 0x1C, 0xE3, 0x91, 0x2A, 0xBA, 0xD2, 0xF6, 0xAA,
    0xB4, 0x67, 0x29, 0x48, 0x25, 0x39, 0x72, 0x25, 0x8E, 0x31, 0xC2, 0x95, 0x44, 0x1A, 0x4B, 0x80,
    0x2F, 0x39, 0x09, 0x25, 0xB1, 0x84, 0x2B, 0xF1, 0x44, 0x00, 0x30, 0x09, 0x40, 0x30, 0x63, 0x68,
    0xFF, 0xED, 0xFE, 0x38, 0x0C, 0x8C, 0xE3, 0x54, 0xDB, 0xA7, 0xF8, 0xAE, 0xA9, 0x21, 0xDC, 0xD5,
    0xD4, 0x3C, 0x7A, 0x08, 0xC6, 0xD1, 0x24, 0x07, 0x83, 0xA0, 0xE0, 0x00, 0x00, 0x74, 0xBF, 0x47,
    0xF3, 0xFC, 0xA9, 0xD0, 0x21, 0xA8, 0xB3, 0x4D, 0xDA, 0xC7, 0xCA, 0x91, 0xC5, 0x13, 0xA1, 0x21,
    0x8C, 0xA0, 0xDA, 0xAA, 0xC7, 0x5B, 0xA8, 0x04, 0x4B, 0x0C, 0x64, 0xC8, 0x84, 0xCF, 0x16, 0x80,
    0x2B, 0x64, 0x38, 0x89, 0x00, 0x02, 0x38, 0x00, 0xD0, 0xF5, 0xBF, 0x7F, 0xBF, 0x24, 0x00, 0x00,
    0x00, 0x08, 0x29, 0x5B, 0x0F, 0xCD, 0x87, 0x13, 0x4A, 0xD7, 0x21, 0x80, 0xC1, 0x01, 0x10, 0x09,
    0x7D, 0x22, 0xA8, 0x79, 0x53, 0xC0, 0x14, 0xD2, 0x61, 0x0C, 0x90, 0xCD, 0x15, 0x94, 0x8A, 0x9E,
    0x21, 0x29, 0x95, 0xC0, 0x35, 0x16, 0xF5, 0x0D, 0x83, 0xA9, 0x40, 0x0A, 0xB7, 0x26, 0xEA, 0x8C,
    0x00, 0x94, 0x85, 0xFA, 0xF4, 0x56, 0x97, 0x6F, 0xF9, 0xB4, 0xAA, 0x5A, 0x74, 0x81, 0xEE, 0xDD,
    0x00, 0xA0, 0x67, 0x55, 0x8D, 0x76, 0x53, 0x2B, 0xDE, 0xBA, 0x59, 0x75, 0x70, 0xD7, 0x66, 0x7C,
    0xDD, 0xEA, 0x5B, 0x8B, 0xCD, 0x98, 0xE3, 0x30, 0x06, 0x55, 0x7D, 0x66, 0x2F, 0xF0, 0x9B, 0xAB,
    0xF6, 0xF1, 0xEF, 0x3D, 0x86, 0xA6, 0x32, 0x28, 0x52, 0x77, 0xF4, 0x10, 0x08, 0xA1, 0xD6, 0x1A,
    0x99, 0x19, 0xAC, 0x82, 0x54, 0xAA, 0xE9, 0x53, 0x3D, 0xEE, 0x82, 0xD0, 0xA9, 0x5E, 0x9C, 0x91,
    0xBD, 0xF7, 0x5E, 0x7C, 0x39, 0xA3, 0x9F, 0x90, 0xA9, 0x93, 0x5A, 0xA3, 0x87, 0xB8, 0x9D, 0x55,
    0xCB, 0xE3, 0x75, 0x72, 0x7A, 0x2C, 0xDF, 0x19, 0x72, 0x2A, 0xE4, 0x19, 0x45, 0x51, 0xA4, 0xC3,
    0xD8, 0x75, 0x46, 0xC0, 0xD9, 0x45, 0xB8, 0xA1, 0x72, 0xB2, 0x32, 0x73, 0x82, 0x6B, 0xB4, 0x66,
    0xC6, 0x3D, 0xFB, 0xCD, 0x9E, 0xC2, 0x4C, 0x31, 0x8A, 0x50, 0xA3, 0x8B, 0x91, 0x9B, 0x51, 0x1D,
    0xEF, 0x02, 0x20, 0xFD, 0xAD, 0x05, 0x4D, 0x16, 0x1C, 0xBD, 0xE8, 0x52, 0x7F, 0xF5, 0xA6, 0x86,
    0x27, 0x5A, 0x3F, 0x7E, 0x6D, 0x77, 0x77, 0xEF, 0xFE, 0x7F, 0xFF, 0xF8, 0x7D, 0xD7, 0xF7, 0x9F,
    0xD4, 0xC7, 0x14, 0x40, 0x93, 0x77, 0x44, 0x5D, 0xC8, 0x13, 0xCA, 0x9B, 0x3B, 0x36, 0x04, 0xA2,
    0x6D, 0x4D, 0x9B, 0x18, 0x93, 0x45, 0x05, 0x73, 0x1B, 0x7D, 0xA7, 0xAA, 0xA2, 0x0E, 0x8F, 0x04,
    0x00, 0x84, 0xA0, 0x03, 0x43, 0xA4, 0x1B, 0x8D, 0xF3, 0x87, 0x04, 0xAC, 0x1C, 0xB0, 0x92, 0x73,
    0x58, 0x43, 0x51, 0xAA, 0x9B, 0x51, 0xA1, 0xA9, 0xA4, 0xD0, 0x04, 0x07, 0x21, 0xE4, 0x9E, 0x05,
    0x4A, 0x7B, 0x07, 0xD5, 0x18, 0x13, 0xEA, 0x1B, 0xA0, 0x9E, 0x58, 0xBB, 0x58, 0x11, 0xAD, 0x3A,
    0x15, 0xCB, 0x6E, 0xC4, 0xE0, 0x05, 0xD5, 0x20, 0xAA, 0x21, 0x1F, 0x6E, 0xDC, 0xE2, 0x79, 0xC4,
    0x90, 0xC5, 0x52, 0x35, 0xB3, 0x3C, 0x46, 0xBF, 0xA5, 0x11, 0xA4, 0x39, 0x42, 0x12, 0x81, 0x31,
    0xF6, 0xCD, 0x9C, 0x37, 0x3C, 0x9E, 0xD6, 0xCF, 0x73, 0x5B, 0x0C, 0xF6, 0xF5, 0xA1, 0xFB, 0x14,
    0x5E, 0x9D, 0x38, 0xE7, 0x24, 0x08, 0x41, 0xCC, 0x97, 0x43, 0x8A, 0xDA, 0xFE, 0x07, 0x54, 0xA6,
    0x33, 0xED, 0x68, 0x4D, 0xF6, 0x68, 0x28, 0x64, 0x1D, 0x0F, 0xC0, 0x0F, 0xD0, 0x76, 0x6D, 0xD9,
    0xF9, 0xDB, 0xDD, 0x06, 0x33, 0x1F, 0xF3, 0x3A, 0xF9, 0x72, 0x16, 0x4E, 0x1F, 0xF6, 0x1E, 0xEE,
    0xF5, 0xFD, 0xEF, 0xD7, 0xB9, 0x7D, 0xC4, 0xB3, 0x00, 0x9C, 0xB9, 0xB3, 0xEE, 0x91, 0xA3, 0x6B,
    0x7D, 0xAD, 0xA7, 0x7F, 0xF5, 0x41, 0x38, 0xE0, 0x4E, 0xD0, 0x9E, 0x2D, 0x0D, 0x80, 0x4E, 0xF2,
    0x15, 0xC8, 0x3C, 0x8D, 0x1D, 0xF9, 0x4E, 0xB7, 0xED, 0xEE, 0xCA, 0xE5, 0xA0, 0x12, 0x10, 0x3D,
    0x8C, 0xC0, 0xE6, 0x7C, 0x2C, 0x01, 0x44, 0x6B, 0x75, 0xEB, 0xDC, 0xE4, 0x88, 0x58, 0xBA, 0xE6,
    0x7A, 0xB9, 0x14, 0xCC, 0xF4, 0x65, 0xDE, 0xB5, 0xF1, 0x3E, 0x80, 0x9D, 0xC1, 0x0A, 0x65, 0x86,
    0x97, 0x92, 0x20, 0xE0, 0xF7, 0x70, 0xAB, 0x77, 0x3D, 0xFE, 0xFA, 0x53, 0xF5, 0xD5, 0xAA, 0xF7,
    0xE0, 0x8A, 0xDC, 0x03, 0xD0, 0x29, 0xA2, 0x5D, 0x1C, 0xE4, 0x0E, 0x6C, 0x95, 0x05, 0xCA, 0x5C,
    0x80, 0x32, 0x1B, 0x22, 0x07, 0x55, 0x30, 0xE0, 0x74, 0xE8, 0xD7, 0x86, 0xEC, 0xE0, 0xCB, 0x30,
    0xC6, 0xC2, 0xC7, 0x64, 0x75, 0x3E, 0x4E, 0xF9, 0x37, 0xE4, 0xDD, 0x06, 0x61, 0x10, 0x00, 0x54,
    0x27, 0xA5, 0xC6, 0x7A, 0x88, 0xBE, 0xFA, 0xEA, 0x63, 0x95, 0xE0, 0x90, 0x03, 0x5A, 0x31, 0xA5,
    0xD7, 0x0A, 0x12, 0x78, 0xF4, 0x5F, 0x97, 0xF0, 0x24, 0x7A, 0xE6, 0x28, 0x3F, 0x66, 0x8B, 0x97,
    0xEB, 0xD5, 0x65, 0x83, 0xD3, 0x29, 0x88, 0xC1, 0x0D, 0x16, 0xA6, 0x36, 0x70, 0xFB, 0xD0, 0x00,
    0x02, 0xEE, 0xF3, 0x23, 0x40, 0x96, 0x45, 0x9D, 0x24, 0x07, 0xA7, 0xAA, 0x6A, 0xFF, 0xA7, 0xEB,
    0x7D, 0xDF, 0x1B, 0x84, 0x01, 0x69, 0x10, 0x82, 0x69, 0x34, 0x0F, 0x5D, 0x1E, 0x3D, 0x6C, 0x2D,
    0xA3, 0x9D, 0x24, 0x83, 0x20, 0xC1, 0x03, 0xB0, 0xAE, 0xCE, 0x7A, 0xB0, 0x1C, 0x5F, 0x02, 0xA8,
    0xE7, 0xED, 0xF4, 0x7D, 0x52, 0xDE, 0x4B, 0x4B, 0x61, 0x02, 0xC8, 0xC7, 0xD6, 0x53, 0x7C, 0xBC,
    0x7D, 0x64, 0x10, 0x79, 0xCE, 0x63, 0x93, 0x3D, 0x9B, 0x73, 0x29, 0x04, 0x08, 0xCE, 0x0F, 0x9B,
    0x9C, 0x86, 0x86, 0x44, 0xB8, 0x9A, 0x2C, 0xFE, 0x75, 0xFF, 0x0F, 0x79, 0xD7, 0x84, 0xF4, 0x3B,
    0xA2, 0x20, 0x27, 0x3C, 0xCC, 0x14, 0xB6, 0xE3, 0x06, 0x3B, 0xAE, 0x2F, 0x3E, 0x61, 0xF3, 0x42,
    0x07, 0x3B, 0x79, 0xEB, 0x3E, 0x57, 0xBF, 0x26, 0xED, 0x18, 0x80, 0x37, 0x03, 0x04, 0x70, 0x1E,
    0x6C, 0xBF, 0x61, 0x0C, 0xCB, 0xE1, 0x93, 0x97, 0xD1, 0xAE, 0x62, 0x46, 0xB2, 0xBF, 0x67, 0x31,
    0x45, 0x07, 0x14, 0x06, 0x4E, 0x0A, 0x02, 0x68, 0xED, 0x30, 0x64, 0x17, 0x03, 0x04, 0x58, 0xD6,
    0x3B, 0xEB, 0xE2, 0x59, 0x9C, 0xF2, 0xD7, 0x87, 0x26, 0x1B, 0xEE, 0xDB, 0x0C, 0x84, 0x45, 0xBE,
    0x72, 0xFE, 0x0F, 0xB1, 0x23, 0x64, 0x7F, 0xF4, 0x95, 0x8E, 0x3E, 0xDB, 0x48, 0xE1, 0x41, 0x70,
    0x06, 0x0C, 0x43, 0x5A, 0xEB, 0xF8, 0x9D, 0x91, 0x4D, 0x1C, 0x71, 0xCD, 0x7D, 0x46, 0x38, 0xBE,
    0x7C, 0x82, 0x74, 0xC1, 0x01, 0xE6, 0x9F, 0x16, 0x9C, 0xF5, 0xB3, 0xE9, 0x74, 0xEF, 0x13, 0x9C,
    0xF5, 0x73, 0xE8, 0x60, 0x27, 0x74, 0xD6, 0xCF, 0xA1, 0x03, 0xEE, 0x47, 0x59, 0x3F, 0x87, 0x0E,
    0x46, 0x7B, 0x6F, 0x9E, 0x67, 0x89, 0xC2, 0x14, 0x03, 0x17, 0x82, 0x0B, 0xAD, 0x8D, 0xED, 0xD8,
    0x00, 0xE3, 0x52, 0xD9, 0x3E, 0x24, 0x00, 0x00, 0xC0, 0x4E, 0x01, 0x00, 0x00, 0x90, 0xFD, 0xBE,
    0xF6, 0xFA, 0x8D, 0x80, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xC1, 0x8A, 0x9B, 0x29, 0x02,
    0x11, 0x8C, 0x97, 0xB0, 0xA5, 0x8B, 0x18, 0xBF, 0xBA, 0x6F, 0x3F, 0x02, 0x52, 0xBB, 0x7A, 0x74,
    0xDE, 0x22, 0x27, 0x0A, 0x03, 0x40, 0xFA, 0x47, 0x11, 0xA8, 0x90, 0xC6, 0x18, 0xC7, 0x35, 0xB4,
    0x87, 0x47, 0x35, 0x67, 0x06, 0x00, 0xF8, 0x83, 0x0C, 0xA0, 0x7A, 0x1A, 0x77, 0x67, 0x14, 0x7B,
    0x2E, 0x5F, 0xF4, 0x0A, 0x40, 0x5D, 0x1E, 0xE5, 0x61, 0xB7, 0xCE, 0xAF, 0x21, 0x75, 0x42, 0xB9,
    0x9C, 0xFB, 0x0C, 0xF5, 0x3C, 0x8E, 0x76, 0xD2, 0x4B, 0x79, 0x0F, 0x86, 0x19, 0xA8, 0x88, 0x8E,
    0x26, 0x74, 0x91, 0x0D, 0xA7, 0xE2, 0xDB, 0xD0, 0xCE, 0x41, 0x3E, 0x1F, 0x40, 0x3C, 0x72, 0xC6,
    0x31, 0x3E, 0xDD, 0x27, 0xFF, 0x2D, 0x60, 0xBC, 0x07, 0x00, 0xFE, 0x7F, 0x1B, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x9F, 0x31, 0x56, 0x8C, 0x63, 0x0C, 0x1D, 0xB1, 0x11, 0x1B, 0xD4, 0x47,
    0x65, 0xD3, 0x57, 0x46, 0xE7, 0x69, 0x75, 0x98, 0x7C, 0x67, 0x58, 0x78, 0x78, 0x69, 0x00, 0x31,
    0xCB, 0x9F, 0xEC, 0xB8, 0x89, 0xE3, 0x1D, 0xE3, 0x0C, 0x66, 0x27, 0x09, 0x31, 0x00, 0xFF, 0x11,
    0x00, 0xA0, 0xF3, 0x21, 0x0A, 0x7E, 0x24, 0x09, 0x49, 0xA2, 0xCF, 0x13, 0x15, 0xB5, 0x6D, 0xA2,
    0x5D, 0xAB, 0x1A, 0xBB, 0x5A, 0x6D, 0x82, 0x5D, 0x35, 0xA0, 0x6D, 0x5B, 0x0D, 0xC4, 0xB6, 0xAD,
    0x40, 0x92, 0xB6, 0x06, 0x20, 0x56, 0x03, 0x90, 0x68, 0xC2, 0xEF, 0x37, 0x3E, 0x20, 0x56, 0xDF,
    0x8B, 0x89, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB4, 0x69, 0x92, 0xC0, 0x02, 0x00, 0x50, 0x04,
    0x72, 0x27, 0xE9, 0xB4, 0x32, 0xCA, 0xCF, 0xCB, 0x62, 0x39, 0xF5, 0x00, 0x30, 0x67, 0xE4, 0x41,
    0x00, 0x54, 0x74, 0x20, 0x75, 0x6B, 0x6B, 0x00, 0x0D, 0xC9, 0x31, 0x06, 0x90, 0xE0, 0xBC, 0x00,
    0x40, 0x0A, 0xE3, 0xB9, 0xE7, 0x1B, 0xE0, 0xF8, 0x95, 0xFE, 0x4E, 0x32, 0xE2, 0xF6, 0xDC, 0x44,
    0xF5, 0x6F, 0x70, 0x78, 0xB3, 0x11, 0x99, 0xFE, 0x8C, 0x69, 0x6E, 0xDE, 0x71, 0x99, 0x2E, 0xFD,
    0x26, 0xF5, 0x05, 0x79, 0x00, 0x00, 0xE8, 0xF8, 0xD3, 0xB1, 0x74, 0x26, 0x4B, 0xC5, 0x46, 0x3E,
    0x6A, 0x37, 0x2A, 0x3E, 0xC2, 0xA7, 0xE3, 0xBC, 0x94, 0x29, 0x13, 0x1C, 0x64, 0x14, 0xF7, 0x1C,
    0x97, 0x32, 0x61, 0x52, 0xE3, 0xCD, 0xFE, 0xE7, 0x7D, 0x57, 0xAC, 0xA2, 0xB5, 0xB7, 0x6F, 0x55,
    0xC6, 0xBC, 0xE7, 0x0B, 0x55, 0xCB, 0xAF, 0xB3, 0x92, 0x35, 0xB9, 0x32, 0xDD, 0x63, 0xAA, 0xDA,
    0x3A, 0x7B, 0xA9, 0x34, 0x7D, 0xB4, 0xA4, 0x5E, 0xDF, 0x95, 0x31, 0xFB, 0x72, 0xEA, 0x0B, 0x4B,
    0xE9, 0x50, 0x68, 0x78, 0xBE, 0x17, 0x4A, 0xFF, 0x5E, 0x41, 0x98, 0x36, 0xA6, 0xB7, 0x11, 0x57,
    0x91, 0xF1, 0x78, 0x99, 0xA6, 0x32, 0x42, 0x5B, 0x57, 0xFB, 0x1B, 0x31, 0x8E, 0x1B, 0x3B, 0xE9,
    0xE2, 0x3A, 0x78, 0x01, 0x00, 0xC0, 0x1C, 0x2A, 0x2B, 0x31, 0x62, 0xDD, 0xF2, 0x75, 0x80, 0x92,
    0x8C, 0x63, 0x8C, 0x13, 0xB1, 0x2A, 0x5A, 0xE9, 0xF9, 0xA5, 0x5C, 0xAA, 0x99, 0x32, 0xDE, 0x3D,
    0xBD, 0xA9, 0xD0, 0x11, 0x23, 0xBD, 0x26, 0x96, 0xFD, 0xFB, 0xCC, 0x4F, 0x89, 0x93, 0xCA, 0xA5,
    0xBE, 0x97, 0x91, 0xFE, 0xD2, 0x93, 0x8E, 0x9C, 0xB3, 0x6B, 0xA7, 0x36, 0xC2, 0x78, 0xD1, 0xDB,
    0x78, 0x53, 0x70, 0xF5, 0x6A, 0x96, 0x5D, 0x1C, 0x2D, 0x19, 0x97, 0xDA, 0xF4, 0xDA, 0x92, 0x0F,
    0x00, 0xC0, 0xF4, 0x51, 0x8C, 0xDA, 0xE8, 0x0F, 0x23, 0x26, 0x8F, 0x4B, 0xCB, 0x58, 0x92, 0x51,
    0xA7, 0x23, 0x75, 0x0E, 0x65, 0xD2, 0x9A, 0x7E, 0xD6, 0x79, 0xCE, 0xF5, 0x68, 0xB4, 0x65, 0x7D,
    0x75, 0xCF, 0x2E, 0x6D, 0x84, 0x79, 0x8F, 0xF7, 0x9E, 0x37, 0x07, 0xE5, 0xD5, 0xF6, 0x47, 0x66,
    0x6E, 0xF7, 0x7C, 0x7E, 0x8A, 0x11, 0x75, 0xE3, 0xFA, 0x3E, 0xF1, 0x02, 0x7D, 0xCB, 0xDC, 0x46,
    0xC8, 0xAB, 0xA6, 0x02, 0xA0, 0x1E, 0x2B, 0xD2, 0x4B, 0x1B, 0xE9, 0xE4, 0x40, 0x83, 0x63, 0x5C,
    0xB7, 0xC5, 0xBD, 0x27, 0x84, 0x49, 0x15, 0x3C, 0xEE, 0xBB, 0x1D, 0x25, 0x99, 0x07, 0xC2, 0x84,
    0xB2, 0x73, 0xE5, 0x12, 0xE7, 0xD8, 0x3D, 0xAE, 0x64, 0x77, 0x67, 0x34, 0xD1, 0x51, 0x3D, 0xA4,
    0xF3, 0x18, 0xA7, 0x29, 0x34, 0x1E, 0x35, 0x23, 0x97, 0x3D, 0x87, 0xB7, 0x66, 0x0C, 0x35, 0xBC,
    0x73, 0xF7, 0xA9, 0x45, 0x9D, 0xFA, 0xE8, 0x98, 0xDD, 0x8B, 0x81, 0x5B, 0x59, 0x35, 0x3A, 0xFC,
    0x6F, 0xE8, 0xAE, 0x6A, 0x09, 0x11, 0x39, 0x3B, 0x07, 0x00, 0x08, 0x80, 0xFC, 0xDF, 0x7F, 0x5F,
    0x01, 0x78, 0x91, 0xA3, 0x47, 0x8F, 0x0E, 0x00, 0x00, 0x4C, 0x30, 0x94, 0x7A, 0x81, 0x19, 0x17,
    0x2E, 0xE3, 0x0D, 0x38, 0x30, 0xCB, 0x2D, 0xE8, 0x5C, 0x64, 0xF8, 0x81, 0x7D, 0x1E, 0x61, 0x87,
    0xFE, 0x3A, 0x8F, 0xA6, 0xB9, 0xD1, 0x1B, 0xB1, 0x45, 0x51, 0x83, 0x38, 0x90, 0x08, 0x6A, 0x37,
    0x5D, 0x21, 0xB0, 0xBF, 0x32, 0xF6, 0x0E, 0xD5, 0x04, 0x89, 0xCE, 0xC8, 0xB6, 0x03, 0xF5, 0x62,
    0x04, 0x00, 0xA0, 0x08, 0xE0, 0xA4, 0x8A, 0x3F, 0xDC, 0xC3, 0x29, 0x30, 0xF8, 0xE4, 0x69, 0x60,
    0x94, 0x13, 0x18, 0x47, 0xE0, 0x54, 0xC3, 0xAE, 0xD9, 0xB3, 0xD9, 0x35, 0x7B, 0x76, 0xB4, 0xDA,
    0x02, 0x3E, 0x33, 0x5D, 0x39, 0x1D, 0x73, 0x67, 0x58, 0x65, 0xCD, 0x3E, 0x7E, 0xBC, 0xDA, 0xF5,
    0x3A, 0xE1, 0xAD, 0x85, 0xEF, 0x6C, 0xEF, 0x23, 0x6C, 0xF8, 0xA3, 0x4F, 0xD6, 0x0A, 0x7B, 0xEF,
    0x0D, 0x83, 0x9B, 0x26, 0xC5, 0x86, 0x93, 0xE3, 0x71, 0x39, 0xA5, 0xAF, 0xD0, 0x97, 0xA5, 0x95,
    0x93, 0xE9, 0xCC, 0x56, 0x68, 0xBB, 0x82, 0x2C, 0xF9, 0xB2, 0x29, 0x2C, 0xAA, 0xBB, 0xEB, 0x1D,
    0x02, 0x70, 0xD9, 0x7A, 0x4E, 0x20, 0x4E, 0x56, 0x9F, 0x33, 0x6F, 0x81, 0x2B, 0x1D, 0x71, 0x5A,
    0x54, 0xBB, 0x0A, 0x78, 0x01, 0x4F, 0x59, 0xCD, 0x0A, 0xDC, 0xAB, 0xB6, 0xE8, 0x03, 0x50, 0xDB,
    0xFD, 0xEF, 0xAF, 0xEF, 0xAE, 0x6F, 0xED, 0x3E, 0xB5, 0x8E, 0x93, 0x81, 0x27, 0x80, 0x83, 0x51,
    0x27, 0x89, 0x03, 0xC4, 0x67, 0xF0, 0x05, 0x8D, 0xFE, 0x76, 0x79, 0xE2, 0xB6, 0x11, 0x9A, 0x4E,
    0x63, 0x1C, 0xFB, 0xF2, 0x74, 0xB5, 0xC3, 0x1F, 0x75, 0x2F, 0x2E, 0x86, 0x83, 0x44, 0xF8, 0xB2,
    0xE5, 0xC4, 0x09, 0x45, 0x52, 0xC1, 0x9D, 0x9B, 0x50, 0xA1, 0x82, 0x34, 0x09, 0xB6, 0xF0, 0x6C,
    0x1E, 0x05, 0x1C, 0x7E, 0xAD, 0x1D, 0xEF, 0xC1, 0xF0, 0x3E, 0x73, 0x36, 0xB9, 0x2D, 0xCE, 0x5A,
    0xFD, 0x2C, 0x94, 0xB6, 0xE5, 0xCD, 0x1A, 0xCB, 0x6D, 0x7A, 0x3D, 0x38, 0xC1, 0x6A, 0xA5, 0xC1,
    0xF3, 0x65, 0xDF, 0x2C, 0x8E, 0x9A, 0xBD, 0x01, 0xFC, 0x73, 0xAB, 0xBE, 0x04, 0x0E, 0x00, 0x68,
    0xD6, 0x53, 0x0F, 0x08, 0x5C, 0x79, 0x65, 0xAB, 0x37, 0x53, 0x50, 0x01, 0x42, 0x8E, 0x4E, 0xEC,
    0xA0, 0xE0, 0x52, 0x3D, 0x29, 0xE8, 0x20, 0x02, 0xC0, 0xC3, 0x5F, 0xDF, 0xC5, 0x44, 0xBD, 0x04,
    0x64, 0x4C, 0xE5, 0xC3, 0xCE, 0xDF, 0xCB, 0xB9, 0x0B, 0xE6, 0x60, 0x0E, 0x46, 0xD4, 0x7A, 0x4F,
    0x0E, 0xB6, 0x03, 0x07, 0x6D, 0xA7, 0xB9, 0x7D, 0x0D, 0x37, 0x7D, 0xE1, 0x7E, 0x9C, 0x1D, 0x16,
    0x71, 0x0D, 0x61, 0xC8, 0x84, 0x60, 0xD1, 0x80, 0x64, 0xA1, 0x40, 0x38, 0xAD, 0x54, 0x5A, 0xE5,
    0xE1, 0x22, 0xC0, 0xC6, 0x91, 0x52, 0xE9, 0x80, 0x99, 0x38, 0x55, 0x22, 0x66, 0x39, 0x3A, 0x29,
    0x33, 0x0E, 0xB8, 0x2D, 0x07, 0xFD, 0x0C, 0x82, 0xC7, 0x93, 0xA8, 0x74, 0x2F, 0x2F, 0xCA, 0xDA,
    0x8B, 0x1F, 0x9E, 0x4B, 0x38, 0x55, 0x9D, 0x11, 0xFA, 0x14, 0x52, 0x85, 0x65, 0xB3, 0xD9, 0x43,
    0x42, 0x82, 0x30, 0x91, 0x46, 0xC7, 0x19, 0x28, 0x07, 0xF3, 0x0C, 0xD1, 0x62, 0x75, 0x0B, 0x2D,
    0x5F, 0x78, 0x49, 0x1B, 0x04, 0x7A, 0x46, 0xDC, 0x56, 0x31, 0x28, 0xF3, 0x91, 0x21, 0x8E, 0x22,
    0xA1, 0xBA, 0xD0, 0x2E, 0x4E, 0x7D, 0xAA, 0x4F, 0x75, 0xEA, 0x78, 0x35, 0x75, 0xA7, 0x01, 0x00,
    0x04, 0xF1, 0x21, 0xF2, 0x8F, 0x15, 0x75, 0x11, 0x10, 0xCE, 0x1C, 0xF4, 0xE5, 0x64, 0x7E, 0xA5,
    0x6B, 0x93, 0xB0, 0x38, 0x35, 0x0E, 0x80, 0x1F, 0x30, 0x73, 0xA0, 0x53, 0xA5, 0xC3, 0x80, 0x71,
    0x98, 0x0F, 0x15, 0x23, 0x30, 0x45, 0x99, 0xC2, 0xC6, 0xFC, 0xB9, 0x1F, 0x77, 0x47, 0xE9, 0xE6,
    0x76, 0xEA, 0x27, 0xBC, 0x83, 0x09, 0x39, 0xDA, 0x00, 0x1D, 0x5C, 0xA9, 0x02, 0x82, 0xA9, 0x56,
    0xE3, 0x85, 0xDA, 0x19, 0x0F, 0x2E, 0x0F, 0x47, 0x7D, 0x21, 0x8D, 0x40, 0xF8, 0x09, 0xB8, 0x21,
    0x28, 0xA0, 0x3F, 0xEA, 0xB2, 0xD4, 0xD6, 0x00, 0x82, 0x74, 0xDB, 0xA8, 0xBB, 0xA8, 0xE7, 0xFC,
    0x55, 0xF3, 0xD9, 0x9A, 0x1E, 0xE2, 0x20, 0x9F, 0xD8, 0xD3, 0x34, 0x60, 0xE2, 0x20, 0x06, 0x1E,
    0x10, 0x91, 0x70, 0xE4, 0xEF, 0x87, 0x9B, 0xBF, 0x0A, 0xC3, 0xD0, 0x98, 0xD6, 0xF7, 0x3B, 0x18,
    0x84, 0x9B, 0x94, 0x8E, 0x99, 0x75, 0xD8, 0x7A, 0x6F, 0x34, 0x27, 0x39, 0x85, 0xC0, 0x81, 0x0D,
    0x48, 0x22, 0xBC, 0x22, 0xAB, 0xB8, 0x90, 0xB9, 0x65, 0xF9, 0xEB, 0x84, 0x33, 0x56, 0xD5, 0x8F,
    0x83, 0xFB, 0x5F, 0x62, 0x52, 0x2C, 0x00, 0xFB, 0x27, 0x67, 0x81, 0xB8, 0x9A, 0x0D, 0xFF, 0xCC,
    0xBD, 0x00, 0xCA, 0xED, 0x43, 0xF0, 0x90, 0x06, 0x29, 0xA0, 0x1D, 0x9C, 0x2E, 0xD4, 0x79, 0x71,
    0xCD, 0xFB, 0x6F, 0xEA, 0xC8, 0xC9, 0x11, 0xE7, 0xBB, 0x7D, 0x6F, 0xA2, 0xEC, 0x70, 0x27, 0x28,
    0x07, 0x0B, 0x15, 0xE2, 0x34, 0x93, 0x4A, 0xB2, 0x40, 0xA2, 0x05, 0x61, 0x10, 0x10, 0xDC, 0x94,
    0x4A, 0x6C, 0xE4, 0xE0, 0xB1, 0xEA, 0x88, 0xE0, 0xF5, 0x8F, 0xBA, 0x3E, 0xC3, 0x03, 0x57, 0xFB,
    0x55, 0x36, 0x03, 0x30, 0x77, 0x05, 0xA9, 0xE6, 0x9A, 0xE3, 0xDA, 0x62, 0x87, 0x93, 0x80, 0xE7,
    0x35, 0x31, 0xE8, 0xC8, 0xD7, 0xCE, 0x66, 0x18, 0x83, 0x11, 0xD1, 0x63, 0x85, 0xC1, 0x81, 0x4C,
    0x2E, 0x9F, 0x46, 0x11, 0x18, 0xA0, 0x5D, 0xBB, 0xC1, 0xCE, 0xE6, 0x22, 0x81, 0x50, 0x09, 0x50,
    0x7A, 0x64, 0xAD, 0xBC, 0xD1, 0x85, 0xBF, 0x14, 0x68, 0x17, 0xA4, 0x7F, 0x1C, 0xDF, 0x62, 0x00,
    0x24, 0x33, 0xF7, 0xBA, 0x38, 0xFE, 0x53, 0x7F, 0x96, 0xB3, 0xE4, 0x00, 0x21, 0x1C, 0xA0, 0x04,
    0x38, 0x1F, 0x61, 0x68, 0x7A, 0x02, 0x44, 0xD4, 0xE2, 0xC5, 0xC3, 0x5B, 0xAD, 0x04, 0x0E, 0xB5,
    0x98, 0xA6, 0xE5, 0xF3, 0x3C, 0xB5, 0x6F, 0xD5, 0x78, 0x9F, 0x54, 0x2C, 0x50, 0x28, 0xC7, 0x1F,
    0xB0, 0xC1, 0x69, 0x03, 0x6F, 0x27, 0x94, 0x8C, 0x1C, 0x4E, 0x4D, 0x5B, 0xCA, 0x77, 0xBB, 0x93,
    0x01, 0x0D, 0x03, 0x4A, 0x84, 0xF0, 0x9F, 0x4B, 0x06, 0x01, 0x82, 0x18, 0x03, 0x35, 0x73, 0x3C,
    0x9F, 0x1F, 0x43, 0x02, 0x00, 0x40, 0x42, 0xA2, 0xD4, 0x70, 0xD2, 0x92, 0xC8, 0x15, 0x36, 0x01,
    0x00, 0xCE, 0x43, 0x3F, 0x1C, 0xE9, 0x52, 0x47, 0xCB, 0x5C, 0x66, 0x10, 0xBC, 0x5B, 0x02, 0x83,
    0x0B, 0x1C, 0x53, 0x01, 0x0E, 0x91, 0xEF, 0x88, 0x47, 0x90, 0x54, 0x7D, 0xDC, 0xEC, 0xF1, 0x32,
    0x9C, 0xD2, 0xAB, 0xAA, 0x1A, 0xAF, 0x8F, 0x8A, 0xB0, 0x14, 0x70, 0x55, 0x44, 0x34, 0x03, 0xF0,
    0x9C, 0xE0, 0x24, 0x57, 0x06, 0x1F, 0x4E, 0x5C, 0x27, 0x60, 0x91, 0x9C, 0x6E, 0xE8, 0xE8, 0x1D,
    0x34, 0x35, 0x1C, 0x9C, 0x03, 0xC2, 0x49, 0x40, 0xE8, 0x29, 0x12, 0x04, 0x76, 0x0E, 0x2E, 0x09,
    0x88, 0x6D, 0x3A, 0x55, 0xDF, 0x6B, 0x03, 0x0C, 0x43, 0x55, 0xFB, 0xB1, 0xE2, 0x3E, 0xCF, 0xF4,
    0x22, 0x09, 0x42, 0x40, 0x72, 0x1E, 0x64, 0x61, 0x0F, 0x47, 0x1A, 0x56, 0xF8, 0x0B, 0x36, 0x0B,
    0x45, 0xF2, 0x85, 0xBB, 0xAE, 0x77, 0x30, 0xDD, 0xFC, 0x1C, 0xF4, 0x9F, 0x34, 0x4F, 0x4C, 0xE6,
    0x90, 0x93, 0x74, 0x48, 0xE8, 0xC6, 0xF0, 0xA5, 0x1C, 0xC0, 0x92, 0x74, 0xAF, 0x7D, 0x75, 0xF0,
    0xE1, 0x9B, 0x00, 0xC4, 0x52, 0x96, 0x07, 0x40, 0xB7, 0x95, 0x44, 0x1C, 0x5A, 0x4F, 0xE2, 0x9E,
    0x87, 0x1A, 0x43, 0x7F, 0x57, 0x6E, 0xCF, 0xD1, 0x00, 0xE1, 0x1B, 0xA5, 0x0F, 0x29, 0xDC, 0x39,
    0x45, 0x38, 0x8F, 0xA5, 0x65, 0xB8, 0x11, 0x22, 0xD1, 0x8D, 0xD2, 0xFA, 0x31, 0xED, 0x3C, 0xEE,
    0xAA, 0x00, 0x69, 0xD7, 0x93, 0x75, 0x40, 0x14, 0x14, 0x35, 0x53, 0x61, 0xA5, 0x8F, 0xA0, 0x7C,
    0xEF, 0x5D, 0x00, 0x00, 0x20, 0xB3, 0xC7, 0x37, 0x11, 0x8E, 0x63, 0x5E, 0xAE, 0x1F, 0x7E, 0xC7,
    0xDC, 0xA7, 0x0B, 0xA1, 0x00, 0xAA, 0x20, 0xB8, 0xD7, 0x1D, 0x5F, 0x15, 0x00, 0x78, 0x25, 0xFF,
    0xFC, 0xFB, 0x6F, 0x79, 0xAD, 0x0A, 0xE1, 0x56, 0xC8, 0x43, 0xE2, 0xDC, 0x19, 0x93, 0x8C, 0xB0,
    0x1A, 0x13, 0x25, 0x8C, 0x16, 0x5E, 0x7A, 0xFB, 0x9E, 0x0B, 0x72, 0xFD, 0xF6, 0x48, 0xDE, 0xAE,
    0x07, 0xFE, 0x93, 0x01, 0x00, 0x00, 0xCC, 0x3F, 0x86, 0x60, 0xDE, 0x8B, 0xDF, 0xDC, 0x63, 0x68,
    0x3D, 0x67, 0x5D, 0x4D, 0x7A, 0xD4, 0x1E, 0x2F, 0x63, 0x98, 0xFE, 0x35, 0xCD, 0x74, 0xC0, 0x27,
    0x99, 0xAE, 0x28, 0x14, 0x5A, 0xB9, 0x30, 0x53, 0x5C, 0x4B, 0x30, 0x9E, 0x6A, 0xC5, 0x50, 0xBC,
    0xB8, 0x0C, 0x4F, 0x16, 0x00, 0x00, 0x00, 0x00, 0x60, 0x83, 0xF0, 0x2B, 0x57, 0x78, 0x2E, 0xDD,
    0xF8, 0x28, 0x30, 0x0C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE0, 0x35, 0x87, 0x26, 0x50,
    0x42, 0x63, 0xE6, 0x4E, 0x84, 0x4B, 0x04, 0x3B, 0xC9, 0x26, 0x7F, 0x1C, 0xCB, 0xA0, 0x06, 0xE5,
    0x37, 0xF1, 0x59, 0xAF, 0xCE, 0x21, 0x4E, 0xBF, 0x82, 0x31, 0x45, 0xD6, 0x80, 0x03, 0x6E, 0x00,
    0x60, 0x3D, 0x1B, 0xDA, 0x20, 0x5B, 0xEC, 0x12, 0x9E, 0xC8, 0x3D, 0xF1, 0x78, 0xB1, 0x81, 0xE7,
    0x39, 0x68, 0x3A, 0xEC, 0x7D, 0x2E, 0x9B, 0x3D, 0xA0, 0x66, 0x0E, 0x00, 0x12, 0xE0, 0x05, 0xC9,
    0x63, 0xE5, 0x07, 0x26, 0x87, 0xD2, 0x16, 0xE9, 0x01, 0xEA, 0xDD, 0x8D, 0xC9, 0xE0, 0x4B, 0x0E,
    0x33, 0xCC, 0x4C, 0x1F, 0x27, 0x39, 0x96, 0x0B, 0xDC, 0xE3, 0x60, 0x91, 0x10, 0x32, 0x60, 0x16,
    0x9D, 0xAC, 0x53, 0xAA, 0xBA, 0x2F, 0x50, 0x40, 0xB9, 0xA7, 0x36, 0x38, 0x73, 0x64, 0x5D, 0x22,
    0xA9, 0x0C, 0x68, 0x87, 0x8B, 0x19, 0x29, 0xBC, 0x34, 0x8E, 0x19, 0xBA, 0x58, 0xD5, 0xFA, 0x48,
    0xEA, 0x56, 0xCF, 0xB4, 0x66, 0x0C, 0x09, 0x01, 0x92, 0xE5, 0x01, 0xB8, 0x6F, 0x66, 0xE1, 0xB6,
    0x41, 0x64, 0x13, 0x4F, 0x99, 0xEE, 0xD4, 0xBC, 0xE4, 0x09, 0x3A, 0x20, 0xF3, 0xDC, 0x9B, 0x15,
    0x7B, 0xDB, 0x62, 0x57, 0xF8, 0x1A, 0x88, 0xDE, 0xD3, 0x89, 0x8F, 0xF8, 0x0D, 0xC8, 0xB1, 0xDF,
    0xDC, 0x40, 0x6A, 0x1D, 0x94, 0x11, 0x78, 0xEC, 0x39, 0xEC, 0x14, 0x03, 0x31, 0xCC, 0x87, 0x0C,
    0xCD, 0x59, 0x62, 0x40, 0xF3, 0x1C, 0x47, 0x3E, 0x31, 0x06, 0x79, 0xF9, 0xE4, 0xB4, 0x5F, 0xFA,
    0x57, 0x85, 0x8A, 0x93, 0x3A, 0x20, 0xBC, 0xE1, 0xA8, 0x61, 0x12, 0x66, 0xCB, 0x01, 0x04, 0x00,
    0x91, 0xE4, 0x50, 0xE5, 0x55, 0xB3, 0xFA, 0x18, 0x60, 0xF4, 0x76, 0xB4, 0xF8, 0x28, 0x2E, 0x2F,
    0xC1, 0xFB, 0x4E, 0x33, 0x14, 0x28, 0x8F, 0x83, 0x43, 0xC0, 0xC0, 0x11, 0xC2, 0x0F, 0x85, 0x5B,
    0x7D, 0xF5, 0x02, 0x07, 0x0A, 0x12, 0x2A, 0xAB, 0xE6, 0x38, 0x33, 0x0D, 0x2C, 0x68, 0xFB, 0xB9,
    0x34, 0x33, 0x41, 0xDF, 0xD9, 0x93, 0x73, 0x3D, 0x19, 0x4B, 0x8E, 0x0A, 0xDE, 0x73, 0xC0, 0xB8,
    0x31, 0x00, 0x94, 0x9D, 0xBD, 0x27, 0x0E, 0xE0, 0x72, 0x9C, 0x7E, 0x0F, 0xA6, 0x07, 0x3E, 0xD7,
    0x50, 0xBF, 0x8E, 0x80, 0x59, 0xB3, 0x3A, 0xEE, 0x9F, 0xAF, 0x73, 0x79, 0x92, 0x5B, 0x15, 0xF7,
    0x92, 0xEF, 0x12, 0x72, 0x0A, 0x1E, 0x00, 0xBD, 0x7E, 0x1B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
s32 __stdcall BinkLogoAddress(void) { return (s32)(uintptr_t)g_logoData; }
void __stdcall BinkFreeGlobals(void) {
    if (g_binkLog) {
        BINK_LOG( "BinkFreeGlobals called!\n");
        BINK_FFLUSH();
        fclose(g_binkLog);
        g_binkLog = NULL;
    }
}

void __stdcall BinkGetPlatformInfo(void* info) {
    if (info) memset(info, 0, 32);
}

// orig 10007E50 — remember the func, call it to collect the DEVOPEN, and
// report whether one is registered. A different func may only be installed
// while no handle has opened a device (orig [10041B90] refcount).
s32 __stdcall BinkSetSoundSystem(void* func, s32 param) {
    LOG_ORD(49);
    if (!func) return 0;
    if (g_soundSysFunc && g_soundSysFunc != func && g_soundOpenCount) return 0;
    g_soundSysFunc = func;
    {
        BINK_DEVOPEN devopen =
            (BINK_DEVOPEN)((BINK_SOUNDSYSFN)func)((void*)(intptr_t)param);
        if (devopen) g_devOpen = devopen;   // orig 10007E85 keeps the old one
    }
    return g_devOpen ? 1 : 0;               // orig 10007E90 setne
}

// orig 1002A940 — auto mode loads DSOUND.DLL, finds DirectSoundCreate, runs
// one init/uninit probe cycle (checking that DirectSoundCreate, GetCaps and
// SetCooperativeLevel all succeed) and hands back the DS DEVOPEN. A non-zero
// param is a caller-provided IDirectSound*. Any failure returns NULL so the
// caller can fall back (RA2 drops back to BinkOpenWaveOut).
void* __stdcall BinkOpenDirectSound(void* param) {
    LOG_ORD(35);
    return bink_ds_factory(param);
}
void* __stdcall BinkOpenWaveOut(void* param) {
    LOG_ORD(38);
    (void)param;
    return (void*)bink_devopen_waveout;
}
// orig 10028F90 — run the Miles loader: no HDIGDRIVER means no driver (NULL),
// otherwise resolve MSS32.DLL once and hand back the Miles DEVOPEN (10029200).
void* __stdcall BinkOpenMiles(void* param) {
    LOG_ORD(36);
    return bink_miles_factory(param);
}

// Orig BinkOpenTrack (:16756) returns a 28-byte TRACK object
// ([4]=parent bink, [5]=decoder, [6]=trackIndex); BinkGetTrackData
// (:16810) and BinkCloseTrack take THAT object, not HBINK. We keep a
// slot registry so CloseTrack/GetTrackData can validate the pointer
// (tests pass arbitrary non-track pointers and expect no crash).
#define MAX_TRACK_OBJS 32
static struct { void* obj; void* bink; s32 track; } g_trackObjs[MAX_TRACK_OBJS];

void* __stdcall BinkOpenTrack(HBINK bink, s32 track) { LOG_ORD(37);
    if (!bink || track < 0 || (u32)track >= bink->NumTracks) return NULL;
    // Orig BinkOpenTrack (:16756): TrackTypes[i] = (flags<<16)|rate from
    // columnar header; requires bit 31 set = flags bit 15 (0x8000 present).
    // Reject tracks without it (matches orig returning NULL + empty error).
    if (!bink->TrackSizes || (bink->TrackSizes[track] & 0x8000) == 0) return NULL;
    for (int i = 0; i < MAX_TRACK_OBJS; i++) {
        if (!g_trackObjs[i].obj) {
            void* obj = bink_malloc(8);
            if (!obj) return NULL;
            *(void**)obj = bink;
            *((s32*)obj + 1) = track;
            g_trackObjs[i].obj = obj;
            g_trackObjs[i].bink = bink;
            g_trackObjs[i].track = track;
            return obj;
        }
    }
    return NULL;
}

static BINK_NOINLINE int track_obj_lookup(void* obj, void** binkOut, s32* trackOut) {
    for (int i = 0; i < MAX_TRACK_OBJS; i++) {
        if (g_trackObjs[i].obj == obj) {
            if (binkOut) *binkOut = g_trackObjs[i].bink;
            if (trackOut) *trackOut = g_trackObjs[i].track;
            return i;
        }
    }
    return -1;
}

void __stdcall BinkCloseTrack(void* track) { LOG_ORD(17);
    int i = track_obj_lookup(track, NULL, NULL);
    if (i >= 0) {
        bink_free(g_trackObjs[i].obj);
        g_trackObjs[i].obj = NULL;
    }
}

s32 __stdcall BinkGetTrackData(void* track, void* dest) { LOG_ORD(26);
    // Orig (:16810): walks the parent's audio ring and decodes the current
    // frame's audio into dest, returns bytes written. Our decode is eager
    // in DoFrame — this copies the last decoded block of the track.
    void* bink = NULL;
    s32 t = 0;
    if (!track || !dest) return 0;
    if (track_obj_lookup(track, &bink, &t) < 0) return 0;
    int si = audio_state_find(bink);
    if (si < 0 || !g_audioState[si].buffers || !g_audioState[si].decoders) return 0;
    if ((u32)t >= g_audioState[si].numTracks) return 0;
    if (!g_audioState[si].decoders[t] || !g_audioState[si].buffers[t]) return 0;
    // Return only the bytes decoded for the current frame (variable per
    // frame: 34560 on frame0, 1920/3840 alternating, 0 on tail frames —
    // matches orig per-frame GetTrackData sizes exactly).
    u32 bytes = (g_audioState[si].trackBytes && (u32)t < g_audioState[si].numTracks) ?
        g_audioState[si].trackBytes[t] : g_audioState[si].bufSize;
    if (bytes > g_audioState[si].bufSize) bytes = g_audioState[si].bufSize;
    if (bytes == 0) return 0;
    memcpy(dest, g_audioState[si].buffers[t], bytes);
    return (s32)bytes;
}

s32 __stdcall BinkGetTrackType(HBINK bink, s32 track) { LOG_ORD(29);
    // orig 1000B030: return TrackTypes[track]; 0 if bink is NULL.
    if (!bink || track < 0 || (u32)track >= bink->NumTracks || !bink->TrackSizes)
        return 0;
    return (s32)bink->TrackSizes[track];
}

s32 __stdcall BinkGetTrackMaxSize(HBINK bink, s32 track) { LOG_ORD(28);
    // orig 1000B070: return TrackMaxSizes[track]; 0 if bink is NULL.
    if (!bink || track < 0 || (u32)track >= bink->NumTracks || !bink->TrackMaxSizes)
        return 0;
    return (s32)bink->TrackMaxSizes[track];
}

s32 __stdcall BinkGetTrackID(HBINK bink, s32 track) { LOG_ORD(27);
    // orig 1000B050: return TrackIDs[track]; 0 if bink is NULL.
    if (!bink || track < 0 || (u32)track >= bink->NumTracks || !bink->TrackIDs)
        return 0;
    return (s32)bink->TrackIDs[track];
}

// orig 1000AFC0 / 1000AFF0 — only when a device is live (playingtrack != -1)
// and the handle's slot is installed. 692/696 used to be written here but
// nothing ever reads them: those are the handle's slot-3 / slot-4 function
// pointers, which the DEVOPEN fills with the driver's own.
void __stdcall BinkSetVolume(HBINK bink, s32 volume) { LOG_ORD(52);
    s32* raw = (s32*)bink;
    BINKDEV* dev;
    if (!bink || raw[492/4] == -1) return;
    dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
    if (!dev->setVolume) return;
    dev->setVolume(dev, (u32)volume);
}
void __stdcall BinkSetPan(HBINK bink, s32 pan) { LOG_ORD(46);
    s32* raw = (s32*)bink;
    BINKDEV* dev;
    if (!bink || raw[492/4] == -1) return;
    dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
    if (!dev->setPan) return;
    dev->setPan(dev, (u32)pan);
}
void __stdcall BinkSetSpeakerVolumes(HBINK bink, s32* volumes, s32 numBins, s32* volumes2, s32 numBins2) {
    if (!bink) return;
    (void)volumes; (void)numBins; (void)volumes2; (void)numBins2;
}
s32 __stdcall BinkSetSoundTrack(HBINK bink) { LOG_ORD(50);
    // orig 10007EF0: eax = arg; [1003A07C] = eax; ret 4. The arg is a track
    // *id* (not an index, not a handle) that the next BinkOpen will match
    // against TrackIDs — but only when OpenFlags carries 0x4000. One-shot:
    // BinkOpen resets [1003A07C] to -1 at 10008870.
    g_soundTrackSelect = (s32)(intptr_t)bink;
    return g_soundTrackSelect;
}
s32 __stdcall BinkSetSoundTrack4(HBINK bink) {
    if (!bink) return 0;
    return 1;
}
// orig 1000B2E0 — the answer is whatever slot 6 says the device now is. When
// it reports 0 while the handle still thinks the device is up (+0x230 == 1),
// orig rewinds the mixer ring under a spinlock and clears +0x230; our analogue
// of that ring is the pending buffer between BinkDoFrame and BinkCopyToBuffer.
s32 __stdcall BinkSetSoundOnOff(HBINK bink, s32 on) { LOG_ORD(48);
    s32* raw = (s32*)bink;
    BINKDEV* dev;
    s32 ret;
    if (!bink) return 0;
    if (raw[492/4] == -1) return 0;
    dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
    if (!dev->setOnOff) return 0;
    ret = dev->setOnOff(dev, on);
    if (ret == 0 && raw[0x230/4] == 1) {
        bink_audio_pending_reset();
        raw[0x230/4] = 0;                    // orig 1000B36D
    }
    if (g_binkLog) { BINK_LOG( "  SetSoundOnOff(%d) -> state=%d\n", on, ret); BINK_FFLUSH(); }
    return ret;
}
s32 __stdcall BinkSetVideoOnOff(HBINK bink, s32 on) { LOG_ORD(51);
    if (bink) {
        g_videoOnOff = on;
        ((s32*)bink)[564/4] = on;
    }
    return on;
}
void __stdcall BinkPause(HBINK bink, s32 pause) { LOG_ORD(39);
    if (!bink) return;
    u32* u = (u32*)bink;

    // orig 1000A5A0 always drives slot 5, even when the pause state is
    // unchanged (RA2 calls BinkPause every frame); the timing bookkeeping
    // below stays gated on the state actually flipping.
    if (((s32*)bink)[492/4] != -1) {
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (dev->setPause) dev->setPause(dev, pause);
    }

    if (bink->Paused == pause) { g_pauseState = pause; return; }

    u32 timer = (u32)RADTimerRead();
    bink_timeblitframe(bink, timer);
    bink_slowest_frame(bink, timer);
    // orig: lastfinisheddoframe=0 (+? field) — our decode path doesn't model it

    s32 original_pause = bink->Paused;
    bink->Paused = pause;
    g_pauseState = pause;

    timer = (u32)RADTimerRead();

    s32 reset_start_sync = 0;
    if (pause == 0) {
        // resume: restore the pause delta into the sync anchor
        if (original_pause)
            reset_start_sync = 1;
    } else {
        // pause: if no sound, just reset sync time completely
        if (u[140] == 0)
            bink_resettimer(bink);
        if (!original_pause) {
            // snapshot the current delta between start sync and the timer,
            // so we can restore this delta when we resume
            if (bink->playSyncTime)
                bink->playPausedDiff = timer - bink->playSyncTime;
            else
                bink->playPausedDiff = 0;
        }
    }

    if (reset_start_sync)
        bink->playSyncTime = timer - bink->playPausedDiff;
}
void __stdcall BinkSetWillLoop(HBINK bink, s32 loop) {
    // Not in orig_x.dll exports (ord 54 = ExpandBink); added in later SDK
    // versions. Sets a flag so BinkDoFrame wraps to frame 0 at the end.
    // Stored in playSkipInRow (+912), which the comment in binkw32.h marks
    // as unused layout filler — orig has no such counter.
    if (!bink) return;
    bink->playSkipInRow = loop ? 1u : 0u;
}
void __stdcall BinkService(HBINK bink) { LOG_ORD(41);
    if (!bink) return;
    // orig 1000A630 tail: call the device service so the audio ring keeps
    // flowing even when the app only calls BinkService (not BinkDoFrame).
    // Same audio_cs guard for the DirectSound service as in BinkDoFrame.
    if (((s32*)bink)[492/4] != -1) {               // playingtrack != -1
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (dev->service) {
            if (g_dsDev) { audio_cs_enter(); dev->service(dev); audio_cs_leave(); }
            else         { dev->service(dev); }
        }
    }
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        // orig: wrap to 0 when the loop flag is set (BinkSetWillLoop).
        if (bink->playSkipInRow)
            bink->FrameNum = 0;
    }
}
static u32 g_lastFrameTime = 0;
// orig binkread.c:3390 — pure report/evaluate, never a frame-pacer. When the
// decision was already made this frame just echo it (status 1->0 noskip,
// 2->1 skip); otherwise run the full timing check with onlyreportskip=0.
s32 __stdcall BinkShouldSkip(HBINK bink) {
    if (!bink || bink->ReadError || bink->Paused
        || ((u32*)bink)[140] == 0           // playingtracks
        || !g_soundOnOff
        || (bink->FrameNum + 2) >= (s32)bink->NumFrames)
        return 0;
    if (bink->playSkipStatus)              // 0=not checked, 1=noskip, 2=skip
        return bink->playSkipStatus - 1;
    return bink_shouldskip(bink, 0);
}

void __stdcall BinkSetIO(void* func) { LOG_ORD(44);
    // orig 10007ED0: [10041B94] = arg1; ret 4.
    g_ioFunc = func;
}
void __stdcall BinkSetFrameRate(void* rate, void* div) { LOG_ORD(43);
    // orig 10007EA0: [1003A070] = arg1; [10041A7C] = arg2; ret 8.
    g_frameRateOverride = (s32)(intptr_t)rate;
    g_frameRateDiv      = (s32)(intptr_t)div;
}
void __stdcall BinkSetSimulate(s32 speed) { LOG_ORD(47);
    // orig 10007EE0: [1003A078] = arg1; ret 4.
    g_simulateSpeed = speed;
    g_lastFrameTime = (u32)RADTimerRead();
}
void __stdcall BinkSetIOSize(s32 size) { LOG_ORD(45);
    // orig 10007EC0: [1003A074] = arg1; ret 4.
    g_ioSize = size;
}
void __stdcall BinkSetFileOffset(HBINK bink, s32 offset) {
    if (!bink) return;
    bink->HandleBaseOffset = offset;
}
void __stdcall BinkSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
    }

/* ============================================================================
 * BinkBufferDirectDraw phase — BINKBUFFER layout, DDRAW constants, globals.
 * Field offsets below match orig BinkBufferOpen (10006050) exactly.
 * ========================================================================== */

typedef struct BINKBUFFER {
    s32 width;              /* +0x00 */ s32 height;           /* +0x04 */
    s32 winWidth;           /* +0x08 */ s32 winHeight;        /* +0x0C */
    u32 scaleOpts;          /* +0x10 */
    u8* lockPtr;            /* +0x14 */ s32 lockPitch;        /* +0x18 */
    s32 borderX;            /* +0x1C */ s32 borderY;          /* +0x20 */
    s32 screenW;            /* +0x24 */ s32 screenH;          /* +0x28 */
    u32 displayBits;        /* +0x2C */
    s32 borderR;            /* +0x30 */ s32 borderB;          /* +0x34 */
    u32 scaleBits;          /* +0x38 */
    s32 scaledW;            /* +0x3C */ s32 scaledH;          /* +0x40 */
    u32 format;             /* +0x44 */
    void* surface;          /* +0x48 */
    void* clipper;          /* +0x4C */
    s32 screenX;            /* +0x50 */ s32 screenY;          /* +0x54 */
    s32 clientX;            /* +0x58 */ s32 clientY;          /* +0x5C */
    void* hwnd;             /* +0x60 */
    s32 isOverlay;          /* +0x64 */ s32 isBackbuffer;     /* +0x68 */
    s32 overlayVisible;     /* +0x6C */
    s32 swcursor;           /* +0x70 */ s32 hideCount;        /* +0x74 */
    void* rawSurface;       /* +0x78 */
    s32 mode;               /* +0x7C */
    s32 clamp;              /* +0x80 */
    s32 ddrawAcquired;      /* +0x84 */ s32 modeRefFlag;      /* +0x88 */
    void* hbitmap;          /* +0x8C */
    u8* pvBits;             /* +0x90 */ s32 dibPitch;         /* +0x94 */
    void* bmi;              /* +0x98 */
    void* memDC;            /* +0x9C */ void* oldBitmap;      /* +0xA0 */
} BINKBUFFER;   /* size 0xA4 */

/* DirectDraw vtable byte offsets (no ddraw.h — raw fn-ptr casts). */
#define DDVT_RELEASE            8
#define DDVT_CREATECLIPPER      0x10
#define DDVT_CREATESURFACE      0x18
#define DDVT_GETCAPS            0x2C
#define DDVT_SETCOOPLEVEL       0x50
#define DDVT_SETDISPLAYMODE     0x54
#define DDVT_BLT                0x14
#define DDVT_GETPIXELFORMAT     0x54
#define DDVT_LOCK               0x64
#define DDVT_RESTORE            0x6C
#define DDVT_SETCLIPPER         0x70
#define DDVT_UNLOCK             0x80
#define DDVT_UPDATEOVERLAY      0x84
#define DDVT_SETHWND            0x20

/* DDSURFACEDESC.dwFlags bits used by orig. */
#define DDSD_CAPS               0x1
#define DDSD_HEIGHT             0x2
#define DDSD_WIDTH              0x4
#define DDSD_PITCH              0x8
#define DDSD_BACKBUFFERCOUNT    0x20
#define DDSD_PIXELFORMAT        0x1000

/* ddsCaps.dwCaps bits. */
#define DDSCAPS_PRIMARYSURFACE  0x200
#define DDSCAPS_FLIP            0x10
#define DDSCAPS_BACKBUFFER      0x4
#define DDSCAPS_OVERLAY         0x80
#define DDSCAPS_OFFSCREENPLAIN  0x40
#define DDSCAPS_SYSTEMMEMORY    0x800
#define DDSCAPS_VIDEOMEMORY     0x4000

/* DirectDraw cooperative-level flags. */
#define DDSCL_FULLSCREEN        0x1
#define DDSCL_ALLOWREBOOT       0x2
#define DDSCL_NORMAL            0x8
#define DDSCL_EXCLUSIVE         0x10
#define DDSCL_ALLOWMODEX        0x40
#define DDSCL_FPUSETUP          0x1000

/* Blt flags / DDOVER bits. */
#define DDBLT_COLORFILL         0x400
#define DDBLT_WAIT              0x1000000
#define DDOVER_SHOW             0x800
#define DDOVER_HIDE             0x200
#define DDOVER_KEYDEST          0x400
#define DDOVER_KEYSRC           0x80
#define DDLOCK_WAIT             1
#define DDERR_SURFACELOST       0x887601C2

/* BinkBufferOpen flags (low 5 bits = mode, bit23 = exclusive, high byte = reqCaps). */
#define BINKBUFFER_MODEMASK     0x1F
#define BINKBUFFER_EXCL         0x800000
#define BINKBUFFER_REQMASK      0xFF000000

/* BINKBUFFER mode indices (1-based from flags, matched by the 68A8 JT). */
#define BINKMODE_PRIMARY        1
#define BINKMODE_DIB            2
#define BINKMODE_OVERLAY_YV12   3
#define BINKMODE_OVERLAY_YUY2   4
#define BINKMODE_OVERLAY_UYVY   5
#define BINKMODE_OFFSCREEN_YV12 6
#define BINKMODE_OFFSCREEN_YUY2 7
#define BINKMODE_OFFSCREEN_UYVY 8
#define BINKMODE_OFFSCREEN_RGB  9
#define BINKMODE_OFFSCREEN_SYS  10

/* Global state — addresses mirror orig .data/.bss layout. */
static s32 g_ddRefCount;            /* [10041634] ddraw refcount */
static void* g_ddraw;               /* [10041638] IDirectDraw7 */
static void* g_primary;             /* [1004163C] IDirectDrawSurface7 */
static s32 g_resX;                  /* [10041640] BinkBufferSetResolution x */
static s32 g_resY;                  /* [10041644] y */
static s32 g_resBpp;                /* [10041648] bpp */
static s32 g_bytespp;               /* [1004164C] primary bytes-per-pixel */
static u32 g_displayBits;           /* [10041650] bits per pixel (primary) */
static void* g_directDrawCreate;    /* [10041654] DirectDrawCreate proc */
static u32 g_ddrawModule;           /* [10041658] HMODULE (>=0x20 = valid, 1 = fail) */
static u32 g_overlayMask;           /* [1004165C] supported overlay modes bitmask */
static u32 g_offscreenMask;         /* [10041660] supported offscreen modes bitmask */
static s32 g_cdsFlag;               /* [10041664] ChangeDisplaySettings succeeded */
static s32 g_modeRefCount;          /* [10041668] ApplySavedMode refcount */
static s32 g_cursorCacheResult;     /* [10041420] isSoftwareCursor cache */
static void* g_cursorCacheHbr;      /* [1004166C] */
static void* g_cursorCacheSurface;  /* [10041670] */
static s32 g_cursorCacheBits;       /* [10041674] */
static s32 g_cxCursor;              /* [10041678] SM_CXCURSOR */
static s32 g_cyCursor;              /* [10041630] SM_CYCURSOR */
static s32 g_screenW;               /* [10041528] SM_CXSCREEN */
static s32 g_screenH;               /* [10041524] SM_CYSCREEN */
static u32 g_keyColor;              /* [1004152C] 8bpp key = 0xFD, else packed */
static char g_descBuffer[64];       /* [10041424] GetDescription return */
static char g_errorBuffer[256];     /* [10041530] GetError returns this */

/* String constants (orig rdata). */
static const char kMouseClassA[]     = "MouseTypeWind";           /* 10037AA8 */
static const char kMouseClassB[]     = "MouseTypeWind";           /* 10037AA4 */
static const char kNoDirectDraw[]    = "DirectDraw is not available"; /* 10037AB8 */
static const char kNoDIBSection[]    = "Unable to create DIBSection."; /* 10037AD4 */
static const char kNoBlitStyle[]     = "No capable blitting style available."; /* 10037AF4 */
static const char k256Color[]        = "256 color mode not supported."; /* 10037B1C */
static const char kModeNotSupported[] = "Video mode not supported."; /* 10037B3C */
static const char kDDrawCreate[]     = "DirectDrawCreate";        /* 10037B58 */
static const char kDDrawDll[]        = "DDRAW.DLL";               /* 10037B6C */
static const char kDescDIB[]         = "DIB Section";             /* 10037B78 */
static const char kDescPrimary[]     = "DirectDraw primary surface"; /* 10037B84 */
static const char kDescSysRGB[]      = "DirectDraw RGB off-screen system surface"; /* 10037BA0 */
static const char kDescVideoRGB[]    = "DirectDraw RGB off-screen video surface"; /* 10037BCC */
static const char kDescOffUYVY[]     = "DirectDraw UYVY off-screen surface"; /* 10037BF4 */
static const char kDescOffYUY2[]     = "DirectDraw YUY2 off-screen surface"; /* 10037C18 */
static const char kDescOffYV12[]     = "DirectDraw YV12 off-screen surface"; /* 10037C3C */
static const char kDescOvlUYVY[]     = "DirectDraw UYVY overlay"; /* 10037C60 */
static const char kDescOvlYUY2[]     = "DirectDraw YUY2 overlay"; /* 10037C78 */
static const char kDescOvlYV12[]     = "DirectDraw YV12 overlay"; /* 10037C90 */
static const char kOutOfMemory[]     = "Out of memory.";         /* 10037CA8 */

/* Minimal IAT thunks — the DLL imports these; we call them via the loader
 * relocations already present in our own binkw32.dll build. These macros
 * keep the call sites short and self-documenting. */
typedef HRESULT (__stdcall *PFN_DirectDrawCreate)(GUID*, void**, void*);
typedef HMODULE (WINAPI *PFN_LoadLibraryA)(const char*);
typedef FARPROC (WINAPI *PFN_GetProcAddress)(HMODULE, const char*);
typedef BOOL    (WINAPI *PFN_FreeLibrary)(HMODULE);
typedef UINT    (WINAPI *PFN_SetErrorMode)(UINT);
typedef int     (WINAPI *PFN_GetSystemMetrics)(int);
typedef HDC     (WINAPI *PFN_GetDC)(HWND);
typedef int     (WINAPI *PFN_ReleaseDC)(HWND, HDC);
typedef COLORREF (WINAPI *PFN_GetPixel)(HDC, int, int);
typedef COLORREF (WINAPI *PFN_SetPixel)(HDC, int, int, COLORREF);
typedef BOOL    (WINAPI *PFN_SetStretchBltMode)(HDC, int);
typedef HBRUSH  (WINAPI *PFN_GetClassLongA)(HWND, int);
typedef LRESULT (WINAPI *PFN_DefWindowProcA)(HWND, UINT, WPARAM, LPARAM);
typedef HICON   (WINAPI *PFN_SetCursor)(HICON);
typedef BOOL    (WINAPI *PFN_GetCursorPos)(LPPOINT);
typedef BOOL    (WINAPI *PFN_ScreenToClient)(HWND, LPPOINT);
typedef BOOL    (WINAPI *PFN_ClientToScreen)(HWND, LPPOINT);
typedef BOOL    (WINAPI *PFN_GetClientRect)(HWND, LPRECT);
typedef BOOL    (WINAPI *PFN_GetWindowRect)(HWND, LPRECT);
typedef BOOL    (WINAPI *PFN_PeekMessageA)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL    (WINAPI *PFN_DestroyWindow)(HWND);
typedef BOOL    (WINAPI *PFN_UnregisterClassA)(const char*, HINSTANCE);
typedef ATOM    (WINAPI *PFN_RegisterClassA)(const WNDCLASSA*);
typedef BOOL    (WINAPI *PFN_IsWindowVisible)(HWND);
typedef int     (WINAPI *PFN_ShowCursor)(BOOL);
typedef int     (WINAPI *PFN_GetDeviceCaps)(HDC, int);
typedef HDC     (WINAPI *PFN_CreateCompatibleDC)(HDC);
typedef BOOL    (WINAPI *PFN_DeleteDC)(HDC);
typedef HBITMAP (WINAPI *PFN_CreateDIBSection)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD);
typedef HGDIOBJ (WINAPI *PFN_SelectObject)(HDC, HGDIOBJ);
typedef BOOL    (WINAPI *PFN_DeleteObject)(HGDIOBJ);
typedef int     (WINAPI *PFN_GetDIBits)(HDC, HBITMAP, UINT, UINT, void*, BITMAPINFO*, UINT);
typedef BOOL    (WINAPI *PFN_StretchBlt)(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
typedef HBITMAP (WINAPI *PFN_CreateCompatibleBitmap)(HDC, int, int);
typedef LONG    (WINAPI *PFN_ChangeDisplaySettingsA)(DEVMODEA*, DWORD);
typedef HWND    (WINAPI *PFN_GetActiveWindow)(void);
typedef DWORD   (WINAPI *PFN_GetWindowThreadProcessId)(HWND, LPDWORD);
typedef LONG    (WINAPI *PFN_GetWindowLongA)(HWND, int);
typedef HWND    (WINAPI *PFN_GetWindow)(HWND, UINT);
typedef HWND    (WINAPI *PFN_GetTopWindow)(HWND);

/* Forward decls for internal helpers. */
static void dd_update_caps(void);
static u32  dd_bit_selector(u32 a, u32 b);
static LRESULT __stdcall dd_wnd_proc(HWND, UINT, WPARAM, LPARAM);
static BINK_NOINLINE s32  dd_is_software_cursor(void* surface, void* hbrBackground);
static s32  dd_check_cursor(void* hwnd, s32 x, s32 y, s32 w, s32 h);
static s32  dd_restore_cursor(s32 count);
static void dd_set_resolution(s32 w, s32 h, s32 bpp);
static BINK_NOINLINE void dd_check_winpos(void* buff, s32* x, s32* y);
static BINK_NOINLINE s32  dd_set_offset(void* buff, s32 x, s32 y);
static BINK_NOINLINE void dd_update_overlay(void* buff, s32 mode);
static BINK_NOINLINE s32  dd_init_ddraw(void* hwnd, s32 excl);
static BINK_NOINLINE void dd_load_ddraw(void);
static void dd_release_ddraw(void);
static BINK_NOINLINE s32  dd_apply_saved_mode(void* hwnd, s32 excl);
static void dd_release_mode_ref(void);
static BINK_NOINLINE void* dd_create_overlay(u32 fourCC, s32 w, s32 h, s32 fillMode);
static BINK_NOINLINE void dd_fill_buffer(void* ptr, s32 mode, s32 pitch, s32 w, s32 h);
static BINK_NOINLINE void* dd_create_offscreen(u32 fourCC, s32 w, s32 h, s32 fillMode);
static BINK_NOINLINE s32  dd_build_rgb_masks(void* hdc, void* masksOut);
static s32 dd_surface_type(void* surface);

s32 __stdcall BinkDDSurfaceType(void* param) {
    s32 r;
    LOG_ORD(19);
    r = dd_surface_type(param);
    BINK_LOG("DDSurfaceType surf=%p -> %d\n", param, (int)r);
    BINK_FFLUSH();
    return r;
}

static s32 dd_surface_type(void* surface) {
    unsigned char ddpf[32];
    unsigned long bits, rmask, gmask, bmask, amask, fourcc;
    void** vtbl;
    HRESULT (__stdcall *pGetPixelFormat)(void*, void*);
    if (!surface) return -1;
    memset(ddpf, 0, sizeof(ddpf));
    *(unsigned long*)ddpf = sizeof(ddpf);
    vtbl = *(void***)surface;
    if (!vtbl || !vtbl[21]) return -1;   /* GetPixelFormat = vtbl[21]; orig would crash */
    pGetPixelFormat = (HRESULT (__stdcall*)(void*, void*))vtbl[21];
    pGetPixelFormat(surface, ddpf);
    fourcc = *(unsigned long*)(ddpf + 8);
    bits   = *(unsigned long*)(ddpf + 12);
    rmask  = *(unsigned long*)(ddpf + 16);
    gmask  = *(unsigned long*)(ddpf + 20);
    bmask  = *(unsigned long*)(ddpf + 24);
    amask  = *(unsigned long*)(ddpf + 28);
    if (fourcc == BINKFOURCC_UYVY) return BINKSURFACEUYVY;
    if (fourcc == BINKFOURCC_YV12) return BINKSURFACEYV12;
    if (fourcc == BINKFOURCC_YUY2) return BINKSURFACEYUY2;
    if (bits == 8)  return BINKSURFACEP8;
    if (bits == 24) return (rmask == 0xFF0000) ? BINKSURFACE24 : BINKSURFACE24R;
    if (bits == 32) {
        if (amask == 0) return (rmask == 0xFF0000) ? BINKSURFACE32 : BINKSURFACE32R;
        return (rmask == 0xFF0000) ? BINKSURFACE32A : BINKSURFACE32RA;
    }
    if (bits == 16) {
        if (rmask == 0xF800 && gmask == 0x7E0 && bmask == 0x1F) return BINKSURFACE565;
        if (amask == 0x8000 && rmask == 0x7C00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE5551;
        if (rmask == 0x7C00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE555;
        if (rmask == 0xFC00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE655;
        if (rmask == 0xFC00 && gmask == 0x3F0 && bmask == 0xF)  return BINKSURFACE664;
        if (amask == 0xF000 && rmask == 0xF00 && gmask == 0xF0 && bmask == 0xF) return BINKSURFACE4444;
    }
    return -1;
}

s32 __stdcall BinkDX8SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkDX9SurfaceType(void* param) { (void)param; return 0; }

/* ============================================================================
 * Internal DDRAW helpers — addresses/offsets mirror orig 1.0q exactly.
 * ========================================================================== */

/* 10006AC0 — load DDRAW.DLL + DirectDrawCreate. */
static BINK_NOINLINE void dd_load_ddraw(void) {
    UINT prevMode = SetErrorMode(SEM_FAILCRITICALERRORS);
    HMODULE hmod = LoadLibraryA(kDDrawDll);
    SetErrorMode(prevMode);
    g_ddrawModule = (u32)hmod;
    if ((u32)hmod >= 0x20) {
        g_directDrawCreate = (void*)GetProcAddress(hmod, kDDrawCreate);
        if (g_directDrawCreate) return;
        FreeLibrary(hmod);
    }
    g_ddrawModule = 1;   /* mark failure */
}

/* 10006B20 — release shared IDirectDraw + primary when last holder leaves. */
static void dd_release_ddraw(void) {
    g_ddRefCount--;
    if (g_ddRefCount != 0) return;
    if (g_primary) {
        ((void (__stdcall*)(void*))(*(void***)g_primary)[2])(g_primary); g_primary = NULL;
    }
    if (g_ddraw)   { ((void (__stdcall*)(void*))(*(void***)g_ddraw)[2])(g_ddraw);     g_ddraw = NULL; }
}

/* 100056E0 — query DDCAPS + primary pixel format into globals. */
static void dd_update_caps(void) {
    unsigned char caps[0x13C];
    unsigned char ddpf[32];
    void** vtbl;
    HDC hdc;
    u32 capsFlags;
    u32 bits;
    memset(caps, 0, sizeof(caps));
    *(u32*)caps = 0x13C;
    vtbl = *(void***)g_ddraw;
    ((void (__stdcall*)(void*, void*, void*))vtbl[11])(g_ddraw, caps, NULL);
    capsFlags = *(u32*)(caps + 0x10);
    if (capsFlags & 0x00800000) g_overlayMask |= 0xC0000000;
    if (capsFlags & 0x01000000) g_overlayMask |= 0x80000000;
    if (capsFlags & 0x00080000) g_overlayMask |= 0x30000000;
    if (capsFlags & 0x00100000) g_overlayMask |= 0x20000000;
    if (capsFlags & 0x02000000) g_overlayMask |= 0x0C000000;
    if (capsFlags & 0x04000000) g_overlayMask |= 0x08000000;
    if (capsFlags & 0x00200000) g_overlayMask |= 0x03000000;
    if (capsFlags & 0x00400000) g_overlayMask |= 0x02000000;
    if (capsFlags & 0x00004000) g_offscreenMask |= 0xC0000000;
    if (capsFlags & 0x00008000) g_offscreenMask |= 0x80000000;
    if (capsFlags & 0x00000400) g_offscreenMask |= 0x30000000;
    if (capsFlags & 0x00000800) g_offscreenMask |= 0x20000000;
    if (capsFlags & 0x00010000) g_offscreenMask |= 0x0C000000;
    if (capsFlags & 0x00020000) g_offscreenMask |= 0x08000000;
    if (capsFlags & 0x00001000) g_offscreenMask |= 0x03000000;
    if (capsFlags & 0x00002000) g_offscreenMask |= 0x02000000;
    memset(ddpf, 0, sizeof(ddpf));
    *(u32*)ddpf = sizeof(ddpf);
    vtbl = *(void***)g_primary;
    ((void (__stdcall*)(void*, void*))vtbl[21])(g_primary, ddpf);
    bits = *(u32*)(ddpf + 12);
    g_bytespp = (s32)(bits >> 3);
    g_screenW = GetSystemMetrics(SM_CXSCREEN);
    g_screenH = GetSystemMetrics(SM_CYSCREEN);
    hdc = GetDC(NULL);
    g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
    ReleaseDC(NULL, hdc);
    if (g_displayBits == 8) {
        g_keyColor = 0xFD;
    } else {
        u32 bMask = *(u32*)(ddpf + 0x18);   /* dwBBitMask */
        u32 rMask = *(u32*)(ddpf + 0x10);   /* dwRBitMask */
        g_keyColor = dd_bit_selector(1, bMask) + dd_bit_selector(1, rMask);
    }
}

/* 100058D0 — pack a's bits into positions of b's set bits: for the k-th
 * set bit of b (ascending), the result bit there becomes a's bit k.
 * dd_bit_selector(1, m) therefore yields m's lowest set bit. */
static u32 dd_bit_selector(u32 a, u32 b) {
    u32 result = 0;
    u32 src = 1;
    u32 dst = 1;
    s32 i = 32;
    while (i--) {
        if (b & src) {
            if (a & dst) result |= src;
            dst <<= 1;
        }
        src <<= 1;
    }
    return result;
}

/* 10005900 — WndProc for "MouseTypeWind" (unused scratch window). */
static LRESULT __stdcall dd_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    (void)hwnd; (void)wp; (void)lp;
    if (msg == WM_DESTROY) return 0;           /* eax=0 path */
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_SETCURSOR) return 1;         /* eax=1 path */
    return DefWindowProcA(hwnd, msg, (WPARAM)(wp & 0xFFFF), lp);
}

/* 10005980 — probe whether a GDI software cursor is being used. */
static BINK_NOINLINE s32 dd_is_software_cursor(void* surface, void* hbrBackground) {
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    void* lpSurface;
    s32 lPitch, bitCount;
    POINT pt1, pt2;                 /* raw cursor pos / screen-space copy */
    HWND hwnd;
    HDC hdc;
    COLORREF pixA, pixB;
    s32 hideCount, i, result;
    HINSTANCE hInst;
    HCURSOR oldCursor;
    WNDCLASSA wc;
    MSG msg;

    if (!surface) return 0;   /* documented deviation: orig crashes */
    if (GetSystemMetrics(SM_CMOUSEBUTTONS) == 0) return 0;

    memset(desc, 0, sizeof(desc));
    *(u32*)desc = sizeof(desc);
    *(u32*)(desc + 4) = DDSD_CAPS;
    *(u32*)(desc + 0x68) = DDSCAPS_OVERLAY;
    vtbl = *(void***)surface;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    while (hr == (HRESULT)DDERR_SURFACELOST) {
        hr = ((HRESULT (__stdcall*)(void*))vtbl[27])(surface);   /* Restore */
        if (hr < 0) return 0;
        hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    }
    if (hr < 0) return 0;
    lpSurface = *(void**)(desc + 0x24);
    lPitch    = *(s32*)(desc + 0x10);
    bitCount  = *(s32*)(desc + 0x54);
    ((void (__stdcall*)(void*, void*))vtbl[32])(surface, lpSurface);   /* Unlock */

    if (g_cursorCacheHbr == hbrBackground &&
        g_cursorCacheSurface == lpSurface &&
        g_cursorCacheBits == bitCount)
        return g_cursorCacheResult;

    hInst = GetModuleHandleA(NULL);
    memset(&wc, 0, sizeof(wc));
    wc.style = CS_PARENTDC;                 /* 0x200 */
    wc.lpfnWndProc = dd_wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = (HCURSOR)hbrBackground;    /* orig: class cursor = brush handle */
    wc.hbrBackground = NULL;                /* orig leaves bg NULL */
    wc.lpszClassName = kMouseClassA;
    RegisterClassA(&wc);
    pt1.x = 0;
    pt1.y = 0;
    GetCursorPos(&pt1);
    hwnd = CreateWindowExA(8, kMouseClassA, kMouseClassB, 0x90000000,
                           pt1.x - 16, pt1.y - 16, 32, 32,
                           NULL, NULL, hInst, NULL);
    PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE);
    pt2 = pt1;
    ScreenToClient(hwnd, &pt2);
    { Sleep(10); }

    hideCount = 0;
    do { hideCount++; } while (ShowCursor(FALSE) >= 0);
    hdc = GetDC(hwnd);
    pixA = GetPixel(hdc, pt2.x, pt2.y);
    ReleaseDC(hwnd, hdc);
    oldCursor = SetCursor((HCURSOR)hbrBackground);
    do { hideCount--; } while (ShowCursor(TRUE) < 0);
    SetCursor((HCURSOR)hbrBackground);

    /* re-lock (desc retained from first Lock) and poke a marker byte */
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) return 0;
    lpSurface = *(void**)(desc + 0x24);
    lPitch    = *(s32*)(desc + 0x10);
    bitCount  = *(s32*)(desc + 0x54);
    {
        u8* p = (u8*)lpSurface + (s32)pt1.y * lPitch + (s32)pt1.x * (bitCount / 8);
        *p = (u8)(pixA == 0 ? 0xFF : 0);       /* marker byte */
    }
    ((void (__stdcall*)(void*, void*))vtbl[32])(surface, lpSurface);   /* Unlock */

    do { hideCount++; } while (ShowCursor(FALSE) >= 0);
    hdc = GetDC(hwnd);
    pixB = GetPixel(hdc, pt2.x, pt2.y);
    if (pixA != pixB) {
        SetPixel(hdc, pt2.x, pt2.y, pixA);
        result = 0;
    } else {
        result = 1;
    }
    ReleaseDC(hwnd, hdc);

    DestroyWindow(hwnd);
    UnregisterClassA(kMouseClassA, hInst);

    /* restore ShowCursor balance */
    if (hideCount > 0) {
        while (hideCount > 0) { ShowCursor(TRUE); hideCount--; }
    } else if (hideCount < 0) {
        s32 n;
        hideCount++;
        n = 1 - hideCount;
        for (i = 0; i < n; i++) ShowCursor(FALSE);
    }
    SetCursor(oldCursor);

    g_cursorCacheBits     = bitCount;
    g_cursorCacheHbr      = hbrBackground;
    g_cursorCacheSurface  = lpSurface;
    g_cursorCacheResult   = result;
    return result;
}

/* 10005CB0 — check whether the cursor overlaps the given client-area rect.
 * Returns the ShowCursor hide-count (>=0 = cursor is over the rect). */
static s32 dd_check_cursor(void* hwnd, s32 x, s32 y, s32 w, s32 h) {
    POINT pt;
    s32 hideCount = 0;
    if (g_cxCursor == 0) {
        g_cxCursor = GetSystemMetrics(SM_CXCURSOR);
        g_cyCursor = GetSystemMetrics(SM_CYCURSOR);
    }
    pt.x = x;
    pt.y = y;
    if (hwnd) ClientToScreen(hwnd, &pt);
    {
        POINT cur;
        GetCursorPos(&cur);
        if (g_cxCursor + cur.x > pt.x && cur.x < pt.x + w &&
            g_cyCursor + cur.y > pt.y && cur.y < pt.y + h) {
            do { hideCount++; } while (ShowCursor(FALSE) >= 0);
        }
    }
    return hideCount;
}

/* 10005D60 — restore ShowCursor balance. count==0 → return -1 (eax=count-1);
 * else run ShowCursor(TRUE) count times and return the last result. */
static s32 dd_restore_cursor(s32 count) {
    s32 i, last;
    if (count == 0) return -1;
    last = 0;
    for (i = 0; i < count; i++) last = ShowCursor(TRUE);
    return last;
}

/* 10005D90 — store resolution globals. */
static void dd_set_resolution(s32 w, s32 h, s32 bpp) {
    g_resX = w; g_resY = h; g_resBpp = bpp;
}

/* 10005DB0 — clamp window position to screen / byte-align per bytespp. */
static BINK_NOINLINE void dd_check_winpos(void* buff, s32* x, s32* y) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    if (!b) return;
    if (x) {
        s32 border = b->borderX;
        s32 pos = *x + border;
        if (b->clamp) {
            s32 w = b->width;
            if (pos + w > g_screenW) pos = g_screenW - w;
            if (pos < 0) pos = 0;
        }
        if (g_bytespp == 4) pos = (pos + 1) & ~1;
        else if (g_bytespp == 3) pos = (pos + 7) & ~7;
        else pos = (pos + 3) & ~3;
        *x = pos - border;
    }
    if (y) {
        s32 border = b->borderY;
        s32 pos = *y + border;
        if (b->clamp) {
            s32 h = b->height;
            if (pos + h > g_screenH) pos = g_screenH - h;
            if (pos < 0) pos = 0;
        }
        *y = pos - border;
    }
}

/* 10005E60 — set screen offset; kicks UpdateOverlay for overlays. */
static BINK_NOINLINE s32 dd_set_offset(void* buff, s32 x, s32 y) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    POINT pt;
    if (!b) return 0;
    pt.x = 0;
    pt.y = 0;
    ClientToScreen((HWND)b->hwnd, &pt);
    b->screenX = pt.x + x;
    b->clientX = x;
    b->screenY = pt.y + y;
    b->clientY = y;
    b->scaleOpts |= 0x80000000;
    dd_update_overlay(b, 0);
    return 1;
}

/* 10005EE0 — show/hide/position an overlay via IDirectDrawSurface7::UpdateOverlay. */
static BINK_NOINLINE void dd_update_overlay(void* buff, s32 mode) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    void** vtbl;
    u32 flags;
    s32 srcLeft, srcTop, srcRight, srcBottom;
    s32 dstLeft, dstTop, dstRight, dstBottom;
    s32 rRight, rBottom;             /* scaled right/bottom totals */
    RECT srcRect, dstRect;
    unsigned char fx[0x38];
    if (!b || !b->isOverlay || !b->surface) return;

    /* source rect (visible part of the video inside the dest rect) */
    srcLeft  = b->screenX < 0 ? -b->screenX : 0;
    srcTop   = b->screenY < 0 ? -b->screenY : 0;
    rRight   = b->scaledW + b->screenX;
    rBottom  = b->scaledH + b->screenY;
    srcRight = b->width;
    if (rRight > g_screenW)  srcRight += g_screenW - rRight;
    srcBottom = b->height;
    if (rBottom > g_screenH) srcBottom += g_screenH - rBottom;

    /* dest rect on screen */
    dstLeft   = b->screenX > 0 ? b->screenX : 0;
    dstTop    = b->screenY > 0 ? b->screenY : 0;
    dstRight  = rRight  < g_screenW  ? rRight  : g_screenW;
    dstBottom = rBottom < g_screenH  ? rBottom : g_screenH;

    if (!IsWindowVisible((HWND)b->hwnd)) goto hide;
    if (srcRight < srcLeft || srcBottom < srcTop) goto hide;
    if (dstRight < dstLeft || dstBottom < dstTop) goto hide;

    if (mode == 1) b->overlayVisible = 0;
    else if (mode == 2) b->overlayVisible = 1;

    flags = 0x200 | 0x800;                       /* DDOVER_HIDE | DDOVER_SHOW */
    if (b->overlayVisible) flags |= 0x3E00;
    memset(fx, 0, sizeof(fx));
    *(u32*)fx = 0x38;                            /* dwSize */
    *(u32*)(fx + 0x20) = g_keyColor;
    *(u32*)(fx + 0x24) = g_keyColor;

    srcRect.left = srcLeft;  srcRect.top = srcTop;
    srcRect.right = srcRight; srcRect.bottom = srcBottom;
    dstRect.left = dstLeft;  dstRect.top = dstTop;
    dstRect.right = dstRight; dstRect.bottom = dstBottom;

    vtbl = *(void***)b->surface;
    ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
        b->surface, &srcRect, g_primary, &dstRect, flags, fx);
    return;

hide:
    vtbl = *(void***)b->surface;
    ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
        b->surface, NULL, g_primary, NULL, 0x200, NULL);
}

/* 10006D80 — release the mode reference (restore display mode when last). */
static void dd_release_mode_ref(void) {
    g_modeRefCount--;
    if (g_modeRefCount != 0) return;
    if (g_cdsFlag) {
        g_cdsFlag = 0;
        ChangeDisplaySettingsA(NULL, CDS_FULLSCREEN);
    }
}

/* 10006DB0 — create an overlay surface with the given fourCC. */
static BINK_NOINLINE void* dd_create_overlay(u32 fourCC, s32 w, s32 h, s32 fillMode) {
    unsigned char desc[0x6C];
    void* surf = NULL;
    void** vtbl;
    HRESULT hr;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = 0x1007;                 /* DDSD_CAPS|HEIGHT|WIDTH|PIXELFORMAT */
    *(u32*)(desc + 8)  = (u32)h;                /* dwHeight */
    *(u32*)(desc + 12) = (u32)w;                /* dwWidth */
    *(u32*)(desc + 0x48) = 0x20;                /* ddpf.dwSize */
    *(u32*)(desc + 0x4C) = 4;                   /* ddpf.dwFlags = DDPF_FOURCC */
    *(u32*)(desc + 0x50) = fourCC;              /* ddpf.dwFourCC */
    *(u32*)(desc + 0x68) = DDSCAPS_VIDEOMEMORY | DDSCAPS_OVERLAY;
    vtbl = *(void***)g_ddraw;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, &surf, NULL);
    if (hr < 0) return NULL;
    /* Lock to validate, fill via 6EA0, Unlock */
    vtbl = *(void***)surf;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surf, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) {
        ((void (__stdcall*)(void*))vtbl[2])(surf);
        return NULL;
    }
    {
        void* lpSurface = *(void**)(desc + 0x24);
        s32 pitch = *(s32*)(desc + 0x10);
        dd_fill_buffer(lpSurface, fillMode, pitch, w, h);
        ((void (__stdcall*)(void*, void*))vtbl[32])(surf, lpSurface);
    }
    return surf;
}

/* 10006EA0 — fill a locked buffer. mode (low 4 bits) selects the fill pattern. */
static BINK_NOINLINE void dd_fill_buffer(void* ptr, s32 mode, s32 pitch, s32 w, s32 h) {
    static const u8 modeTable[16] = {0,1,5,1,5,5,5,5,5,1,1,1,1,2,3,4};
    u8 kind;
    u8* p = (u8*)ptr;
    s32 row, i;
    kind = modeTable[(u32)mode & 0xF];
    switch (kind) {
    case 0: /* zero rows (w * bytespp) */
    case 1: /* zero rows (dup) */
        for (row = 0; row < h; row++) {
            memset(p, 0, (size_t)w * (size_t)g_bytespp);
            p += pitch;
        }
        break;
    case 2: /* 16bpp words 0x8000 */
        for (row = 0; row < h; row++) {
            u16* wp = (u16*)p;
            for (i = 0; i < w; i++) wp[i] = 0x8000;
            p += pitch;
        }
        break;
    case 3: /* 16bpp words 0x0080 */
        for (row = 0; row < h; row++) {
            u16* wp = (u16*)p;
            for (i = 0; i < w; i++) wp[i] = 0x0080;
            p += pitch;
        }
        break;
    case 4: /* YV12: luma rows of 0x10, then two half-size 0x80 chroma planes */
        for (row = 0; row < h; row++) {
            memset(p, 0x10, (size_t)w);
            p += pitch;
        }
        w >>= 1;
        h >>= 1;
        pitch >>= 1;
        for (row = 0; row < h; row++) {
            memset(p, 0x80, (size_t)w);
            p += pitch;
        }
        for (row = 0; row < h; row++) {
            memset(p, 0x80, (size_t)w);
            p += pitch;
        }
        break;
    case 5: /* no-op */
    default:
        break;
    }
}

/* 10007090 — create an off-screen surface. fourCC: 0=video RGB, 1=system RGB,
 * >0x10=fourCC code; fillMode selects the 6EA0 fill pattern. */
static BINK_NOINLINE void* dd_create_offscreen(u32 fourCC, s32 w, s32 h, s32 fillMode) {
    unsigned char desc[0x6C];
    void* surf = NULL;
    void** vtbl;
    HRESULT hr;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;   /* 7 */
    *(u32*)(desc + 8)  = (u32)h;
    *(u32*)(desc + 12) = (u32)w;
    if (fourCC == 1)
        *(u32*)(desc + 0x68) = DDSCAPS_SYSTEMMEMORY | DDSCAPS_OFFSCREENPLAIN;   /* 0x840 */
    else
        *(u32*)(desc + 0x68) = DDSCAPS_VIDEOMEMORY | DDSCAPS_OFFSCREENPLAIN;    /* 0x4040 */
    if (fourCC > 0x10) {
        *(u32*)(desc + 4) = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
        *(u32*)(desc + 0x48) = 0x20;            /* ddpf.dwSize */
        *(u32*)(desc + 0x4C) = 4;               /* ddpf.dwFlags = DDPF_FOURCC */
        *(u32*)(desc + 0x50) = fourCC;          /* ddpf.dwFourCC */
    }
    vtbl = *(void***)g_ddraw;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, &surf, NULL);
    if (hr < 0) return NULL;
    vtbl = *(void***)surf;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surf, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) {
        ((void (__stdcall*)(void*))vtbl[2])(surf);
        return NULL;
    }
    {
        void* lpSurface = *(void**)(desc + 0x24);
        s32 pitch = *(s32*)(desc + 0x10);
        dd_fill_buffer(lpSurface, fillMode, pitch, w, h);
        ((void (__stdcall*)(void*, void*))vtbl[32])(surf, lpSurface);
    }
    return surf;
}

/* 10007190 — build RGB masks from the current display; returns fill-mode
 * class: 1/3 for >16bpp (3=24bpp), 10=565, 9=555 (incl. probe failure). */
static BINK_NOINLINE s32 dd_build_rgb_masks(void* hdcArg, void* masksOut) {
    HDC hdc = (HDC)hdcArg;
    u32* m = (u32*)masksOut;
    if (g_bytespp > 2) {
        m[0] = 0x00FF0000;
        m[1] = 0x0000FF00;
        m[2] = 0x000000FF;
        return (g_bytespp == 3) ? 1 : 3;
    }
    /* 16bpp path: probe via GetDIBits to find 565 vs 555 */
    {
        HBITMAP hbmp;
        BITMAPINFO bi;
        s32 ok;
        hbmp = CreateCompatibleBitmap(hdc, 1, 1);
        if (!hbmp) {
            m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F;
            return 9;
        }
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        GetDIBits(hdc, hbmp, 0, 1, NULL, &bi, DIB_RGB_COLORS);
        GetDIBits(hdc, hbmp, 0, 1, NULL, &bi, DIB_RGB_COLORS);
        DeleteObject(hbmp);
        ok = 0;
        if (bi.bmiHeader.biCompression == BI_BITFIELDS) {
            u32 redMask = *(u32*)((u8*)&bi + sizeof(BITMAPINFOHEADER));
            if (redMask == 0xF800) ok = 1;
        }
        if (ok) {
            m[0] = 0xF800; m[1] = 0x07E0; m[2] = 0x001F;
            return 10;
        }
        m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F;
        return 9;
    }
}

/* 100068D0 — create IDirectDraw + primary surface. Callers branch on
 * g_ddraw, not on the return. Failure paths Release g_ddraw WITHOUT
 * nulling it (orig dangling-pointer behaviour, mirrored on purpose). */
static BINK_NOINLINE s32 dd_init_ddraw(void* hwnd, s32 excl) {
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    if (g_ddRefCount != 0) {
        s32 old = g_ddRefCount;
        g_ddRefCount = old + 1;
        return old;
    }
    if (g_ddrawModule == 0) dd_load_ddraw();
    if (g_ddrawModule < 0x20) return (s32)g_ddrawModule;
    hr = ((PFN_DirectDrawCreate)g_directDrawCreate)(NULL, &g_ddraw, NULL);
    if (hr != 0) return (s32)hr;

    /* if excl and resolution not fully set, clear excl */
    if (excl) {
        if (g_resX == 0 || g_resY == 0 || g_resBpp == 0) excl = 0;
    }
    vtbl = *(void***)g_ddraw;
    hr = ((HRESULT (__stdcall*)(void*, void*, s32))vtbl[20])(g_ddraw, hwnd, excl ? 17 : 8);
    if (hr != 0) {
        u32 r = ((u32 (__stdcall*)(void*))vtbl[2])(g_ddraw);   /* dangling on purpose */
        return (s32)r;
    }
    if (excl) {
        /* bpp negotiation: g_resBpp doubles as family code 1/2/3 */
        s32 family = g_resBpp;
        s32 bpp = g_resBpp;
        for (;;) {
            if (family == 1) {
                if (bpp == 16) bpp = 32;
                else if (bpp == 32) bpp = 24;
                else bpp = 16;
            } else if (family == 2) {
                if (bpp == 32) bpp = 24;
                else if (bpp == 24) bpp = 16;
                else bpp = 32;
            } else if (family == 3) {
                if (bpp == 32) bpp = 24;
                else bpp = 32;
            } else {
                family = 0;
            }
            g_resBpp = bpp;
            hr = ((HRESULT (__stdcall*)(void*, s32, s32, s32))vtbl[21])(g_ddraw, g_resX, g_resY, bpp);
            if (hr == 0) {
                HDC hdc = GetDC(hwnd);
                g_displayBits = (u32)(GetDeviceCaps(hdc, 14) * GetDeviceCaps(hdc, 12));
                ReleaseDC(hwnd, hdc);
                if (g_displayBits == g_resBpp) break;
                if (family == 0) break;
            } else {
                if (family == 0) break;
            }
        }
    }
    /* 6A43: clear resolution globals, create primary surface */
    g_resX = 0; g_resY = 0; g_resBpp = 0;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = DDSD_CAPS;
    *(u32*)(desc + 0x68) = DDSCAPS_PRIMARYSURFACE;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, &g_primary, NULL);
    if (hr != 0) {
        u32 r = ((u32 (__stdcall*)(void*))vtbl[2])(g_ddraw);   /* dangling on purpose */
        return (s32)r;
    }
    dd_update_caps();
    g_ddRefCount++;
    return 1;
}

/* 10006B50 — apply a saved display mode (from BinkBufferSetResolution).
 * callee-cleaned (caller add esp,8). g_resBpp doubles as family code 1/2/3
 * for exclusive-mode bpp rotation (same tables as 68D0). */
static BINK_NOINLINE s32 dd_apply_saved_mode(void* hwnd, s32 excl) {
    DEVMODEA dm;
    HDC hdc;
    s32 family, bpp;
    LONG cr;
    if (g_ddRefCount != 0) return 0;
    if (excl && g_resX != 0 && g_resY != 0 && g_resBpp != 0) {
        family = g_resBpp;
        bpp = g_resBpp;
        for (;;) {
            if (family == 1) {
                if (bpp == 16) bpp = 32;
                else if (bpp == 32) bpp = 24;
                else bpp = 16;
            } else if (family == 2) {
                if (bpp == 32) bpp = 24;
                else if (bpp == 24) bpp = 16;
                else bpp = 32;
            } else if (family == 3) {
                if (bpp == 32) bpp = 24;
                else bpp = 32;
            } else {
                family = 0;
            }
            g_resBpp = bpp;
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = 0x94;
            dm.dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT;   /* 0x1C0000 */
            dm.dmPelsWidth  = (DWORD)g_resX;
            dm.dmPelsHeight = (DWORD)g_resY;
            dm.dmBitsPerPel = (DWORD)bpp;
            cr = ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN);
            if (cr == DISP_CHANGE_SUCCESSFUL) {
                g_cdsFlag = 1;
                hdc = GetDC(hwnd);
                g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
                ReleaseDC(hwnd, hdc);
                if (g_displayBits == (u32)g_resBpp) break;
                ChangeDisplaySettingsA(NULL, CDS_FULLSCREEN);   /* 6CAF path restores first */
                if (family != 0) continue;
            } else {
                if (family != 0) continue;
            }
            /* family==0 fall-through (8244): retry w/h only */
            dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;          /* 0x180000 */
            cr = ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN);
            if (cr == DISP_CHANGE_SUCCESSFUL) g_cdsFlag = 1;
            break;
        }
        /* 6CFE: clear saved resolution */
        g_resX = 0; g_resY = 0; g_resBpp = 0;
    }
    /* 6D0F: refresh screen metrics + display bits */
    g_screenW = GetSystemMetrics(SM_CXSCREEN);
    g_screenH = GetSystemMetrics(SM_CYSCREEN);
    hdc = GetDC(hwnd);
    g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
    ReleaseDC(hwnd, hdc);
    g_bytespp = (s32)((g_displayBits + 7) >> 3);
    g_modeRefCount++;
    return 1;
}

s32 __stdcall BinkBufferSetHWND(void* param, void* window) {
    LOG_ORD(10);
    (void)param;
    (void)window;
    return 0;
}

s32 __stdcall BinkBufferSetResolution(s32 x, s32 y, s32 bpp) {
    LOG_ORD(12);
    dd_set_resolution(x, y, bpp);
    return x;
}

void __stdcall BinkBufferCheckWinPos(void* param, s32* x, s32* y) {
    LOG_ORD(2);
    dd_check_winpos(param, x, y);
}

s32 __stdcall BinkBufferSetOffset(void* param, s32 x, s32 y) {
    LOG_ORD(11);
    return dd_set_offset(param, x, y);
}

s32 __stdcall BinkBufferSetDirectDraw(void* param, void* dd) {
    LOG_ORD(9);
    if (!param || !dd) {
        g_ddraw = 0;
        g_primary = 0;
        g_ddRefCount = 0;
        return 1;
    }
    g_ddraw = param;
    g_primary = dd;
    g_ddRefCount = 0x08000000;
    dd_update_caps();
    return 1;
}

s32 __stdcall BinkBufferGetError(void) {
    LOG_ORD(6);
    return (s32)(size_t)g_errorBuffer;
}

s32 __stdcall BinkIsSoftwareCursor(void* surface, void* hbrBackground) {
    LOG_ORD(31);
    return dd_is_software_cursor(surface, hbrBackground);
}

s32 __stdcall BinkCheckCursor(void* buff, s32 x, s32 y, s32 w, s32 h) {
    LOG_ORD(15);
    return dd_check_cursor(buff, x, y, w, h);
}

s32 __stdcall BinkRestoreCursor(s32 count) {
    s32 n;
    s32 r;
    LOG_ORD(40);
    if (count == 0) {
        return -1;
    }
    n = count;
    r = 0;
    while (n != 0) {
        r = ShowCursor(TRUE);
        --n;
    }
    return r;
}

s32 __stdcall BinkBufferGetDescription(void* param) {
    BINKBUFFER* b;
    s32 idx;
    LOG_ORD(5);
    if (!param) {
        return 0;
    }
    b = (BINKBUFFER*)param;
    idx = b->mode - 1;
    if (idx >= 0 && idx <= 9) {
        switch (idx) {
        case 0:
            strcpy(g_descBuffer, kDescPrimary);
            break;
        case 1:
            strcpy(g_descBuffer, kDescDIB);
            break;
        case 2:
            strcpy(g_descBuffer, kDescOvlYV12);
            break;
        case 3:
            strcpy(g_descBuffer, kDescOvlYUY2);
            break;
        case 4:
            strcpy(g_descBuffer, kDescOvlUYVY);
            break;
        case 5:
            strcpy(g_descBuffer, kDescOffYV12);
            break;
        case 6:
            strcpy(g_descBuffer, kDescOffYUY2);
            break;
        case 7:
            strcpy(g_descBuffer, kDescOffUYVY);
            break;
        case 8:
            strcpy(g_descBuffer, kDescVideoRGB);
            break;
        case 9:
            strcpy(g_descBuffer, kDescSysRGB);
            break;
        default:
            break;
        }
    }
    return (s32)(size_t)g_descBuffer;
}

s32 __stdcall BinkBufferSetScale(void* param, s32 w, s32 h) {
    BINKBUFFER* b;
    s32 ret;
    s32 rw;
    s32 rh;
    u32 flags;
    u32 sb;
    LOG_ORD(13);
    b = (BINKBUFFER*)param;
    ret = 1;
    if (!b) {
        return 0;
    }
    rw = w ? w : g_screenW;
    rh = h ? h : g_screenH;
    if (rw == b->width) {
        flags = 0;
    } else if ((rw % b->width) == 0) {
        flags = 0x80000000u;
    } else if ((b->width % rw) == 0) {
        flags = 0x20000000u;
    } else if ((u32)rw > (u32)b->width) {
        flags = 0x40000000u;
    } else {
        flags = 0x10000000u;
    }
    sb = b->scaleBits;
    if ((sb & flags) == flags) {
        b->scaledW = rw;
    } else {
        ret = 0;
    }
    if (rh == b->height) {
        flags = 0;
    } else if ((rw % b->height) == 0) {
        flags = 0x08000000u;
    } else if ((b->height % rh) == 0) {
        flags = 0x02000000u;
    } else if ((u32)rh > (u32)b->height) {
        flags = 0x04000000u;
    } else {
        flags = 0x01000000u;
    }
    if ((sb & flags) == flags) {
        b->scaledH = rh;
    } else {
        ret = 0;
    }
    b->winWidth = b->borderR + b->scaledW;
    b->winHeight = b->borderB + b->scaledH;
    return ret;
}

s32 __stdcall BinkBufferClear(void* param, s32 color) {
    BINKBUFFER* b;
    LOG_ORD(3);
    b = (BINKBUFFER*)param;
    (void)color;
    if (!BinkBufferLock(param)) {
        return 0;
    }
    dd_fill_buffer(b->lockPtr, (s32)b->scaleOpts, b->lockPitch, b->width, b->height);
    BinkBufferUnlock(param);
    return 1;
}

s32 __stdcall BinkBufferClose(void* param) {
    BINKBUFFER* b;
    void** vtbl;
    LOG_ORD(4);
    b = (BINKBUFFER*)param;
    if (!b || !b->width) {
        return 0;
    }
    if (b->isOverlay) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
            b->surface, NULL, g_primary, NULL, 0x200, NULL);
        ((void (__stdcall*)(void*))vtbl[2])(b->surface);
    } else if (b->isBackbuffer) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*))vtbl[2])(b->surface);
    }
    if (b->memDC) {
        SelectObject((HDC)b->memDC, (HGDIOBJ)b->oldBitmap);
        DeleteObject((HBITMAP)b->hbitmap);
        DeleteDC((HDC)b->memDC);
        bink_free(b->bmi);
    }
    if (b->ddrawAcquired) {
        dd_release_ddraw();
    }
    if (b->modeRefFlag) {
        dd_release_mode_ref();
    }
    memset(b, 0, 0xA4);
    bink_free(b);
    return 1;
}

s32 __stdcall BinkBufferLock(void* param) {
    BINKBUFFER* b;
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    void* lpSurface;
    s32 lPitch;
    LOG_ORD(7);
    b = (BINKBUFFER*)param;
    if (!b) {
        return 0;
    }
    if (b->surface) {
        memset(desc, 0, sizeof(desc));
        *(u32*)desc = 0x6C;
        vtbl = *(void***)b->surface;
        if (b->swcursor) {
            b->hideCount = dd_check_cursor(0, b->screenX, b->screenY, b->width, b->height);
        }
        hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(
            b->surface, NULL, desc, DDLOCK_WAIT, NULL);
        while (hr != 0) {
            b->scaleOpts |= 0x80000000u;
            hr = ((HRESULT (__stdcall*)(void*))vtbl[27])(b->surface);
            if (hr != 0) {
                if (b->swcursor) {
                    dd_restore_cursor(b->hideCount);
                }
                return 0;
            }
            hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(
                b->surface, NULL, desc, DDLOCK_WAIT, NULL);
        }
        lpSurface = *(void**)(desc + 0x24);
        lPitch = *(s32*)(desc + 0x10);
        b->rawSurface = lpSurface;
        if (b->isOverlay || b->isBackbuffer) {
            b->lockPtr = (u8*)lpSurface;
        } else {
            b->lockPtr = (u8*)lpSurface + b->screenY * lPitch + b->screenX * g_bytespp;
        }
        b->lockPitch = lPitch;
        return 1;
    }
    if (b->hbitmap) {
        b->lockPtr = b->pvBits;
        b->lockPitch = b->dibPitch;
    }
    return 1;
}

s32 __stdcall BinkBufferUnlock(void* param) {
    BINKBUFFER* b;
    void** vtbl;
    LOG_ORD(14);
    b = (BINKBUFFER*)param;
    if (!b) {
        return 0;
    }
    if (b->surface) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*, void*))vtbl[32])(b->surface, b->rawSurface);
        if (b->swcursor) {
            dd_restore_cursor(b->hideCount);
        }
        b->lockPtr = 0;
        b->lockPitch = 0;
        dd_update_overlay(b, 2);
    } else if (b->hbitmap) {
        b->lockPtr = 0;
        b->lockPitch = 0;
    }
    b->scaleOpts &= 0x7FFFFFFFu;
    return 1;
}

void __stdcall BinkBufferBlit(void* param, void* rect, s32 count) {
    BINKBUFFER* b;
    unsigned char fx[0x64];
    void** vtbl;
    void* rects;
    s32 dest[4];
    s32 src[4];
    s32* r;
    s32 i;
    HDC hdc;
    LOG_ORD(1);
    b = (BINKBUFFER*)param;
    rects = rect;
    if (!b || count == 0) {
        return;
    }
    *(u32*)fx = 0x64;
    *(u32*)(fx + 0x50) = g_keyColor;
    if (!rects) {
        count = 0;
    }
    if (b->isOverlay) {
        vtbl = *(void***)g_primary;
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, b->clipper);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->screenX;
                dest[1] = b->screenY;
                dest[2] = b->screenX + b->scaledW;
                dest[3] = b->screenY + b->scaledH;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->screenX + r[0];
                dest[1] = b->screenY + r[1];
                dest[2] = dest[0] + r[2];
                dest[3] = dest[1] + r[3];
            }
            ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[5])(
                g_primary, dest, NULL, dest, 0x1000400u, fx);
            ++i;
        } while ((u32)i < (u32)count);
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, NULL);
    } else if (b->isBackbuffer) {
        vtbl = *(void***)g_primary;
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, b->clipper);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->screenX;
                dest[1] = b->screenY;
                dest[2] = b->screenX + b->scaledW;
                dest[3] = b->screenY + b->scaledH;
                src[0] = 0;
                src[1] = 0;
                src[2] = b->width;
                src[3] = b->height;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->screenX + r[0] * b->scaledW / b->width;
                dest[1] = b->screenY + r[1] * b->scaledH / b->height;
                dest[2] = dest[0] + r[2] * b->scaledW / b->width;
                dest[3] = dest[1] + r[3] * b->scaledH / b->height;
                src[0] = r[0];
                src[1] = r[1];
                src[2] = r[0] + r[2];
                src[3] = r[1] + r[3];
            }
            ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[5])(
                g_primary, dest, b->surface, src, 0x1000000u, NULL);
            ++i;
        } while ((u32)i < (u32)count);
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, NULL);
    } else {
        if (!b->hbitmap) {
            return;
        }
        hdc = GetDC((HWND)b->hwnd);
        SetStretchBltMode(hdc, 3);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->clientX;
                dest[1] = b->clientY;
                dest[2] = b->scaledW;
                dest[3] = b->scaledH;
                src[0] = 0;
                src[1] = 0;
                src[2] = b->width;
                src[3] = b->height;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->clientX + r[0] * b->scaledW / b->width;
                dest[1] = b->clientY + r[1] * b->scaledH / b->height;
                dest[2] = r[2] * b->scaledW / b->width;
                dest[3] = r[3] * b->scaledH / b->height;
                src[0] = r[0];
                src[1] = r[1];
                src[2] = r[2];
                src[3] = r[3];
            }
            StretchBlt(hdc, dest[0], dest[1], dest[2], dest[3],
                       (HDC)b->memDC, src[0], src[1], src[2], src[3], 0x00CC0020u);
            ++i;
        } while ((u32)i < (u32)count);
        ReleaseDC((HWND)b->hwnd, hdc);
    }
}

s32 __stdcall BinkBufferOpen(void* window, s32 w, s32 h, s32 flags) {
    BINKBUFFER* b;
    s32 mode;
    u32 reqCaps;
    s32 chain;
    s32 stage;
    s32 retryIdx;
    u32 scaleOpts;
    void* surface;
    void* clipper;
    void* memDC;
    void* bmi;
    void* screenHdc;
    void* hbitmap;
    u8* pvBits;
    void* oldBitmap;
    s32 ddrawAcquired;
    s32 modeRefFlag;
    s32 isOverlay;
    s32 isBackbuffer;
    s32 swcursor;
    s32 clamp;
    u32 scaleBitsSrc;
    s32 dibPitch;
    s32 biWidth;
    u32 fourcc;
    s32 fillMode;
    u32 reqBits;
    void* masks;
    s32 rect[4];
    LOG_ORD(8);
    b = 0;
    mode = flags & BINKBUFFER_MODEMASK;
    stage = mode;
    reqCaps = (u32)flags & BINKBUFFER_REQMASK;
    chain = 0;
    retryIdx = 0;
    scaleOpts = 0;
    surface = 0;
    clipper = 0;
    memDC = 0;
    bmi = 0;
    screenHdc = 0;
    hbitmap = 0;
    pvBits = 0;
    oldBitmap = 0;
    ddrawAcquired = 0;
    modeRefFlag = 0;
    isOverlay = 0;
    isBackbuffer = 0;
    swcursor = 0;
    clamp = 0;
    scaleBitsSrc = 0;
    dibPitch = flags;
    biWidth = 0;
    if (w == 0) goto ret0;
    if (h == 0) goto ret0;
    if (mode == BINKMODE_DIB) {
        if (dd_apply_saved_mode(window, (s32)(((u32)flags >> 23) & 1)) != 0) {
            modeRefFlag = 1;
            chain = 0;
            goto after_init;
        }
        ddrawAcquired = 1;
        dd_init_ddraw(window, (s32)(((u32)flags >> 23) & 1));
        chain = 0;
        goto after_init;
    }
    ddrawAcquired = 1;
    dd_init_ddraw(window, (s32)(((u32)flags >> 23) & 1));
    if (!g_ddraw) {
        if (mode != 0) goto err_ddraw;
        chain = 0;
        goto after_init;
    }
    if (mode == 0) {
        chain = 1;
        goto dispatch;
    }
    chain = mode;
    goto dispatch;

dib_entry:
    chain = 0;
after_init:
    if (modeRefFlag) goto check_bytespp;
    if (g_ddraw && g_bytespp) goto check_bytespp;
    if (dd_apply_saved_mode(window, (s32)(((u32)flags >> 23) & 1)) != 0) {
        modeRefFlag = 1;
    }
check_bytespp:
    if (g_bytespp < 2) goto bytespp_lt2;
    screenHdc = GetDC((HWND)window);
    memDC = CreateCompatibleDC((HDC)screenHdc);
    ReleaseDC((HWND)window, (HDC)screenHdc);
    if (!memDC) goto dib_fail;
    bmi = bink_malloc(0x428);
    if (!bmi) goto dib_fail;
    memset(bmi, 0, 0x428);
    biWidth = (s32)(((((u32)g_bytespp * (u32)w) + 31u) & 0xFFFFFFE0u) / (u32)g_bytespp);
    ((u32*)bmi)[0] = 0x28;
    ((u32*)bmi)[1] = (u32)biWidth;
    ((u32*)bmi)[2] = 0u - (u32)h;
    ((u16*)bmi)[6] = 1;
    ((u16*)bmi)[7] = (u16)(g_bytespp * 8);
    ((u32*)bmi)[4] = (g_bytespp == 3) ? 0u : 3u;
    masks = (u8*)bmi + 0x28;
    scaleOpts = (u32)dd_build_rgb_masks(screenHdc, masks);
    hbitmap = CreateDIBSection((HDC)memDC, (BITMAPINFO*)bmi, 0, (void**)&pvBits, NULL, 0);
    if (!hbitmap) {
        DeleteDC((HDC)memDC);
        bink_free(bmi);
        goto dib_fail;
    }
    oldBitmap = SelectObject((HDC)memDC, (HBITMAP)hbitmap);
    dibPitch = (s32)(((u32)g_bytespp * (u32)biWidth + 3u) & 0xFFFFFFFCu);
    reqBits = reqCaps ? 0x08000000u : 0;
    scaleOpts |= reqBits;
    stage = 2;
    scaleBitsSrc = 0xFF000000u;
    goto fill;

dib_fail:
    chain = 0;
bytespp_lt2:
    if (stage != 0) goto err_dib;
    chain = 3;
dispatch:
    retryIdx = chain - 1;
do_dispatch:
    if ((u32)retryIdx > 9) goto after_disp;
    switch (retryIdx) {
    case 0:
        if (reqCaps != 0) break;
        scaleOpts = (u32)dd_surface_type(g_primary);
        if (scaleOpts == 0) break;
        if (scaleOpts == 0xFFFFFFFFu) goto err_mode;
        scaleOpts |= 0x04000000u;
        stage = chain;
        clamp = 1;
        surface = g_primary;
        swcursor = dd_is_software_cursor(surface, (void*)(size_t)GetClassLongA((HWND)window, -12));
        break;
    case 2:
    case 3:
    case 4:
        if ((g_overlayMask & reqCaps) != reqCaps) break;
        if (retryIdx == 2) {
            fourcc = 0x32315659u;
            fillMode = 0x0F;
        } else if (retryIdx == 3) {
            fourcc = 0x32595559u;
            fillMode = 0x0D;
        } else {
            fourcc = 0x59565955u;
            fillMode = 0x0E;
        }
        surface = dd_create_overlay(fourcc, w, h, fillMode);
        if (!surface) break;
        isOverlay = 1;
        scaleOpts = (u32)dd_surface_type(surface) | 0x04000000u;
        stage = chain;
        scaleBitsSrc = g_overlayMask;
        break;
    case 5:
    case 6:
    case 7:
        if ((g_offscreenMask & reqCaps) != reqCaps) break;
        if (retryIdx == 5) {
            fourcc = 0x32315659u;
            fillMode = 0x0F;
        } else if (retryIdx == 6) {
            fourcc = 0x32595559u;
            fillMode = 0x0D;
        } else {
            fourcc = 0x59565955u;
            fillMode = 0x0E;
        }
        surface = dd_create_offscreen(fourcc, w, h, fillMode);
        if (!surface) break;
        reqBits = reqCaps ? 0x08000000u : 0;
        scaleOpts = (u32)dd_surface_type(surface) | reqBits;
        stage = chain;
        scaleBitsSrc = g_offscreenMask;
        isBackbuffer = 1;
        break;
    case 8:
    case 9:
        if ((g_offscreenMask & reqCaps) != reqCaps) break;
        fourcc = (retryIdx == 8) ? 0u : 1u;
        fillMode = 0;
        surface = dd_create_offscreen(fourcc, w, h, fillMode);
        if (!surface) break;
        scaleOpts = (u32)dd_surface_type(surface);
        if (scaleOpts == 0) {
            ((void (__stdcall*)(void*))(*(void***)surface)[2])(surface);
            surface = 0;
            break;
        }
        if (scaleOpts == 0xFFFFFFFFu) {
            ((void (__stdcall*)(void*))(*(void***)surface)[2])(surface);
            surface = 0;
            goto err_mode;
        }
        reqBits = reqCaps ? 0x08000000u : 0;
        scaleOpts |= reqBits;
        stage = chain;
        scaleBitsSrc = g_offscreenMask;
        isBackbuffer = 1;
        break;
    default:
        break;
    }
    goto after_disp;

err_mode:
    strcpy(g_errorBuffer, kModeNotSupported);
after_disp:
    if (stage != 0) goto try_clips;
    ++chain;
    ++retryIdx;
    g_errorBuffer[0] = 0;
    if (retryIdx == 1) goto dib_entry;
    if (retryIdx > 9) goto pick_error;
    goto do_dispatch;

try_clips:
    if (surface) goto make_clipper;
    if (g_errorBuffer[0] != 0) goto release_and_fail;
    goto pick_error;

make_clipper:
    ((HRESULT (__stdcall*)(void*, u32, void**, void*))(*(void***)g_ddraw)[4])(
        g_ddraw, 0, &clipper, 0);
    goto fill;

pick_error:
    if (g_displayBits == 0) {
        strcpy(g_errorBuffer, kNoBlitStyle);
    } else if ((s32)g_displayBits <= 8) {
        strcpy(g_errorBuffer, k256Color);
    } else {
        strcpy(g_errorBuffer, kNoBlitStyle);
    }
    goto release_and_fail;

err_dib:
    if (g_bytespp < 2) {
        strcpy(g_errorBuffer, k256Color);
    } else {
        strcpy(g_errorBuffer, kNoDIBSection);
    }
release_and_fail:
    if (ddrawAcquired) dd_release_ddraw();
    if (modeRefFlag) dd_release_mode_ref();
    goto ret0;

err_ddraw:
    strcpy(g_errorBuffer, kNoDirectDraw);
    dd_release_ddraw();
    goto ret0;

fill:
    b = (BINKBUFFER*)bink_malloc(0xA4);
    memset(b, 0, 0xA4);
    b->width = w;
    b->height = h;
    b->scaleBits = scaleBitsSrc;
    b->scaleOpts = scaleOpts;
    b->surface = surface;
    b->clipper = clipper;
    b->swcursor = swcursor;
    b->isOverlay = isOverlay;
    b->isBackbuffer = isBackbuffer;
    b->mode = stage;
    b->clamp = clamp;
    b->screenW = g_screenW;
    b->screenH = g_screenH;
    b->displayBits = g_displayBits;
    b->hbitmap = hbitmap;
    b->dibPitch = dibPitch;
    b->bmi = bmi;
    b->memDC = memDC;
    b->hwnd = window;
    b->pvBits = pvBits;
    b->oldBitmap = oldBitmap;
    b->ddrawAcquired = ddrawAcquired;
    b->modeRefFlag = modeRefFlag;
    GetWindowRect((HWND)window, (RECT*)rect);
    b->winWidth = rect[2] - rect[0];
    b->winHeight = rect[3] - rect[1];
    b->borderX = rect[0];
    b->borderY = rect[1];
    rect[0] = 0;
    rect[1] = 0;
    ClientToScreen((HWND)window, (LPPOINT)rect);
    b->borderX = rect[0] - b->borderX;
    b->borderY = rect[1] - b->borderY;
    GetClientRect((HWND)window, (RECT*)rect);
    b->borderR = b->winWidth - rect[2];
    b->borderB = b->winHeight - rect[3];
    b->winWidth = b->borderR + w;
    b->winHeight = b->borderB + h;
    dd_set_offset(b, 0, 0);
    BinkBufferSetScale(b, w, h);
    if (b->clipper) {
        ((void (__stdcall*)(void*, s32, void*))(*(void***)b->clipper)[8])(
            b->clipper, 0, window);
    }
    return (s32)(size_t)b;

ret0:
    return 0;
}

s32 __stdcall BinkStartAsyncThread(HBINK bink, s32 thread) { (void)bink; (void)thread; return 0; }
void __stdcall BinkDoFrameAsync(HBINK bink, void* callback, void* user) { (void)bink; (void)callback; (void)user; }
s32 __stdcall BinkDoFrameAsyncWait(HBINK bink, s32 wait) { (void)bink; (void)wait; return 0; }
void __stdcall BinkRequestStopAsyncThread(HBINK bink) { (void)bink; }
s32 __stdcall BinkWaitStopAsyncThread(HBINK bink) { (void)bink; return 0; }
s32 __stdcall BinkDoFrameAsyncMulti(HBINK* binks, s32 count, void* callback, void* user) { (void)binks; (void)count; (void)callback; (void)user; return 0; }

void __stdcall BinkSetMixBins(HBINK bink, s32 track, s32* bins, s32 numBins) { (void)bink; (void)track; (void)bins; (void)numBins; }
void __stdcall BinkSetMixBinVolumes(HBINK bink, s32 track, s32* bins, s32* volumes, s32 numBins) { (void)bink; (void)track; (void)bins; (void)volumes; (void)numBins; }

void __stdcall ExpandBink(u8* data, u32 size, u32* offsets, s32 numFrames,
    u32 largestFrame, u32* frameSizes, u32* compressedSizes,
    u32 totalCompressed, u32 numAudioTracks, u32* trackSizes,
    u32 flags, void* unused1, void* unused2, void* unused3) {
    (void)data; (void)size; (void)offsets; (void)numFrames;
    (void)largestFrame; (void)frameSizes; (void)compressedSizes;
    (void)totalCompressed; (void)numAudioTracks; (void)trackSizes;
    (void)flags; (void)unused1; (void)unused2; (void)unused3;
}

void __stdcall ExpandBundleSizes(u8* data, u32* sizes) { (void)data; (void)sizes; }
void __stdcall RADSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
    }
// ============================================================================
// Timer — high-precision using QueryPerformanceCounter (matches original)
// ============================================================================

static LARGE_INTEGER g_perfFrequency = {0};
static LARGE_INTEGER g_perfStart = {0};
static int g_perfInitialized = 0;

s32 __stdcall RADTimerRead(void) {
    if (!g_perfInitialized) {
        g_perfInitialized = 1;
        if (!QueryPerformanceFrequency(&g_perfFrequency)) {
            g_perfFrequency.QuadPart = 0;
        } else {
            QueryPerformanceCounter(&g_perfStart);
        }
    }
    if (g_perfFrequency.QuadPart) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (s32)((1000ULL * (now.QuadPart - g_perfStart.QuadPart)) / g_perfFrequency.QuadPart);
    }
    return (s32)GetTickCount();
}
void* __stdcall radmalloc(u32 size) { return bink_malloc(size); }
void __stdcall radfree(void* ptr) { bink_free(ptr); }

void __stdcall YUV_init(void* func) { (void)func; }
void __stdcall YUV_blit_16a1bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a1bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a4bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a4bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_16bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32abpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32abpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32rabpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32rabpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_UYVY(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_UYVY_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YUY2(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YUY2_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YV12(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }

void __stdcall BinkUseTelemetry(void* param) { (void)param; }
void __stdcall BinkUseTmLite(void* param) { (void)param; }
s32 __stdcall BinkAllocateFrameBuffers(HBINK bink, void* info, s32 count) { (void)bink; (void)info; (void)count; return 0; }
s32 __stdcall BinkGetGPUDataBuffersInfo(HBINK bink, void* info) { (void)bink; (void)info; return 0; }
s32 __stdcall BinkRegisterGPUDataBuffers(HBINK bink, void* buffers) { (void)bink; (void)buffers; return 0; }
void __stdcall BinkSetOSFileCallbacks(void* callbacks) { (void)callbacks; }
void __stdcall BinkSetLowLevelFileCallbacks(void* callbacks) { (void)callbacks; }
void __stdcall BinkSetSoundSystem2(void* func, s32 param) { (void)func; (void)param; }
s32 __stdcall BinkUtilCPUs(void) { return 1; }
void __stdcall BinkUtilFree(void* ptr) { bink_free(ptr); }
void* __stdcall BinkUtilMalloc(u32 size) { return bink_malloc(size); }
void* __stdcall BinkUtilMutexCreate(void) { return CreateMutexA(NULL, FALSE, NULL); }
void __stdcall BinkUtilMutexDestroy(void* mutex) { if (mutex) CloseHandle(mutex); }
void __stdcall BinkUtilMutexLock(void* mutex) { if (mutex) WaitForSingleObject(mutex, INFINITE); }
void __stdcall BinkUtilMutexLockTimeOut(void* mutex, u32 timeout) { if (mutex) WaitForSingleObject(mutex, timeout); }
void __stdcall BinkUtilMutexUnlock(void* mutex) { if (mutex) ReleaseMutex(mutex); }


