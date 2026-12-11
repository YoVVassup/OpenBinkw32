// ============================================================================
// bink_timer.c — high-resolution timer
// ============================================================================

#include "binkw32.h"
#include <windows.h>

// Timer — high-precision using QueryPerformanceCounter (matches original)
// ============================================================================

static LARGE_INTEGER g_perfFrequency = {0};
static LARGE_INTEGER g_perfStart = {0};
static int g_perfInitialized = 0;

s32 __stdcall RADTimerRead(void) {
    if (!g_perfInitialized) {
        g_perfInitialized = 1;
        if (!QueryPerformanceFrequency(&g_perfFrequency)) {
            g_perfFrequency.QuadPart = 0;
        } else {
            QueryPerformanceCounter(&g_perfStart);
        }
    }
    if (g_perfFrequency.QuadPart) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (s32)((1000ULL * (now.QuadPart - g_perfStart.QuadPart)) / g_perfFrequency.QuadPart);
    }
    return (s32)GetTickCount();
}
