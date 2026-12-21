// ============================================================================
// bink_thread.c — background IO/audio thread
// ============================================================================

#include "binkw32.h"
#include "bink_thread.h"
#include "bink_audio_device.h"
#include "bink_audio_pending.h"
#include "bink_log.h"
#include "bink_memory.h"
#include <windows.h>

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

void BINKAPI bink_bg_loop(u32 binkU, u32 arg) {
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
                if (((s32*)bink)[492/4] != -1 &&
                    ((BINKDEV*)((u8*)bink + BINK_DEV_OFFSET))->service) {
                    BINK_LOG("  [bg] audio in filePos=%lu\n", bink->io.filePos); BINK_FFLUSH();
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
BINK_NOINLINE void* bink_thread_spawn(BINKBGENTRY entry, u32 param, u32 arg3) {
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
void bink_thread_free(void* pkg) {
    BINKTPOOL* t = (BINKTPOOL*)pkg;
    if (t) {
        if (t->thread) CloseHandle(t->thread);
        bink_free(t);
    }
}

