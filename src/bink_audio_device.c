// ============================================================================
// bink_audio_device.c — audio device drivers (waveOut/DS/Miles)
// ============================================================================

#include "binkw32.h"
#include "bink_audio.h"
#include "bink_audio_pending.h"
#include "bink_audio_device.h"
#include "bink_cs.h"
#include "bink_config.h"
#include "bink_log.h"
#include "bink_memory.h"
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <dsound.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define BINK_AUDIO_BUFFERS 4
#define BINK_AUDIO_BUFFER_SAMPLES 1920
#define PENDING_AUDIO_MAX_SAMPLES (1920 * 4)

HWAVEOUT g_waveOut = NULL;
static WAVEHDR g_waveHdr[BINK_AUDIO_BUFFERS];
static s16* g_waveData[BINK_AUDIO_BUFFERS];
static int g_waveHead = 0;
static int g_waveSampleRate = 0;
int g_waveChannels = 0;
s32 g_videoOnOff = 1;
s32 g_soundOnOff = 1;
BINKDEV* g_woDev = NULL;
struct BINKDEV_DS* g_dsDev = NULL;   // active DS device (drain branch)
void* g_milesDev = NULL;             // active Miles device (drain branch)
#ifndef OPENBINKW32_EXPORTS
// Static unit-test build only: lets the audio DEVOPEN failure test prove the
// process-wide pointer is cleared before the temporary BINKDEV goes away.
BINKDEV* bink_test_wo_dev(void) { return g_woDev; }
#endif


static void bink_audio_output_init(int sampleRate, int channels) {
    if (g_binkLog) { BINK_LOG( "  bink_audio_output_init ENTER: sr=%d ch=%d g_waveOut=%p\n",
        sampleRate, channels, (void*)(uintptr_t)g_waveOut); BINK_FFLUSH(); }
    if (g_waveOut) return;
    g_waveSampleRate = sampleRate;
    if (channels < 1 || channels > BINK_AUDIO_MAX_CHANNELS) channels = 1;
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
int bink_audio_output_write(const s16* samples, int numSamples) {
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
void bink_audio_output_close(void) {
    // DirectSound mode: winmm was never opened, so only the ring goes — with
    // whatever PCM it still holds drained through the device first.
    if (g_dsDev) { bink_pending_ring_close(); return; }
    if (!g_waveOut) return;
    audio_cs_enter();
    if (!g_waveOut) { audio_cs_leave(); return; }   // re-check under the lock
    // Flush any remaining pending tail (partial final chunk) before reset,
    // otherwise the last < BINK_AUDIO_BUFFER_SAMPLES samples are lost.
    if (bink_pending_audio_get() && bink_pending_audio_write_get() > bink_pending_audio_read_get()) {
        int tail = (int)(bink_pending_audio_write_get() - bink_pending_audio_read_get());
        if (tail > 0)
            bink_audio_output_write(bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels, tail);
        bink_pending_audio_read_set(bink_pending_audio_write_get());
    }
    waveOutReset(g_waveOut);
    for (int i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        waveOutUnprepareHeader(g_waveOut, &g_waveHdr[i], sizeof(WAVEHDR));
        if (g_waveData[i]) { bink_free(g_waveData[i]); g_waveData[i] = NULL; }
    }
    waveOutClose(g_waveOut);
    g_waveOut = NULL;
    if (bink_pending_audio_get()) { bink_free(bink_pending_audio_get()); bink_pending_audio_set(NULL); }
    bink_pending_audio_cap_set(0);
    bink_pending_audio_write_set(0);
    bink_pending_audio_read_set(0);
    audio_cs_leave();
}

// Write decoded audio samples to pending buffer (called from BinkDoFrame)
// Flush pending audio to waveOut (called from BinkCopyToBuffer)
// Reset the pending ring without touching the device (orig SetSoundOnOff's
// "no device" path rewinds the mixer ring: [0x290]=[0x294]=[0x288], [0x29C]=0).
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
    if (bink_pending_audio_get() && g_waveChannels > 0) {
        audio_cs_enter();
        if (bink_pending_audio_write_get() > bink_pending_audio_read_get())
            pending = (u32)((bink_pending_audio_write_get() - bink_pending_audio_read_get())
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

BINK_NOINLINE void bink_audio_service(HBINK bink) {
    if (!bink) return;
    if (InterlockedCompareExchange(&g_audioSvcBusy, 1, 0) != 0) return;
    bink_audio_service_body(bink);
    InterlockedExchange(&g_audioSvcBusy, 0);
}

// ============================================================================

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
s32 BINKAPI bink_devopen_waveout(void* devv, u32 freq, u32 bits,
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
            !(GetWindowLongA(h, GWL_STYLE) & WS_CHILD)) {  // NOLINT(bugprone-branch-clone)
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
    if (channels < 1 || channels > BINK_AUDIO_MAX_CHANNELS) channels = 1;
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
    src = bink_pending_audio_get() + bink_pending_audio_read_get() * g_waveChannels;
    avail = (int)(bink_pending_audio_write_get() - bink_pending_audio_read_get());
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
        bink_pending_audio_read_set(bink_pending_audio_read_get() + (u32)frames);
        avail -= frames;
    }
    return (avail <= 0);
}

// DirectSound entry point for the shared drain.
BINK_NOINLINE int ds_pending_drain(void) {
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
BINK_NOINLINE void* BINKAPI bink_ds_factory(void* param) {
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
    if (channels < 1 || channels > BINK_AUDIO_MAX_CHANNELS) channels = 1;
    g_waveChannels = (int)channels;
    g_soundOnOff = 1;
    g_milesDev = dev;                        // port: arm the pending-ring drain
    return 1;                               // orig 10029332
}

// Miles entry point for the shared drain: commit() hands the half to MSS,
// which lands in _AIL_load_sample_buffer.
BINK_NOINLINE int miles_pending_drain(void) {
    BINKDEV_MILES* dev = (BINKDEV_MILES*)g_milesDev;
    if (!dev) return 1;
    return pending_drain_via((BINKDEV*)dev, (int)dev->channels,
                             dev->bits == 8 ? 1 : 2);
}

// orig 10028F90 _BinkOpenMiles@4 — HDIGDRIVER factory: remember the driver,
// resolve the MSS32 entry points once (LoadLibrary under SetErrorMode(0x8000)
// so a missing DLL stays silent) and hand back the DEVOPEN (orig 10029200).
void* BINKAPI bink_miles_factory(void* driver) {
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

