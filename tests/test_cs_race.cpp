// ============================================================================
// test_cs_race.cpp — first-touch race for audio_cs_enter's wait branch
//
// binkw32.c:66-74 hands the process-wide pending-ring CS a three-state
// latch: 0 uninit, 1 initializing, 2 ready. The else at :71/:72 (the
// `while (g_audioCSState != 2) Sleep(0);` wait) only ever executes when a
// thread reads state != 2 at :67, then LOSES the 0->1 CAS at :68 because
// another thread won it and has not yet stored 2 at :70. That window exists
// exactly once per process — after the winner's Exchange the state stays 2
// forever (nothing ever calls DeleteCriticalSection) — so the attempt has
// to happen before anything else in the process touches the CS. Hence the
// whole binary: install waveOut, open one gated handle (device up,
// playingtracks == 1), pre-spin K workers on a go flag so they are all
// burning a core before the release, then drop them together onto
// BinkSetSoundOnOff(handle, 0).
//
// Every worker runs wo_setOnOff(dev, 0) -> bink_audio_output_close ->
// audio_cs_enter at :179. The first one in wins the CAS and initializes;
// the rest lose into :72 (they passed :67 while state was still 0 or 1).
// Teardown stays safe under contention: output_close re-checks g_waveOut
// under the CS at :180 and bails before touching winmm, and the worker that
// closes the device clears dev->open only after output_close returns —
// later workers just see mode 0 with dev->open already 0.
//
// No coverage assertion: the race window is a few hundred nanoseconds, so
// the test only guarantees a fair attempt. The coverage gate loops this
// binary until binkw32.c:72 reports executed.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <mmsystem.h>
#include <thread>
#include <vector>
#include "../include/binkw32.h"

namespace {

volatile LONG g_ready = 0;
volatile LONG g_go = 0;

HBINK OpenGatedBik() {
    const char* path = BINK_TEST_DATA_DIR "/ra2mdre00.bik";
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return NULL;
    return BinkOpen(path, 0);
}

TEST(CsRace, ConcurrentSoundOnOffLosesFirstInitCas) {
    if (waveOutGetNumDevs() == 0)
        GTEST_SKIP() << "no waveOut device on this host";

    // Fresh process: count == 0, so the one-way latch accepts waveOut. The
    // factory itself only hands back the DEVOPEN — no device, no CS.
    ASSERT_EQ(BinkSetSoundSystem((void*)BinkOpenWaveOut, 0), 1);

    HBINK b = OpenGatedBik();
    ASSERT_NE(b, (HBINK)NULL) << "ra2mdre00.bik not present or not openable";
    ASSERT_EQ(((u32*)b)[560 / 4], 1u) << "gated track must have opened the device";
    ASSERT_EQ(((s32*)b)[492 / 4], 0) << "playingtrack must be the gated index";

    DWORD cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    int kThreads = (int)((cpus > 17) ? 16 : (cpus - 1));
    if (kThreads < 2) {
        BinkClose(b);
        GTEST_SKIP() << "needs at least 2 logical processors for the race";
    }

    std::vector<std::thread> workers;
    workers.reserve((size_t)kThreads);
    for (int i = 0; i < kThreads; i++) {
        workers.emplace_back([b]() {
            InterlockedIncrement(&g_ready);
            while (InterlockedCompareExchange(&g_go, 0, 0) == 0) {
                // pure spin: a yield here would deschedule the worker and
                // widen the wake-up jitter past the InitializeCriticalSection
                // window the test is trying to hit
            }
            BinkSetSoundOnOff(b, 0);
        });
    }

    while (InterlockedCompareExchange(&g_ready, 0, 0) != kThreads)
        Sleep(1);
    Sleep(20);                       // let every worker reach the go-spin
    InterlockedExchange(&g_go, 1);

    for (auto& t : workers) t.join();

    // Whoever won the CAS ran output_close to completion before its
    // wo_setOnOff observed dev->open == 0; the losers either bailed at the
    // :180 recheck or no-op'd the already-closed device.
    BINKDEV* dev = (BINKDEV*)((u8*)b + BINK_DEV_OFFSET);
    EXPECT_EQ(dev->open, 0u) << "the off path never ran on any worker";

    BinkClose(b);
}

}  // namespace
