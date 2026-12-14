// ============================================================================
// bink_pacing.c — playtime and pacing
// ============================================================================

#include "bink_pacing.h"
#include "bink_audio.h"
#include "bink_video_decoder.h"
#include "bink_audio_device.h"
#include "bink_audio_pending.h"
#include "bink_cs.h"
#include "bink_deblock.h"
#include "bink_config.h"
#include "bink_log.h"
#include "bink_memory.h"
#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "bink_globals.h"
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; } while(0)
// Playtime / pacing machinery (matches orig binkread.c).
// Orig field offsets (verified from BINKSTRUCT layout):
//   u[128]=playedframes(+512)  u[129]=firstframetime(+516)
//   b[218]=skippedblits(+872)  b[219]=soundskips(+876)
//   Paused(+56)
// ============================================================================

// 64-bit (a*b)/c without overflow (orig mult64anddiv). *1000 happens inside a.
static s32 bink_do_frame_impl(HBINK bink);

// Bytes of the +264 preload from frameOffset on. The buffer holds
// [off0, FileSize); a corrupt frame index can point outside it.
u32 bink_preload_avail(const BINKSTRUCT* bink, u32 frameOffset) {
    u32 off0, tail;
    if (!((u32*)bink)[66] || !bink->FrameOffsets) return 0;
    off0 = bink->FrameOffsets[0] & ~1u;
    if (bink->FileSize <= off0) return 0;
    tail = bink->FileSize - off0;
    if (frameOffset < off0) return 0;
    frameOffset -= off0;
    return frameOffset < tail ? tail - frameOffset : 0;
}

u32 bink_mult64anddiv(u32 a, u32 b, u32 c) {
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

BINK_NOINLINE void bink_resettimer(HBINK bink) {
    bink->playSyncTime = 0;
    bink->playSyncFrame = ((u32*)bink)[128];
    bink->playPausedDiff = 0;
    BINK_LOG("resettimer syncF=%u played=%u\n",
             bink->playSyncFrame, ((u32*)bink)[128]);
}

void bink_timeblitframe(HBINK bink, u32 timer) {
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
void bink_slowest_frame(HBINK bink, u32 now) {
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
s32 bink_shouldskip(HBINK bink, s32 onlyreportskip) {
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
                    if (!frameBuf) return 1;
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
                        if (preload && !frameOwned) {
                            u32 avail = bink_preload_avail(bink, frameOffset);
                            if (videoSize > avail) videoSize = avail;
                        }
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
                        // An audio-only frame carries no video payload
                        // (videoSize == 0): there is nothing to decode, so
                        // skip the video decoder and leave the planes as-is
                        // (last good frame) instead of latching a read error.
                        if (videoSize > 0) {
                            bink_video_decoder_decode_frame(dec, &bs, isKeyframe);
                            dec->dirtyMap = NULL;
                            // A damaged frame (truncated/invalid bitstream) must not
                            // overwrite the last good frame: keep the previous
                            // planes and LastDecoded, latch ReadError as the
                            // damage flag, and report the error. Audio already
                            // decoded above is left untouched.
                            if (bs.error) {
                                bink->ReadError = 1;
                                if (frameOwned) bink_free(frameBuf);
                                return 1;
                            }
                        } else {
                            dec->dirtyMap = NULL;
                        }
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

                        // Alpha is not deblocked; publish the decoder's plane.
                        if (dec->hasAlpha)
                            bink->APlane = dec->aPlane;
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
    {
        u32 slots = bink_index_slots(bink);
        u32 cap = (bink->NumFrames < slots) ? bink->NumFrames : slots;
        if (cap > 0 && target >= (s32)cap)
            target = (s32)cap - 1;
    }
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
