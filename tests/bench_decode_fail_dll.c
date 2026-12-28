// Fake binkw32 DLL for bench_decode tests.
//
// BinkOpen/BinkDoFrame succeed and BinkGetSummary reports a small stream.
// BinkCopyToBuffer returns 1, which means "frame skipped, no blit". The
// benchmark must print an error and exit with a non-zero code on that path.
// Export names are in bench_decode_fail_dll.def.

#include <string.h>

static int g_fakeHandle;

void* __stdcall BinkOpen(const char* path, unsigned flags) {
    (void)path;
    (void)flags;
    return &g_fakeHandle;
}

void __stdcall BinkClose(void* bink) {
    (void)bink;
}

int __stdcall BinkDoFrame(void* bink) {
    (void)bink;
    return 0;
}

int __stdcall BinkNextFrame(void* bink) {
    (void)bink;
    return 0;
}

int __stdcall BinkCopyToBuffer(void* bink, void* buffer, int pitch,
    int height, int x, int y, int flags) {
    (void)bink;
    (void)buffer;
    (void)pitch;
    (void)height;
    (void)x;
    (void)y;
    (void)flags;
    return 1;
}

void __stdcall BinkGetSummary(void* bink, void* summary) {
    unsigned* s = (unsigned*)summary;
    (void)bink;
    memset(summary, 0, 512);
    s[0] = 16;   // width
    s[1] = 16;   // height
    s[8] = 5;    // total frames (offset 32)
}
