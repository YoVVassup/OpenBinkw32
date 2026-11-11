// ============================================================================
// test_miles_nolat.cpp — Miles loader against MSS32.DLL WITHOUT
// _AIL_digital_latency@4
//
// binkw32 latches g_mssModule and every resolved _AIL_* entry point for the
// life of the process (binkw32.c:1603-1665), so the full fake MSS32 the API
// tests use permanently fills g_mss.digLatency in that process. The
// missing-export fallback (1663-1664) and the 64ms latency stub (1535-1538)
// therefore need their own process: this binary, its own MSS32 build
// (fake_mss32.c built with FAKE_MSS_NO_LATENCY) and its own binkw32.dll copy
// — all three live in build/tests/nolat/.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include "../include/binkw32.h"
#include "fake_mss32.h"

namespace {

typedef void* (__stdcall* pfn_devopen)(void*);
typedef s32 (__stdcall* pfn_devopen6)(void*, u32, u32, u32, u32, void*);
typedef s32 (__stdcall* pfn_slot_close)(void*);
typedef FakeMss* (__stdcall* pfn_getState)(void);

HMODULE LoadBinkDll() {
    static HMODULE h = LoadLibraryA("binkw32.dll");
    return h;
}

template <typename T>
T Resolve(const char* name) {
    T fn = (T)GetProcAddress(LoadBinkDll(), name);
    EXPECT_NE(fn, (T)NULL) << "missing export " << name;
    return fn;
}

} // namespace

// bink_miles_factory finds no _AIL_digital_latency@4 and latches
// bink_miles_latencyStub (binkw32.c:1663-1664); DEVOPEN then stores the
// stub's 64ms at +0x2C (1574 -> 1535-1538).
TEST(MilesNoLatency, MissingDigitalLatencyLatches64msStub) {
    pfn_devopen openMiles = Resolve<pfn_devopen>("_BinkOpenMiles@4");
    ASSERT_NE(openMiles, (pfn_devopen)NULL);
    void* devopen = openMiles((void*)1); // non-null fake HDIGDRIVER
    ASSERT_NE(devopen, (void*)NULL);

    HMODULE mss = GetModuleHandleA("MSS32.DLL");
    ASSERT_NE(mss, (HMODULE)NULL) << "fake MSS32 must be loaded by the factory";
    EXPECT_EQ(GetProcAddress(mss, "_AIL_digital_latency@4"), (FARPROC)NULL)
        << "this MSS32 build must not export the latency entry";
    pfn_getState getState =
        (pfn_getState)GetProcAddress(mss, "_fake_mss_getState@0");
    ASSERT_NE(getState, (pfn_getState)NULL);
    FakeMss* st = getState();
    ASSERT_NE(st, (FakeMss*)NULL);
    st->minBufRet = 8820; // realistic 100ms stereo-16 input before ALIGN16

    alignas(16) unsigned char dev[0xBC];
    ASSERT_EQ(((pfn_devopen6)devopen)(dev, 44100, 16, 2, 0, NULL), 1);
    EXPECT_EQ(*(u32*)(dev + 0x2C), 64u) << "latencyMs from the 64ms stub (1535-1538)";
    EXPECT_EQ(*(u32*)(dev + 0x4C), 8832u) << "ALIGN16(minBufRet)";
    EXPECT_EQ(st->minBufCalls, 1);
    EXPECT_EQ(st->allocDriver, (void*)1) << "sample allocated for the fake HDIGDRIVER";

    pfn_slot_close close = *(pfn_slot_close*)(dev + 0x1C);
    ASSERT_NE(close, (pfn_slot_close)NULL);
    EXPECT_EQ(close(dev), 0);
    EXPECT_EQ(st->freeCalls, 1);
    EXPECT_EQ(st->releaseCalls, 1);
}
