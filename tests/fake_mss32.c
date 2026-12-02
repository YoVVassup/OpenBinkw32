// ============================================================================
// fake_mss32.c — stand-in MSS32.DLL for the Miles loader tests
//
// binkw32's BinkOpenMiles (orig 10028F90) does LoadLibraryA("MSS32.DLL") and
// resolves 23 stdcall _AIL_* entry points BY DECORATED NAME (orig issues 25
// GetProcAddress calls — set_sample_user_data@12 and sample_buffer_info@20
// are each requested twice). This DLL implements the whole set over the
// queryable FakeMss state block so test_audio_output.cpp can drive the
// loader, the DEVOPEN (orig 10029200) and all eight vtable slots without a
// real Miles install. It is built as MSS32.DLL next to the API test exe,
// where LoadLibraryA's application-directory-first search finds it.
//
// __declspec(dllexport) on a __stdcall function exports the DECORATED name
// (e.g. _AIL_sample_buffer_ready@4) — the exact string the loader asks for —
// so the C identifiers below carry no leading underscore of their own.
// ============================================================================

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "fake_mss32.h"

#define MSS __declspec(dllexport)

static FakeMss g;

MSS FakeMss* __stdcall fake_mss_getState(void) {
    return &g;
}

MSS int __stdcall AIL_minimum_sample_buffer_size(void* driver, unsigned rate, int fmt) {
    (void)driver;
    g.minBufCalls++;
    g.minBufRate = rate;
    g.minBufFmt = fmt;
    return (int)g.minBufRet;
}

MSS void* __stdcall AIL_allocate_sample_handle(void* driver) {
    g.allocDriver = driver;
    return driver;              // opaque handle: orig never dereferences it
}

MSS void __stdcall AIL_init_sample(void* handle) {
    (void)handle;
    g.initCalls++;
}

MSS void __stdcall AIL_stop_sample(void* handle) {
    (void)handle;
    g.stopCalls++;
}

MSS void __stdcall AIL_resume_sample(void* handle) {
    (void)handle;
    g.resumeCalls++;
}

MSS void __stdcall AIL_set_sample_type(void* handle, int fmt, int initial) {
    (void)handle;
    g.setTypeFmt = fmt;
    g.setType16 = initial;
}

MSS void __stdcall AIL_set_sample_playback_rate(void* handle, int hz) {
    (void)handle;
    g.setRateHz = (unsigned)hz;
}

MSS void __stdcall AIL_set_sample_user_data(void* handle, int index, int value) {
    (void)handle;
    g.udSample = handle;
    g.udIndex = index;
    g.udValue = (void*)(intptr_t)value;
}

MSS void __stdcall AIL_set_sample_volume(void* handle, int vol) {
    (void)handle;
    g.volArg = vol;
}

MSS void __stdcall AIL_set_sample_pan(void* handle, int pan) {
    (void)handle;
    g.panArg = pan;
}

MSS void __stdcall AIL_serve(void) {
    g.serveCalls++;
}

MSS int __stdcall AIL_sample_buffer_ready(void* handle) {
    (void)handle;
    return g.bufReadyRet;
}

MSS int __stdcall AIL_load_sample_buffer(void* handle, int idx, void* ptr, unsigned bytes) {
    (void)handle;
    g.loadCalls++;
    g.loadIdx = idx;
    g.loadPtr = ptr;
    g.loadBytes = bytes;
    if (ptr && g.loadSnapTotal < (int)sizeof(g.loadSnap)) {
        unsigned room = (unsigned)sizeof(g.loadSnap) - (unsigned)g.loadSnapTotal;
        unsigned n = bytes < room ? bytes : room;
        memcpy(g.loadSnap + g.loadSnapTotal, ptr, n);
        g.loadSnapTotal += (int)n;
    }
    return 1;
}

MSS void __stdcall AIL_end_sample(void* handle) {
    (void)handle;
    g.endCalls++;
}

MSS void __stdcall AIL_release_sample_handle(void* handle) {
    (void)handle;
    g.releaseCalls++;
}

MSS int __stdcall AIL_sample_status(void* handle) {
    (void)handle;
    return 0;                   // STOPPED
}

MSS int __stdcall AIL_sample_buffer_info(void* handle, int* pos, int* size,
                                         int* bufnum, int* bytes) {
    (void)handle;
    g.bufInfoCalls++;
    if (pos)    *pos = 0;
    if (size)   *size = 0;
    if (bufnum) *bufnum = 0;
    if (bytes)  *bytes = 0;
    return g.bufInfoRet;
}

MSS void* __stdcall AIL_mem_alloc_lock(unsigned bytes) {
    g.memAllocBytes = bytes;
    if (g.memAllocRetNull) return NULL;   // scripted OOM for the devopen path
    return malloc(bytes);
}

MSS void __stdcall AIL_mem_free_lock(void* ptr) {
    g.freeCalls++;
    free(ptr);
}

MSS int __stdcall AIL_get_preference(int pref) {
    (void)pref;
    return 0;
}

MSS int __stdcall AIL_sample_user_data(void* handle, int index) {
    (void)handle;
    (void)index;
    return (int)(intptr_t)g.udValue;
}

MSS void __stdcall AIL_register_EOB_callback(void* handle, void (__stdcall* cb)(void*)) {
    g.eobSample = handle;
    g.eobCb = cb;
}

#ifndef FAKE_MSS_NO_LATENCY
MSS int __stdcall AIL_digital_latency(void* driver) {
    (void)driver;
    return g.latencyRet;
}
#endif
