// ============================================================================
// bink_lifecycle.c — DLL entry point and Bink open/close
// ============================================================================

#include "bink_lifecycle.h"
#include "bink_audio.h"
#include "bink_audio_device.h"
#include "bink_audio_pending.h"
#include "bink_audio_state.h"
#include "bink_config.h"
#include "bink_cs.h"
#include "bink_log.h"
#include "bink_memory.h"
#include "bink_pacing.h"
#include "bink_thread.h"
#include "bink_video_decoder.h"
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <dsound.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "bink_globals.h"
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; } while(0)

static HMODULE g_hModule = NULL;

int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags);
void bink_container_close(BINKSTRUCT* bink);
u32 bink_plane_bytes(u32 padW, u32 padH);

// ============================================================================
// DLL entry point
// ============================================================================

// TotalTime anchor (orig +516/u[129] = 71 = RADTimerRead() at DLL load).
// Captured in DLL_PROCESS_ATTACH so BinkGetSummary TotalTime spans
// DLL-load -> now. Declared before DllMain/BinkOpen use it.
static s32 g_radEpoch = 0;

static int g_dllInitialized = 0;
static int g_badInstall = 0;

// Lazy one-time init moved out of DllMain so loading the DLL has no side
// effects (no ini read, no logging, no MessageBox). Called from BinkOpen.
// Returns 1 on success, 0 when the DLL is installed in a system directory.
static int bink_dll_init(void) {
    if (g_dllInitialized) return !g_badInstall;
    g_dllInitialized = 1;
    if (g_hModule) {
        char modPath[128];
        char sysDir[128];
        size_t x;
        int badInstall = 0;
        GetModuleFileNameA(g_hModule, modPath, 128);
        for (x = strlen(modPath); x != 0; x--) {
            if (modPath[x] == ':') { break; }
            if (modPath[x] == '\\') { modPath[x] = '\0'; break; }
        }
        (void)GetWindowsDirectoryA(sysDir, 128);
        if (_stricmp(modPath, sysDir) != 0) {
            GetSystemDirectoryA(sysDir, 128);
            if (_stricmp(modPath, sysDir) == 0) { badInstall = 1; }
        } else {
            badInstall = 1;
        }
        if (badInstall) {
            g_badInstall = 1;
            MessageBoxA(NULL, "The BinkW32.DLL file is incorrectly installed in the Windows or Windows system directory.", "Bink Error", MB_ICONHAND | MB_OK);
            return 0;
        }
    }
    {
        // Load the ini: bink_log_init and the SIMD dispatch both read
        // g_binkConfig, and this is the place the ini path is known.
        char iniPath[MAX_PATH];
        if (g_hModule) {
            GetModuleFileNameA(g_hModule, iniPath, MAX_PATH);
            char* slash = strrchr(iniPath, '\\');
            if (slash) { strcpy(slash + 1, "binkw32.ini"); bink_config_load(&g_binkConfig, iniPath); }
        }
    }
    g_radEpoch = RADTimerRead();   // pin timer epoch + TotalTime anchor (lazy, at first use)
    bink_log_init();
    if (g_binkLog) { BINK_LOG( "=== DLL_PROCESS_ATTACH === deblocking=%d passes=%d thresh=%d format=%s log=%d simd=%s\n", g_binkConfig.deblocking, g_binkConfig.deblock_passes, g_binkConfig.deblock_thresh, g_binkConfig.format, g_binkConfig.log, g_binkConfig.simd); BINK_FFLUSH(); }
    return 1;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    switch (reason) {  // NOLINT(bugprone-switch-missing-default-case) -- unhandled reasons are no-ops
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        break;
    case DLL_PROCESS_DETACH:
        bink_memory_shutdown();
        break;
    }
    return TRUE;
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
void bink_stage_frame(HBINK bink, u32 k, int force) {
    u32* u = (u32*)bink;
    // k and k+1 are both read below. Bound both by the allocated index block,
    // not by NumFrames: a mutated header can make NumFrames larger than the
    // table (the BinkGoto clamp lands on the last slot, so k+1 would be one
    // past the allocation).
    if (!bink->FrameOffsets || k >= bink->NumFrames) return;
    if (k + 1u >= bink_index_slots(bink)) return;
    if (u[66]) {
        u32 offk = bink->FrameOffsets[k] & ~1u;
        if (bink_preload_avail(bink, offk)) {
            u32 off0 = bink->FrameOffsets[0] & ~1u;
            u[65] = u[66] + (offk - off0);
            bink->stagedFrame = (s32)k;
        } else {
            bink->stagedFrame = -1;
        }
        return;
    }
    if (!u[65] || !bink->FileHandle) return;   // staging never armed
    if (!force && bink->stagedFrame == (s32)k) return;
    {
        u32 abs0 = (bink->FrameOffsets[k] & ~1u) + bink->HandleBaseOffset;
        u32 abs1 = (bink->FrameOffsets[k + 1] & ~1u) + bink->HandleBaseOffset;
        u32 sz = abs1 - abs0;
        if (sz > u[58]) {
            bink->stagedFrame = -1;
            return;
        }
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
// BinkOpen helpers
// ============================================================================

// Rounded fps (+600/u[150]), the realtime stat rings and the
// highest-1-second rate walk. Returns 0 when the rings cannot be allocated.
static BINK_NOINLINE int bink_open_setup_rates(BINKSTRUCT* bink) {
    u32* u = (u32*)bink;
    // FrameRate/FrameRateDiv and FrameOffsets are now valid (set by container).
    // u[150] (+600): rounded frames-per-second = (fr + frd/2)/frd, min 1 —
    // orig :14416-14420. Replaces the hardcoded 15 placeholder at :430.
    u32 fr = u[147], frd = u[148];
    u32 fps = (frd > 0) ? (fr + frd / 2) / frd : 1;
    if (fps == 0) fps = 1;
    if (fps > 240) fps = 240;
    u[150] = fps;
    if (!bink_realtime_rings_init(bink)) {
        // orig 100083AB: the combined handle+pool malloc returned NULL ->
        // LABEL_76, BinkSetError("Out of memory.") (string 10037CA8), and
        // BinkOpen returns NULL before the highest-1-second walk. BinkOpen
        // then unwinds via BinkClose (container resources are already live).
        return 0;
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
        u32 slots = bink_index_slots(bink);
        u32 limit = (nf < slots) ? nf : slots;
        if (slots && win > 0 && win < limit) {
            for (u32 i = 0; i + win < limit; i++) {
                u32 d = fo[i + win] - fo[i];
                if (d > best) { best = d; bestI = i; }
            }
        }
        if (!best && slots) {
            u32 end = (nf < slots) ? fo[nf] : fo[slots - 1];
            best = (u32)((unsigned long long)win * (end - fo[0]) / nf);
        }
        u[61] = best;                       // Highest1SecRate (+244)
        u[62] = bestI;                      // Highest1SecFrame (+248)
        u[120] = best;                      // IO size seed (+1E0)
    }
    return 1;
}

// Initialize audio decoders for each track — store in global state
// (BINKSTRUCT layout mismatch).
static BINK_NOINLINE void bink_open_init_audio(BINKSTRUCT* bink) {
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
                memset((void*)g_audioState[si].decoders, 0, ptrBytes);
            if (g_audioState[si].buffers)
                memset((void*)g_audioState[si].buffers, 0, ptrBytes);
            if (g_audioState[si].trackBytes)
                memset(g_audioState[si].trackBytes, 0, wordBytes);
            if (g_audioState[si].trackCaps)
                memset(g_audioState[si].trackCaps, 0, wordBytes);
            if (g_audioState[si].trackOut)
                memset(g_audioState[si].trackOut, 0, wordBytes);
            if (g_audioState[si].trackTotal)
                memset(g_audioState[si].trackTotal, 0, wordBytes);

            if (g_binkLog) {
                BINK_LOG("BinkOpen: %u audio tracks found\n", bink->NumTracks);
                BINK_FFLUSH();
            }
        }
    }
}

// Allocate and initialize the video decoder, its per-handle flags and the
// alpha planes.
static BINK_NOINLINE void bink_open_init_video(BINKSTRUCT* bink) {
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
            if (bink->FrameOffsets) {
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
            // Alpha needs BOTH the open flag (BINKALPHA) and the header
            // Flags bit 0x100000 (orig 1000806E/10008076: openFlags &
            // headerFlags & 0x100000 -> alpha buffer alloc at :14496).
            // Opening an alpha file with flags=0 leaves alpha disabled in
            // orig, so BinkCopyToBuffer alpha surfaces stay transparent.
            // Alpha plane is full-resolution like Y.
            dec->hasAlphaStream = !!(bink->BinkType & 0x100000u);
            dec->hasAlpha = ((bink->OpenFlags & bink->BinkType & 0x100000u) != 0);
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
                    // Bink alpha: 0 = transparent, 255 = opaque. Start opaque
                    // so frames that never write alpha stay visible.
                    memset(dec->aPlane, 255, ySize);
                    memset(dec->refA, 255, ySize);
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
}

// Allocate the single Y|U|V plane block (+0xBC). Returns 0 when the block
// cannot be allocated (caller unwinds through BinkClose).
static BINK_NOINLINE int bink_open_alloc_planes(BINKSTRUCT* bink) {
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
            int alpha = ((bink->OpenFlags & bink->BinkType & 0x100000u) != 0);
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
            return 0;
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
    return 1;
}

// Pick the sound track and hand the +0x2A8 block to the registered DEVOPEN
// (orig 10008810..10008A62).
static BINK_NOINLINE void bink_open_select_track(BINKSTRUCT* bink) {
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
    s32 sel;
    u32 ntracks = bink->NumTracks;
    if (ntracks == 0) {  // NOLINT(bugprone-branch-clone) -- multiple paths legitimately yield sel=-1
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

// Playback-rate fields: playTwoFramesTime (+536) and the twoframes tail
// (+880/u[220]).
static BINK_NOINLINE void bink_open_init_pacing(BINKSTRUCT* bink) {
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
        // orig 1000879C-100087A9: mul/div sequence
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
}

// IO section (orig hexrays :14667-14710): one-shot overrides, memory or
// file preload/streaming setup. Updates *pFlags when preload is armed.
// Returns 0 when the preload buffer cannot be allocated.
static BINK_NOINLINE int bink_open_init_io(BINKSTRUCT* bink, const char* filename, u32* pFlags) {
    // orig hexrays :14667-14710: seed/align/ring/setup.
    // u[120] (+1E0) already carries the sub_10008EF0 seed; align it through
    // the io vtable exactly like orig (lock dance is free before the bg
    // thread exists), then arm the streaming ring. compute_mem below
    // re-derives +14C/+150 from the same aligned value, so summary[27]/[28]
    // stay in lockstep with the live io.bufferSize (+60).
    u32* u = (u32*)bink;
    u32 flags = *pFlags;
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
                return 0;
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
    *pFlags = flags;
    return 1;
}

// ============================================================================
// Core API: Open/Close
// ============================================================================

void bink_close_impl(HBINK bink);

HBINK __stdcall BinkOpen(const char* filename, u32 flags) {
    LOG_ORD(34);
    BINKSTRUCT* bink;

    handle_cs_enter();
    __try {

    // BINKFROMMEMORY carries a buffer pointer, not a name — orig has no
    // filename check on that path either (hexrays :14326 goes straight to
    // the marker memcpy).
    if (!(flags & (0x800000u | 0x4000000u))) {
        if (!filename || filename[0] == '\0') {
            BinkSetError("No filename specified");
            return NULL;
        }
    }

    if (!bink_dll_init()) {
        BinkSetError("The BinkW32.DLL file is incorrectly installed.");
        return NULL;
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
    if (!bink_open_setup_rates(bink)) {
        bink_close_impl(bink);
        BinkSetError("Out of memory.");
        return NULL;
    }
    bink_open_init_audio(bink);
    bink_open_init_video(bink);
    if (!bink_open_alloc_planes(bink)) {
        bink_close_impl(bink);
        BinkSetError("Out of memory.");
        return NULL;
    }
    ((s32*)bink)[564/4] = 1;
    bink_open_select_track(bink);
    bink_open_init_pacing(bink);
    if (!bink_open_init_io(bink, filename, &flags)) {
        bink_close_impl(bink);
        BinkSetError("Out of memory.");
        return NULL;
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
    if (g_binkLog) { BINK_LOG("DBG2: u120=%u staging=%p ring=%p preload=%p eof=%lu filePos=%lu readAhead=%lu\n", ((u32*)bink)[120], (void*)(uintptr_t)((u32*)bink)[65], (void*)(uintptr_t)((u32*)bink)[119], (void*)(uintptr_t)((u32*)bink)[66], bink->io.eofFlag, bink->io.filePos, bink->io.readAhead); BINK_FFLUSH(); }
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
    {
        BINKDEV* dev = (BINKDEV*)((u8*)bink + BINK_DEV_OFFSET);
        if (((((u32*)bink)[8] | flags) & 0x8000000u) || ((u32*)bink)[66]) {
            if (((s32*)bink)[492/4] == -1 || !dev->service) {
                return bink;
            }
        }
        if (((s32*)bink)[492/4] != -1 && !dev->service) {
            return bink;
        }
    }
    ((u32*)bink)[149] = 1;   // orig +596: running, closes with 0->wait->2
    ((u32*)bink)[64] = (u32)(uintptr_t)
        bink_thread_spawn(bink_bg_loop, (u32)(uintptr_t)bink, 0);
    if (!((u32*)bink)[64]) {
        ((u32*)bink)[149] = 0;
        bink_close_impl(bink);
        BinkSetError("Out of memory.");
        return NULL;
    }
    return bink;
    } __finally {
        handle_cs_leave();
    }
}

HBINK __stdcall BinkOpenWithOptions(const char* filename, u32 flags, void* unused) {
    (void)unused;
    return BinkOpen(filename, flags);
}

void bink_close_impl(HBINK bink) { LOG_ORD(16);
    if (g_binkLog) { BINK_LOG( "BinkClose(%p) NumTracks=%u AudioDecoders=%p\n",
        bink, bink ? bink->NumTracks : 0, bink ? (void*)bink->AudioDecoders : NULL); BINK_FFLUSH(); }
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
    if (bink->VideoDecoder) {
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

void __stdcall BinkClose(HBINK bink) {
    handle_cs_enter();
    __try {
        bink_close_impl(bink);
    } __finally {
        handle_cs_leave();
    }
}

// ============================================================================
