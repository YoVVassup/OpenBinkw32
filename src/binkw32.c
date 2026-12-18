// ============================================================================
// binkw32.c — Main DLL entry point and API dispatch
// ============================================================================

#include "binkw32.h"
#include "bink_globals.h"
#include "bink_lifecycle.h"
#include "bink_audio.h"
#include "bink_audio_state.h"
#include "bink_audio_pending.h"
#include "bink_audio_device.h"
#include "bink_cs.h"
#include "bink_memory.h"
#include "bink_pacing.h"
#include "bink_deblock.h"
#include "bink_thread.h"
#include "bink_video_decoder.h"
#include "bink_config.h"
#include "bink_log.h"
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
u32 bink_plane_bytes(u32 padW, u32 padH) {
    return padW * padH + 2u * ((padW >> 1) * (padH >> 1));
}
// DirectSound branch state — the full driver lives in its own section right
// after the waveOut one; these forward declarations let the pending-ring
// flush/close above branch on it without seeing the struct yet.
struct BINKDEV_DS;
extern BINK_NOINLINE int ds_pending_drain(void);
extern BINK_NOINLINE int miles_pending_drain(void);

// Pending audio buffer — stores decoded audio between BinkDoFrame and BinkCopyToBuffer.
// Ownership: process-global state, not owned by a BINK handle. It is allocated
// and freed by the main thread under audio_cs (see bink_pending_ring_close and
// bink_audio_pending_write); the background audio service only reads it.
static s16* g_pendingAudio = NULL;
static int g_pendingAudioCap = 0;       // capacity in samples (grows as needed)
static int g_pendingAudioChannels = 0;  // channel count the block was sized for
static u32 g_pendingAudioWrite = 0;
static u32 g_pendingAudioRead = 0;

s16* bink_pending_audio_get(void) { return g_pendingAudio; }
void bink_pending_audio_set(s16* p) { g_pendingAudio = p; }
int  bink_pending_audio_cap_get(void) { return g_pendingAudioCap; }
void bink_pending_audio_cap_set(int v) { g_pendingAudioCap = v; }
int  bink_pending_audio_channels_get(void) { return g_pendingAudioChannels; }
void bink_pending_audio_channels_set(int v) { g_pendingAudioChannels = v; }
u32  bink_pending_audio_write_get(void) { return g_pendingAudioWrite; }
void bink_pending_audio_write_set(u32 v) { g_pendingAudioWrite = v; }
u32  bink_pending_audio_read_get(void) { return g_pendingAudioRead; }
void bink_pending_audio_read_set(u32 v) { g_pendingAudioRead = v; }

// Set while BinkGoto catch-up decodes intermediate frames — audio is decoded
// (to advance decoder state) but not written to the pending buffer
int g_gotoAudioSuppress = 0;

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

FILE* g_binkLog = NULL;
const char* g_lastFunc = "none";
int g_lastOrd = 0;
// orig [10041B88] = the func handed to BinkSetSoundSystem, [10041B8C] = the
// DEVOPEN it returned, [10041B90] = number of BinkOpen calls that opened a
// device (orig only ever grows it, and a non-zero value blocks swapping the
// sound system for a different func).
void* g_soundSysFunc = NULL;
BINK_DEVOPEN g_devOpen = NULL;
s32 g_soundOpenCount = 0;
// orig [1003A07C] — one-shot "which track id should the next BinkOpen bind?"
// request. Written by BinkSetSoundTrack (10007EF4), consumed and reset to -1
// by the track-selection step of BinkOpen (10008870).
s32 g_soundTrackSelect = -1;
// BINKFRAMERATE override globals ([1003A070] / [10041A7C]). BinkSetFrameRate
// writes them; BinkOpen reads+consumes them when OpenFlags carries 0x1000.
s32 g_frameRateOverride = -1;   // [1003A070] — -1 means "no override"
s32 g_frameRateDiv = 0;         // [10041A7C]
// BinkSetIOSize global ([1003A074]) — IO buffer size hint.
s32 g_ioSize = -1;   // -1 = unset (orig dword_1003A074 init; one-shot
// BinkSetIO global ([10041B94]) — custom IO read/write callback pair.
// Orig treats this as a BINKFILEIO* with read/write/seek members; we just
// stash the pointer so BinkOpen can consult it.
void* g_ioFunc = NULL;
// BinkSetSimulate global ([1003A078]) — speed multiplier for the skip
// threshold. 0 = normal speed, higher = skip more aggressively.
s32 g_simulateSpeed = -1;   // -1 = unset; one-shot IO speed (bytes/ms)
s32 g_pauseState = 0;
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; \
     } while(0)
#define MARK_FUNC(name) do { g_lastFunc = name; \
     } while(0)

// Core API: Video decoding
// ============================================================================
static s32 bink_do_frame_impl(HBINK bink);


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
                    if (score[i] > bestScore) { bestScore = score[i]; best = i; }  // NOLINT(clang-analyzer-core.UndefinedBinaryOperatorResult)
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


