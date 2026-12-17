// ============================================================================
// bink_stubs.c — stub implementations
// ============================================================================

#include "binkw32.h"
#include "bink_audio_device.h"
#include "bink_audio_pending.h"
#include "bink_cs.h"
#include "bink_log.h"
#include "bink_memory.h"
#include "bink_pacing.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "bink_globals.h"
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; } while(0)


// ============================================================================
// Stubs
// ============================================================================

// Compatibility placeholder. The original proprietary logo image is not stored here.
static const u8 g_logoData[0x3A00] = {0};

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
    s32 rc;
    LOG_ORD(49);
    handle_cs_enter();
    __try {
        if (!func) { return 0; }
        if (g_soundSysFunc && g_soundSysFunc != func && g_soundOpenCount) {
            return 0;
        }
        g_soundSysFunc = func;
        {
            BINK_DEVOPEN devopen =
                (BINK_DEVOPEN)((BINK_SOUNDSYSFN)func)((void*)(intptr_t)param);
            if (devopen) g_devOpen = devopen;   // orig 10007E85 keeps the old one
        }
        rc = g_devOpen ? 1 : 0;               // orig 10007E90 setne
        return rc;
    } __finally {
        handle_cs_leave();
    }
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

void __stdcall ExpandBundleSizes(u8* data, u32* sizes) { (void)data; (void)sizes; }
void __stdcall RADSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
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


