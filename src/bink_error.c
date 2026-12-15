// ============================================================================
// bink_error.c — error string handling
// ============================================================================

#include "binkw32.h"
#include <string.h>

extern const char* g_lastFunc;
extern int g_lastOrd;
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; } while(0)

/* Process-wide, single buffer: BinkGetError/BinkSetError are not thread-safe
 * and the returned pointer stays valid only until the next BinkSetError call.
 * Matches the original DLL, which keeps one error string per process. */
static char g_errorString[256] = "";

s32 __stdcall BinkGetError(void) {
    LOG_ORD(21);
    return (s32)g_errorString;
}

void __stdcall BinkSetError(const char* error) {
    LOG_ORD(42);
    if (error) {
        strncpy_s(g_errorString, sizeof(g_errorString), error, _TRUNCATE);
    } else {
        g_errorString[0] = '\0';
    }
}

const char* __stdcall BinkGetErrorString(void) {
    return g_errorString;
}

