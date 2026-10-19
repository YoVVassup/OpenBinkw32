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
static u32 bink_mult64anddiv(u32 a, u32 b, u32 c);
static HWAVEOUT g_waveOut = NULL;
static WAVEHDR g_waveHdr[BINK_AUDIO_BUFFERS];
static s16* g_waveData[BINK_AUDIO_BUFFERS];
static int g_waveHead = 0;
static int g_waveSampleRate = 0;
static int g_waveChannels = 0;
static s32 g_videoOnOff = 1;
static s32 g_soundOnOff = 1;

// Pending audio buffer — stores decoded audio between BinkDoFrame and BinkCopyToBuffer
static s16* g_pendingAudio = NULL;
static int g_pendingAudioCap = 0;   // capacity in samples (grows as needed)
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
static void audio_cs_leave(void) { LeaveCriticalSection(&g_audioCS); }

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
        if (g_binkLog) { BINK_LOG("  waveOutWrite: %d samples (head=%d off=%d/%d)\n",
            chunk, g_waveHead, off, numSamples); BINK_FFLUSH(); }
        g_waveHead = (g_waveHead + 1) % BINK_AUDIO_BUFFERS;
        off += chunk;
    }
    return 1;
}

static void bink_audio_output_close(void) {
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
    if (!g_pendingAudio) {
        g_pendingAudioCap = PENDING_AUDIO_MAX_SAMPLES;
        g_pendingAudio = (s16*)bink_malloc(g_pendingAudioCap * g_waveChannels * sizeof(s16));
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
    int avail = g_pendingAudioWrite - g_pendingAudioRead;
    while (avail >= BINK_AUDIO_BUFFER_SAMPLES) {
        // Stop at the first deferred chunk — the rest stays pending and is
        // retried on the next flush instead of blocking here.
        if (!bink_audio_output_write(g_pendingAudio + g_pendingAudioRead * g_waveChannels,
                                     BINK_AUDIO_BUFFER_SAMPLES))
            break;
        g_pendingAudioRead += BINK_AUDIO_BUFFER_SAMPLES;
        avail -= BINK_AUDIO_BUFFER_SAMPLES;
    }
    // Shift remaining samples to start of buffer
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
                if (((s32*)bink)[492/4] != -1)
                    bink_audio_pending_flush();
            }
        }
    } while (u[149] == 1);
    u[149] = 2;                          // ack for BinkClose (:15078)
}

static DWORD WINAPI bink_bg_start(LPVOID pkg) {
    BINKTPOOL* t = (BINKTPOOL*)pkg;
    if (t->entry) t->entry(t->param, t->arg3);
    return 0;
}

