// ============================================================================
// test_util.cpp — Tests for the internal BinkUtil* helpers (binkw32.c:2441-2449)
//
// These are NOT in exports.def — BINKAPI expands to plain __stdcall, so the
// .def file is the entire export list of the DLL. They therefore cannot be
// reached through GetProcAddress the way test_stubs.cpp reaches the exported
// stubs; instead they are called directly, because the unit-test binary links
// binkw32.c (tests/CMakeLists.txt, UNIT_TEST_IMPL_SOURCES).
//
// The contract is deliberately thin: everything must tolerate NULL, the mutex
// calls are thin wrappers over the Win32 mutex API, and the allocator round
// trips through the same bink_malloc/bink_free pair the rest of the code uses.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../include/binkw32.h"
#include "../include/bink_log.h"
#include "../include/bink_audio_pending.h"

// ============================================================================
// bink_log_init (binkw32.c:532) — two branches: bail out when a log file is
// already open, otherwise honour the BINK_LOG environment variable. The log
// global is an extern FILE*, so both branches can be driven directly instead
// of depending on test order.
// ============================================================================

TEST(BinkLog, InitStaysOffWhenTheEnvVarIsUnset) {
    FILE* savedLog = g_binkLog;
    char savedEnv[8];
    DWORD hadEnv = GetEnvironmentVariableA("BINK_LOG", savedEnv, sizeof(savedEnv));

    SetEnvironmentVariableA("BINK_LOG", NULL);
    g_binkLog = NULL;
    bink_log_init();
    EXPECT_EQ(g_binkLog, (FILE*)NULL)
        << "logging is off unless BINK_LOG is set to something other than 0";

    g_binkLog = savedLog;
    if (hadEnv)
        SetEnvironmentVariableA("BINK_LOG", savedEnv);
    else
        SetEnvironmentVariableA("BINK_LOG", NULL);
}

TEST(BinkLog, InitReturnsEarlyWhenALogIsAlreadyOpen) {
    FILE* savedLog = g_binkLog;
    FILE* openLog = tmpfile();
    ASSERT_NE(openLog, (FILE*)NULL);

    g_binkLog = openLog;
    bink_log_init();   // must not reopen or replace the open log
    EXPECT_EQ(g_binkLog, openLog);

    g_binkLog = savedLog;
    fclose(openLog);
}

TEST(BinkUtil, CPUsReportsAtLeastOne) {
    // binkw32.c:2441 hardcodes 1; the value is only ever used as an upper
    // bound for thread counts, so >= 1 is the actual requirement.
    EXPECT_GE(BinkUtilCPUs(), 1);
}

TEST(BinkUtil, MallocFreeRoundTrip) {
    void* ptr = BinkUtilMalloc(1024);
    ASSERT_NE(ptr, (void*)NULL);
    memset(ptr, 0x5A, 1024);
    EXPECT_EQ(((unsigned char*)ptr)[0], 0x5A);
    EXPECT_EQ(((unsigned char*)ptr)[1023], 0x5A);
    BinkUtilFree(ptr);
}

TEST(BinkUtil, MallocZeroSizeDoesNotCrash) {
    void* ptr = BinkUtilMalloc(0);
    BinkUtilFree(ptr);   // free(NULL) must be safe too
    SUCCEED();
}

TEST(BinkUtil, FreeNullIsSafe) {
    BinkUtilFree(NULL);
    SUCCEED();
}

TEST(BinkUtil, MutexCreateLockUnlockDestroy) {
    void* mutex = BinkUtilMutexCreate();
    ASSERT_NE(mutex, (void*)NULL);

    // Win32 mutexes are recursive, so a second lock on the same thread must
    // return immediately rather than deadlock.
    BinkUtilMutexLock(mutex);
    BinkUtilMutexLock(mutex);
    BinkUtilMutexUnlock(mutex);
    BinkUtilMutexUnlock(mutex);

    BinkUtilMutexDestroy(mutex);
    SUCCEED();
}

TEST(BinkUtil, MutexLockTimeOutReturnsImmediately) {
    void* mutex = BinkUtilMutexCreate();
    ASSERT_NE(mutex, (void*)NULL);
    BinkUtilMutexLockTimeOut(mutex, 10);
    BinkUtilMutexUnlock(mutex);
    BinkUtilMutexDestroy(mutex);
    SUCCEED();
}

TEST(BinkUtil, NullMutexIsIgnoredByEveryEntry) {
    BinkUtilMutexLock(NULL);
    BinkUtilMutexLockTimeOut(NULL, 10);
    BinkUtilMutexUnlock(NULL);
    BinkUtilMutexDestroy(NULL);
    SUCCEED();
}

// Pending audio accessors (binkw32.c) — direct calls keep these one-line
// helpers covered by the unit leg.
TEST(PendingAudioAccessors, RoundTrip) {
    s16* p = (s16*)0x1234;
    bink_pending_audio_set(p);
    EXPECT_EQ(bink_pending_audio_get(), p);
    bink_pending_audio_cap_set(7);
    EXPECT_EQ(bink_pending_audio_cap_get(), 7);
    bink_pending_audio_channels_set(2);
    EXPECT_EQ(bink_pending_audio_channels_get(), 2);
    bink_pending_audio_write_set(5);
    EXPECT_EQ(bink_pending_audio_write_get(), 5u);
    bink_pending_audio_read_set(3);
    EXPECT_EQ(bink_pending_audio_read_get(), 3u);
    bink_pending_audio_set(NULL);
    bink_pending_audio_cap_set(0);
    bink_pending_audio_channels_set(0);
    bink_pending_audio_write_set(0);
    bink_pending_audio_read_set(0);
}
