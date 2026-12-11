// ============================================================================
// bink_memory.c — allocator and logging helpers
// ============================================================================

#include "binkw32.h"
#include "bink_memory.h"
#include "bink_config.h"
#include "bink_log.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void* (*g_mallocFunc)(unsigned int) = NULL;
void (*g_freeFunc)(void*) = NULL;

// ============================================================================
// Memory management
// ============================================================================

// HighestMemAmount (+568/u[142]) accumulator: orig sub_10008AC0 adds every
// BINK allocation to it (never subtracts on free), so it tracks peak total
// bytes handed out while the handle is open. Points at the currently-open
// handle so allocations attribute to it (single-handle probes/games).
void* g_memOwner = NULL;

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
u8* bink_stage_alloc(u32 sz) {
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