// orig sub_1000B440: package {entry, param, arg3, thread, tid}
static void* bink_thread_spawn(BINKBGENTRY entry, u32 param, u32 arg3) {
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

// orig 1002B660 — "is a block free for the mixer to fill?" Same question our
// WAVEHDR ring answers, so the answer comes from there.
// orig 1002B660 — the device service. Scans the waveOut block ring for a
// finished (WHDR_DONE) header and returns 1 when one is available to refill;
// returns 0 when the device is paused, not open, or every block is still in
// the queue. Orig's caller (BinkDoFrame / BinkService / BinkPause tail)
// uses the return to decide whether to hand more PCM to the device.
static s32 __stdcall wo_service(BINKDEV* dev) {
    int i;
    if (!dev || dev->paused || !dev->open || !g_waveOut) return 0;
    for (i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        if (!(g_waveHdr[i].dwFlags & WHDR_INQUEUE))
            return 1;                              // a block is free
    }
    return 0;                                      // all blocks busy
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
    if (!g_waveOut) return 0;

    dev->hwave    = (u32)(uintptr_t)g_waveOut;   // orig 1002B60
    dev->hdrs     = (u32)(uintptr_t)g_waveHdr;   // orig 1002B64
    dev->sampleBuf= (u32)(uintptr_t)g_waveData[0]; // orig 1002B68
    g_soundOnOff  = 1;
    return 1;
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
        for (u32 i = 0; i < g_audioState[idx].numTracks; i++) {
            if (g_audioState[idx].decoders[i]) {
                bink_audio_free((BINKAUDIO*)g_audioState[idx].decoders[i]);
                bink_free(g_audioState[idx].decoders[i]);
            }
        }
        bink_free(g_audioState[idx].decoders);
    }
    if (g_audioState[idx].buffers) {
        for (u32 i = 0; i < g_audioState[idx].numTracks; i++) {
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

void bink_log_init(void) {
    if (g_binkLog) return;
    /* Logging is OFF by default. Orig DLL has no log file; our ~124 fprintf
     * sites (many per-block/per-row) produced ~752K lines and dominated
     * decode time (decompT 4-14x orig). Enable with BINK_LOG=1 env var.
     * When off, g_binkLog stays NULL — BINK_LOG/BINK_FFLUSH macros
     * compile to a single NULL check, zero formatting cost. */
    char envBuf[8];
    DWORD n = GetEnvironmentVariableA("BINK_LOG", envBuf, sizeof(envBuf));
    if (n == 0 || envBuf[0] == '0') {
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
    bink_log_init();
        {
            char iniPath[MAX_PATH];
            GetModuleFileNameA(hModule, iniPath, MAX_PATH);
            char* slash = strrchr(iniPath, '\\');
            if (slash) { strcpy(slash + 1, "binkw32.ini"); bink_config_load(&g_binkConfig, iniPath); }
        }
        if (g_binkLog) { BINK_LOG( "=== DLL_PROCESS_ATTACH === deblocking=%d passes=%d thresh=%d use_ffmpeg=%d format=%s\n", g_binkConfig.deblocking, g_binkConfig.deblock_passes, g_binkConfig.deblock_thresh, g_binkConfig.use_ffmpeg, g_binkConfig.format); BINK_FFLUSH(); }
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
    u32 cw = (((b->Width + 1u) >> 1) + 7u) & ~7u;
    u32 ch = (((b->Height + 1u) >> 1) + 7u) & ~7u;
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
static void bink_realtime_rings_init(HBINK bink) {
    u32* u = (u32*)bink;
    u32* rings;
    int i;
    if (!u[150]) return;
    u[151] = 4 * u[150] - 4;
    for (i = 0; i < 7; i++) u[152 + i] = 0;
    rings = (u32*)bink_malloc(7 * 4 * u[150]);
    if (rings) {
        memset(rings, 0, 7 * 4 * u[150]);
        for (i = 0; i < 7; i++)
            u[152 + i] = (u32)(uintptr_t)(rings + i * u[150]);
    }
}

// ============================================================================
// Core API: Open/Close
// ============================================================================

HBINK __stdcall BinkOpen(const char* filename, u32 flags) {
    LOG_ORD(34);
    BINKSTRUCT* bink;

    if (!(flags & 0x800000)) {
        if (!filename || filename[0] == '\0') {
            BinkSetError("No filename specified");
            return NULL;
        }
    }

    bink = (BINKSTRUCT*)bink_malloc(sizeof(BINKSTRUCT));
    if (!bink) {
        BinkSetError("Out of memory");
        return NULL;
    }
    memset(bink, 0, sizeof(BINKSTRUCT));
    bink->LastDecoded = -1;  // nothing decoded yet (0 would mean frame 0)
    bink->LastFrameNum = (u32)-1;
    ((u32*)bink)[150] = 15;
    // orig (:14448) counts the struct itself into HighestMemAmount (+568),
    // then attributes every later bink_malloc to this handle.
    ((u32*)bink)[142] = sizeof(BINKSTRUCT);
    g_memOwner = bink;
    // TotalTime anchor (+516/u[129]) = DLL-load epoch (orig +516 = 71), so
    // BinkGetSummary TotalTime spans load -> now, not first-frame -> now.
    ((s32*)bink)[129] = g_radEpoch;
    u32 openT0 = (u32)RADTimerRead();

#ifdef USE_FFMPEG
    // Try FFmpeg — detect real format by reading magic bytes
    if (g_binkConfig.use_ffmpeg) {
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
                        int uvS = (((w / 2) + 15) & ~15);
                        int uvH = h / 2;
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
        bink_realtime_rings_init(bink);   // orig :14416-14430 (7 rings)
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
            g_audioState[si].numTracks = bink->NumTracks;
            g_audioState[si].decoders = (void**)bink_malloc(bink->NumTracks * sizeof(void*));
            g_audioState[si].buffers = (u8**)bink_malloc(bink->NumTracks * sizeof(u8*));
            memset(g_audioState[si].decoders, 0, bink->NumTracks * sizeof(void*));
            memset(g_audioState[si].buffers, 0, bink->NumTracks * sizeof(u8*));

            if (g_binkLog) {
                BINK_LOG( "BinkOpen: %u audio tracks found\n", bink->NumTracks);
                BINK_FFLUSH();
            }

            for (u32 i = 0; i < bink->NumTracks; i++) {
                // TrackSizes packs: upper 16 bits = sample rate, lower 16 bits = flags
                u32 packed = bink->TrackSizes ? bink->TrackSizes[i] : 0;
                u32 sampleRate = packed >> 16;
                u32 trackFlags = packed & 0xFFFF;
                if (sampleRate == 0) sampleRate = 22050;
                int useDct = (trackFlags & 0x1000) ? 1 : 0;
                int channels = (trackFlags & 0x2000) ? 2 : 1;

                if (g_binkLog) {
                    BINK_LOG( "  track %u: packed=0x%08x flags=0x%x sr=%u ch=%d dct=%d\n",
                        i, packed, trackFlags, sampleRate, channels, useDct);
                    BINK_FFLUSH();
                }
                BINKAUDIO* audio = (BINKAUDIO*)bink_malloc(sizeof(BINKAUDIO));
                if (audio) {
                    bink_audio_init(audio, sampleRate, channels, useDct);
                    int blockSize = bink_audio_get_block_size(audio);
                    // Track buffer sized by header max_decoded_size (orig [3]=maxSize);
                    // one video frame may decode to many blocks (frame0 of bik_1.0m:
                    // 18 blocks = 34560 bytes). Fallback: at least one block.
                    u32 bufSize = (bink->TrackMaxSizes && bink->TrackMaxSizes[i]) ?
                        bink->TrackMaxSizes[i] : (u32)(blockSize * channels * sizeof(s16));
                    if (bufSize < (u32)(blockSize * channels * sizeof(s16)))
                        bufSize = blockSize * channels * sizeof(s16);
                    if (bufSize > (1u << 22)) bufSize = 1u << 22;  // sanity cap 4MB
                    s16* buf = (s16*)bink_malloc(bufSize);
                    memset(buf, 0, bufSize);
                    g_audioState[si].decoders[i] = audio;
                    g_audioState[si].buffers[i] = buf;
                    if (bufSize > g_audioState[si].bufSize)
                        g_audioState[si].bufSize = bufSize;
                }
            }
            g_audioState[si].trackBytes = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
            memset(g_audioState[si].trackBytes, 0, bink->NumTracks * sizeof(u32));
            g_audioState[si].trackCaps = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
            memset(g_audioState[si].trackCaps, 0, bink->NumTracks * sizeof(u32));
            g_audioState[si].trackOut = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
            memset(g_audioState[si].trackOut, 0, bink->NumTracks * sizeof(u32));
            g_audioState[si].trackTotal = (u32*)bink_malloc(bink->NumTracks * sizeof(u32));
            memset(g_audioState[si].trackTotal, 0, bink->NumTracks * sizeof(u32));
            // Track duration in samples = NumFrames * FrameRateDiv * sampleRate / FrameRate.
            // Orig truncates the final block to this cap (bik_1.0m frame19:
            // 900 samples instead of 960, total exactly 44100 = 30*22050/15).
            for (u32 i = 0; i < bink->NumTracks; i++) {
                if (bink->FrameRate > 0 && g_audioState[si].decoders[i]) {
                    u32 sr = ((BINKAUDIO*)g_audioState[si].decoders[i])->sampleRate;
                    // RDFT stereo: sampleRate was multiplied by channels in init;
                    // recover real output rate. For DCT it is the true rate.
                    int ch = ((BINKAUDIO*)g_audioState[si].decoders[i])->channels;
                    int dct = ((BINKAUDIO*)g_audioState[si].decoders[i])->useDct;
                    if (!dct && ch > 1) sr /= (u32)ch;
                    unsigned long long total = ((unsigned long long)bink->NumFrames * bink->FrameRateDiv * sr) / bink->FrameRate;
                    g_audioState[si].trackTotal[i] = (u32)total;
                }
            }
            for (u32 i = 0; i < bink->NumTracks; i++) {
                int blockSize = g_audioState[si].decoders[i] ?
                    bink_audio_get_block_size((BINKAUDIO*)g_audioState[si].decoders[i]) : 0;
                int ch = g_audioState[si].decoders[i] ?
                    ((BINKAUDIO*)g_audioState[si].decoders[i])->channels : 1;
                u32 minCap = (u32)(blockSize * ch * sizeof(s16));
                u32 cap = (bink->TrackMaxSizes && bink->TrackMaxSizes[i]) ? bink->TrackMaxSizes[i] : minCap;
                if (cap < minCap) cap = minCap;
                g_audioState[si].trackCaps[i] = cap;
            }
        }
    }

    // Initialize video decoder
    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)bink_malloc(sizeof(BINKVIDEODECODER));
    if (dec) {
        memset(dec, 0, sizeof(BINKVIDEODECODER));
        if (bink_video_decoder_init(dec, bink->Width, bink->Height, bink->FrameRate, bink->FrameRateDiv)) {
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
    // orig twoframestime = 2 frames worth of time (for the skip threshold)
    if (bink->FrameRate)
        bink->playTwoFramesTime = bink_mult64anddiv(2000, bink->FrameRateDiv, bink->FrameRate);
    else
        bink->playTwoFramesTime = 2000;
    // --- orig IO section (hexrays :14667-14710): seed/align/ring/setup ---
    // u[120] (+1E0) already carries the sub_10008EF0 seed; align it through
    // the io vtable exactly like orig (lock dance is free before the bg
    // thread exists), then arm the streaming ring. compute_mem below
    // re-derives +14C/+150 from the same aligned value, so summary[27]/[28]
    // stay in lockstep with the live io.bufferSize (+60).
    {
        u32* u = (u32*)bink;
        u32 speed = 0;
        if ((flags & 0x1000000u) && g_ioSize != -1) {
            u[120] = (u32)g_ioSize;        // BinkSetIOSize one-shot override
            g_ioSize = -1;
        }
        u[120] = bink->io.align(&bink->io, (int)u[120]);
        if ((flags & 0x400000u) && g_simulateSpeed != -1) {
            speed = (u32)g_simulateSpeed;  // BinkSetSimulate one-shot
            g_simulateSpeed = -1;
        }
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
            if (preload) {
                u[66] = (u32)(uintptr_t)preload;   // orig +264 staging buffer
                bink->io.setup(&bink->io, NULL, 0, bink->FileSize, (int)speed);
                bink->io.read_block(&bink->io, 0, (int8_t*)(intptr_t)off0,
                                    preload, tail);
                bink->io.close(&bink->io);         // orig (:14707)
                u[80] = 0;                         // orig +320 readBlockTime
            } else if (g_binkLog) {
                // orig fails the open here (hexrays :14711-14717, OOM);
                // degrade instead: io stays unarmed and read_block falls
                // back to direct ReadFile exactly like the pre-B1 path.
                BINK_LOG( "BinkOpen: preload buffer alloc failed (%u bytes)\n",
                          tail );
                BINK_FFLUSH();
            }
        } else {
            void* ring = bink_malloc(u[120]);
            u[119] = (u32)(uintptr_t)ring; // orig +476 ring pointer
            if (!ring) u[120] = 0;
            // readAhead: orig passes +40+8 = hdr.Size+8 = our FileSize.
            bink->io.setup(&bink->io, ring, u[120], bink->FileSize, (int)speed);
        }
    }
    ((u32*)bink)[141] = 1;   // orig LABEL_84 (:14551) +564 set alongside twoframes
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

    // orig batch-alloc ties the7 realtime rings (+608..+632) to the handle
    // block freed at :16031; free our single ring block via u[152] (base).
    if (((u32*)bink)[152]) {
        bink_free((void*)(uintptr_t)((u32*)bink)[152]);
        ((u32*)bink)[152] = 0;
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
    }
}

static BINK_NOINLINE void bink_resettimer(HBINK bink) {
    bink->playSyncTime = 0;
    bink->playSyncFrame = ((u32*)bink)[128];
    bink->playPausedDiff = 0;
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
    s32 timer, waittime, curtime;

    bink_inittimer(bink);

    if (bink->FrameRate == 0)
        goto noskip;

    timer = (s32)RADTimerRead();
    waittime = (s32)bink_mult64anddiv((u[128] - bink->playSyncFrame) * 1000,
                                      bink->FrameRateDiv, bink->FrameRate);
    curtime = timer - (s32)bink->playSyncTime;
    curtime -= waittime;

    if (curtime > (s32)bink->playTwoFramesTime) {
        if (curtime > 725)
            bink->playVeryDelayed = 1;
        // binkw32_1.0q hexrays:15141-15191 has NO skipped_in_a_row cap and no
        // playingtracks==0 timer-reset branch (both are source-only) — once
        // late, the frame is skipped every time until it catches up.
        if (!onlyreportskip) {
            bink->playSkipStatus = 2;   // 2=skip
            u[218] += 1;                // skippedblits
        }
        return 1;
    }

noskip:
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
static void bink_realtime_rings_snapshot(HBINK bink, u32 t0) {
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
        memcpy(rr[i] + 1, rr[i], u[151]);
        rr[i][0] = vals[i];
    }
}

// Decode frame at bink->FrameNum (native path). Also used by BinkGoto
// catch-up. Sets bink->LastDecoded on success.
static s32 bink_do_frame_impl(HBINK bink) {
    u32 t0;
    u32* uu;
    if (!bink) return 0;
    // orig gate (BinkDoFrame :15669): a1[160] != a1[3] — everything below runs
    // only for a frame that was not decoded yet (orig's u[160] bookkeeping is
    // our LastDecoded; both are written together at decode completion).
    if (bink->LastDecoded == (s32)bink->FrameNum) return 0;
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
            int uvS = (((bink->Width / 2) + 15) & ~15);
            int uvH = bink->Height / 2;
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
        bink->LastDecoded = (s32)bink->FrameNum;
        bink->FrameNum++;
        ((u32*)bink)[143] += (u32)RADTimerRead() - t0;
        bink_do_frame_stats(bink, t0);
        bink->io.prefetchFlag = 0;  // orig :15822 (tail of the decode gate)
        return 0;
    }
#endif
    if (dec) {
        if (bink->FileHandle && bink->FrameOffsets && bink->FrameNum < (s32)bink->NumFrames) {
            u32 frameOffset = bink->FrameOffsets[bink->FrameNum] & 0xFFFFFFFE;
            u32 absOffset = frameOffset + bink->HandleBaseOffset;

            // Allocate Y/U/V planes if needed
            if (!bink->YPlane && bink->Width > 0 && bink->Height > 0) {
                int yS = ((bink->Width + 15) & ~15);
                int uvS = (((bink->Width / 2) + 15) & ~15);
                int uvH = bink->Height / 2;
                bink->yStride = yS;
                bink->uvStride = uvS;
                bink->YPlane = (u8*)bink_malloc(yS * bink->Height + 4096);
                bink->UPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                bink->VPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                if (bink->YPlane) memset(bink->YPlane, 128, yS * bink->Height);
                if (bink->UPlane) memset(bink->UPlane, 128, uvS * uvH);
                if (bink->VPlane) memset(bink->VPlane, 128, uvS * uvH);
            }

            if (absOffset > 0) {
                u32 frameEnd = (bink->FrameNum + 1 < (s32)bink->NumFrames)
                    ? (bink->FrameOffsets[bink->FrameNum + 1] & 0xFFFFFFFE) + bink->HandleBaseOffset
                    : bink->FileSize;
                u32 frameSize = frameEnd - absOffset;
                if (frameSize > 0 && frameSize < 1024 * 1024) {
                    u32 preload = ((u32*)bink)[66];
                    u8* frameBuf;
                    int frameOwned = 1;
                    if (preload) {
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
                        bink->io.read_block(&bink->io, (int)bink->FrameNum,
                            (int8_t*)(intptr_t)(u32)(absOffset - bink->io.baseOffset),
                            frameBuf, frameSize);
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
                            // Decode audio track from global state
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
                                                // round-to-nearest-even (lrintf uses
                                                // the default FP rounding mode; orig
                                                // matches this, not C truncation)
                                                long r = lrintf(sample);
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
                                    // 10008922); g_waveOut is simply the
                                    // "a sound system is live" switch here.
                                    // Output decoded audio to pending buffer
                                    // (suppressed during BinkGoto catch-up)
                                    if (g_waveOut && !g_gotoAudioSuppress && trackPcm) {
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
                        bink_video_decoder_decode_frame(dec, &bs, isKeyframe);
                        u32 tVideo = (u32)RADTimerRead();
                        u[143] += tVideo - tAudio;

                        int W = bink->Width;
                        int H = bink->Height;
                        int yS = dec->yStride;
                        int uvS = dec->uvStride;
                        int uvW = W / 2, uvH = H / 2;

                        for (int y = 0; y < H; y++)
                            memcpy(bink->YPlane + y * yS, dec->yPlane + y * yS, W);
                        for (int y = 0; y < uvH; y++) {
                            memcpy(bink->UPlane + y * uvS, dec->uPlane + y * uvS, uvW);
                            memcpy(bink->VPlane + y * uvS, dec->vPlane + y * uvS, uvW);
                        }

                        if (g_binkConfig.deblocking) {
                            deblock_plane(bink->YPlane, yS, W, H);
                            deblock_plane(bink->UPlane, uvS, uvW, uvH);
                            deblock_plane(bink->VPlane, uvS, uvW, uvH);
                        }

                        bink->LastDecoded = (s32)bink->FrameNum;
                        if (frameOwned) bink_free(frameBuf);
                    }
                }
            }

        }
    } else {
        bink_video_decode_frame(bink);
        bink->LastDecoded = (s32)bink->FrameNum;
        ((u32*)bink)[143] += (u32)RADTimerRead() - t0;
    }

    // orig 10008BB0 tail: call the device's service (slot0) so the waveOut
    // ring keeps flowing. Returns 0 when paused / no device / all blocks
    // busy — harmless either way; our eager path already refilled above.
    if (((s32*)bink)[492/4] != -1) {               // playingtrack != -1
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (dev->service) dev->service(dev);
    }
    if (bink->LastDecoded == (s32)bink->FrameNum) bink_do_frame_stats(bink, t0);
    bink->io.prefetchFlag = 0;          // orig :15822 (tail of the decode gate)
    return 0;
}

s32 __stdcall BinkDoFramePlane(HBINK bink, s32 plane) {
    if (!bink) return 0;
    return bink_video_decode_plane(bink, plane);
}

void __stdcall BinkNextFrame(HBINK bink) { LOG_ORD(33);
    if (!bink) return;
    u32* u = (u32*)bink;
    // orig :15836/:15845 — wrap the advance in the prefetchFlag latch so bg
    // prefetch during the call counts as BackReadTime, not IdleReadTime.
    bink->io.prefetchFlag = 1;
    bink_timeblitframe(bink, (u32)RADTimerRead());  // orig A110 flush (:15838)
    // binkw32_1.0q hexrays:15828-15847 — binary's BinkNextFrame does NOT run
    // shouldskip and does NOT clear skipped_status (both are source-only): it
    // only flushes the blit timer and advances the frame. The very_delayed ->
    // soundskips recovery stays here because binary consumes that flag inside
    // CopyToBuffer (hexrays:15164-15185) — same flag, one call later.
    if (bink->playVeryDelayed) {
        bink->playVeryDelayed = 0;
        u[219] += 1;                    // soundskips
        u[141] = 0;                     // soundon off
        bink_resettimer(bink);
        u[141] = 1;                     // soundon back on
    }
    bink->LastFrameNum = bink->FrameNum + 1;
    bink->FrameNum++;
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        bink->FrameNum = 0;
    }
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
    if (flags & 1) {  // BINKGOTOQUICK: position only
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
    // Ensure decoder references hold frame target-1 so the next BinkDoFrame
    // decodes target exactly once (rewind to keyframe when going backwards,
    // when nothing was decoded yet, or when target is already decoded).
    s32 ld = bink->LastDecoded;
    if (ld != target - 1) {
        s32 first;
        if (ld >= 0 && ld < target - 1) {
            first = ld + 1;  // continue forward from last decoded frame
        } else {
            first = target;  // rewind to nearest keyframe at or before target
            if (bink->FrameOffsets) {
                while (first > 0 && !(bink->FrameOffsets[first] & 1)) first--;
            }
        }
        g_gotoAudioSuppress = 1;
        for (s32 k = first; k <= target - 1; k++) {
            bink->FrameNum = (u32)k;
            bink_do_frame_impl(bink);
        }
        g_gotoAudioSuppress = 0;
    }
    bink->FrameNum = (u32)target;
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
    if (bink_suppress_blit(bink, flags, &ret)) {
        bink->io.prefetchFlag = 0;
        return 1;
    }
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

s32 __stdcall BinkGetRects(HBINK bink, s32 flags) {
    if (!bink) return 0;
    (void)flags;
    // Measured vs original: 0 before the first decode, 1 after it (flags 0/1/
    // 0x800 all return the same), still 1 after a BinkGoto — matches the
    // original's (+640 != 0) rule where +640 = LastDecoded + 1.
    return bink->LastDecoded >= 0 ? 1 : 0;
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

static u8 g_logoData[64] = {0};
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

// orig 1002A940 stores the IDirectSound* in [1003E81C], brings the
// DirectSound driver up and returns its DEVOPEN (1002AB00). The real
// DirectSound driver is still to come (Phase 2), so the waveOut one is
// returned here — that is what RA2 gets sound through today.
void* __stdcall BinkOpenDirectSound(void* param) {
    LOG_ORD(35);
    (void)param;
    return (void*)bink_devopen_waveout;
}
void* __stdcall BinkOpenWaveOut(void* param) {
    LOG_ORD(38);
    (void)param;
    return (void*)bink_devopen_waveout;
}
// The Miles driver (orig 10029200) is not implemented; handing back the
// waveOut DEVOPEN keeps sound working the way it did before the vtable
// existed instead of silently disabling it.
void* __stdcall BinkOpenMiles(void* param) {
    LOG_ORD(36);
    (void)param;
    return (void*)bink_devopen_waveout;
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
    if (((s32*)bink)[492/4] != -1) {               // playingtrack != -1
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (dev->service) dev->service(dev);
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

s32 __stdcall BinkDDSurfaceType(void* param) {
    LOG_ORD(19);
    if (!param) return 10;
    typedef HRESULT (__stdcall *GetPixelFormat_t)(void*, void*);
    void** vtbl = *(void***)param;
    GetPixelFormat_t pGetPixelFormat = (GetPixelFormat_t)vtbl[22];
    if (pGetPixelFormat) {
        unsigned char ddpf[32] = {0};
        *(unsigned long*)ddpf = sizeof(ddpf);
        HRESULT hr = pGetPixelFormat(param, ddpf);
        if (hr >= 0) {
            unsigned long bits  = *(unsigned long*)(ddpf + 12);
            unsigned long rmask = *(unsigned long*)(ddpf + 16);
            unsigned long gmask = *(unsigned long*)(ddpf + 20);
            unsigned long bmask = *(unsigned long*)(ddpf + 24);
            if (bits == 16) {
                if (rmask == 0xF800 && gmask == 0x07E0 && bmask == 0x001F) return 10;
                if (rmask == 0x7C00 && gmask == 0x03E0 && bmask == 0x001F) return 11;
            } else if (bits == 24) {
                if (rmask == 0xFF0000) return 2;
                return 1;
            } else if (bits == 32) {
                if (rmask == 0xFF0000 && gmask == 0x00FF00 && bmask == 0x0000FF) return 3;
                return 4;
            } else if (bits == 8) {
                return 0;
            }
        }
    }
    return 10;
}

s32 __stdcall BinkDX8SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkDX9SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkBufferOpen(void* param, s32 w, s32 h, s32 flags) { (void)param; (void)w; (void)h; (void)flags; return 0; }
void __stdcall BinkBufferSetHWND(HBINK bink, void* hwnd) { LOG_ORD(10); (void)bink; (void)hwnd; }
s32 __stdcall BinkBufferClose(void* param) { LOG_ORD(4); (void)param; return 0; }
void __stdcall BinkBufferLock(void* param) { LOG_ORD(7); (void)param; }
void __stdcall BinkBufferUnlock(void* param) { LOG_ORD(14); (void)param; }
void __stdcall BinkBufferSetResolution(void* param, s32 w, s32 h) { LOG_ORD(12); (void)param; (void)w; (void)h; }
void __stdcall BinkBufferCheckWinPos(void* param, s32* x, s32* y) { LOG_ORD(2); (void)param; (void)x; (void)y; }
void __stdcall BinkBufferSetOffset(void* param, s32 x, s32 y) { LOG_ORD(11); (void)param; (void)x; (void)y; }
void __stdcall BinkBufferBlit(void* param, void* buf, s32* rect) { LOG_ORD(1); (void)param; (void)buf; (void)rect; }
void __stdcall BinkBufferSetScale(void* param, s32 w, s32 h) { LOG_ORD(13); (void)param; (void)w; (void)h; }
s32 __stdcall BinkBufferGetDescription(void* param) { LOG_ORD(5); (void)param; return 0; }
s32 __stdcall BinkBufferGetError(void) { LOG_ORD(6); return 0; }
void __stdcall BinkBufferClear(void* param, s32 color) { LOG_ORD(3); (void)param; (void)color; }
s32 __stdcall BinkIsSoftwareCursor(void* param, s32* rect) { LOG_ORD(31); (void)param; (void)rect; return 0; }
void __stdcall BinkCheckCursor(void* a, void* b, void* c, void* d, void* e) { LOG_ORD(15); (void)a; (void)b; (void)c; (void)d; (void)e; }
void __stdcall BinkBufferSetDirectDraw(void* param, void* dd) { LOG_ORD(9); (void)param; (void)dd; }
s32 __stdcall BinkRestoreCursor(void* param) { LOG_ORD(40); (void)param; return 0; }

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
