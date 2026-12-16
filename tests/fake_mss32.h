#pragma once

// ============================================================================
// fake_mss32.h — shared state block between the fake MSS32.DLL fixture
// (tests/fake_mss32.c) and the API tests that drive it through binkw32's
// Miles loader (BinkOpenMiles / orig 10028F90).
//
// The struct is static storage inside the DLL and therefore zero-initialized:
// return values the tests care about (minBufRet, latencyRet, bufInfoRet,
// bufReadyRet) are scripted by the test BEFORE each DEVOPEN / vtable call.
// The test reaches this block via the DLL's _fake_mss_getState@0 export.
// ============================================================================

typedef struct FakeMss {
    void* allocDriver;      // driver arg of the last _AIL_allocate_sample_handle
    unsigned minBufRate;    // rate arg of the last _AIL_minimum_sample_buffer_size
    int minBufFmt;          // format arg of that call (DIG_MONO_8..DIG_STEREO_16)
    int minBufCalls;
    unsigned minBufRet;     // scripted return (bytes, before orig's ALIGN16)
    int initCalls;          // _AIL_init_sample hits
    int stopCalls;          // _AIL_stop_sample hits
    int resumeCalls;        // _AIL_resume_sample hits
    int setTypeFmt;         // _AIL_set_sample_type format arg
    int setType16;          // _AIL_set_sample_type initial-data arg (0/1)
    unsigned setRateHz;     // _AIL_set_sample_playback_rate arg
    int volArg;             // last _AIL_set_sample_volume value
    int panArg;             // last _AIL_set_sample_pan value
    void* udSample;         // _AIL_set_sample_user_data: (sample, index, value)
    int udIndex;
    void* udValue;
    int loadCalls;          // _AIL_load_sample_buffer: (sample, idx, ptr, bytes)
    int loadIdx;
    void* loadPtr;
    unsigned loadBytes;
    void* eobSample;        // _AIL_register_EOB_callback: (sample, callback)
    void (__stdcall* eobCb)(void*);
    int bufReadyRet;        // scripted _AIL_sample_buffer_ready return
    int bufInfoCalls;       // _AIL_sample_buffer_info hits
    int bufInfoRet;         // scripted return (nonzero = "buffers moving")
    int freeCalls;          // _AIL_mem_free_lock hits
    int releaseCalls;       // _AIL_release_sample_handle hits
    unsigned memAllocBytes; // size requested of _AIL_mem_alloc_lock
    int memAllocRetNull;    // scripted: _AIL_mem_alloc_lock returns NULL
    int latencyRet;         // scripted _AIL_digital_latency return
    int serveCalls;         // resolved by orig but never called
    int endCalls;           // resolved by orig but never called

    // Drain-path capture (test_miles_audio.cpp): every byte
    // _AIL_load_sample_buffer was handed, appended in call order.
    int loadSnapTotal;               // bytes appended to loadSnap
    unsigned char loadSnap[262144];  // first 256 KiB of it
} FakeMss;
