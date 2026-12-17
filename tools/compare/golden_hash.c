/* ============================================================================
   golden_hash.c - re-derive a golden-frame hash of tests/test_golden_frames.cpp
   from any binkw32 build.

   The unit test hard-codes 64-bit FNV-1a hashes produced by the original
   binkw32 1.0q DLL (the reference tools/compare/cmp8.c compares against). This
   tool recomputes the exact same value - same fixture, same per-frame loop,
   same pitch and byte order - through a DLL given on the command line:

       golden_hash <dll> <file.bik> [surface] [frames]

   surface defaults to 10; frames defaults to all frames. Run it once per
   surface, and once per DLL, and compare the printed hashes:

       golden_hash build/bin/Release/binkw32.dll tests/fixtures/bik_gray_flag.bik 10
       golden_hash I:/Git/Proxy_Bink32w/Real/binkw32_1.0q.dll tests/fixtures/bik_gray_flag.bik 10
       ... and again with surface 3 for the 32-bit hash.
       golden_hash build/bin/Release/binkw32.dll tests/fixtures/ra2.bik 10 60

   ONE DECODE PER PROCESS IS REQUIRED. The orig 1.0q DLL carries state between
   sessions inside a process: decoding the same file a second time differs from
   the first (on bik_gray_flag.bik, frames 10-11 by a few hundred bytes), so a
   tool that hashed two surfaces in one run would report a bogus mismatch on
   the second one. Our DLL has no such carry-over, and the unit test - which
   decodes 565 then 32 in one process - matches the orig's first-decode values.

   The proprietary DLL is only needed at run time, never at build time.
   ============================================================================ */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef void  (__stdcall *PFN_NextFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef void  (__stdcall *PFN_Summary)(void*, int*);

typedef struct {
    HMODULE         mod;
    PFN_Open        open;
    PFN_Close       close;
    PFN_DoFrame     do_frame;
    PFN_NextFrame   next_frame;
    PFN_Copy        copy;
    PFN_Summary     summary;
} BINK_API;

/* Byte width per BinkCopyToBuffer surface; -1 for formats whose pitch does
   not follow the packed width (P8 has no blit, YV12 is planar). */
static int bpp_for_surface(int sf) {
    if (sf == 1 || sf == 2) return 3;                   /* 24, 24R */
    if (sf >= 3 && sf <= 6) return 4;                   /* 32 family */
    if (sf >= 7 && sf <= 14) return 2;                  /* 16-bit, YUY2, UYVY */
    return -1;
}

/* FNV-1a 64-bit, identical to GoldenFnv1a() in the unit test. */
static unsigned long long fnv1a(const void* data, size_t len, unsigned long long h) {
    const unsigned char* p = (const unsigned char*)data;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

static int load_api(const char* path, BINK_API* api) {
    memset(api, 0, sizeof(*api));
    api->mod = LoadLibraryA(path);
    if (!api->mod) { printf("LoadLibrary failed: %s\n", path); return 0; }
    api->open       = (PFN_Open)GetProcAddress(api->mod, "_BinkOpen@8");
    api->close      = (PFN_Close)GetProcAddress(api->mod, "_BinkClose@4");
    api->do_frame   = (PFN_DoFrame)GetProcAddress(api->mod, "_BinkDoFrame@4");
    api->next_frame = (PFN_NextFrame)GetProcAddress(api->mod, "_BinkNextFrame@4");
    api->copy       = (PFN_Copy)GetProcAddress(api->mod, "_BinkCopyToBuffer@28");
    api->summary    = (PFN_Summary)GetProcAddress(api->mod, "_BinkGetSummary@8");
    if (!api->open || !api->close || !api->do_frame || !api->next_frame ||
        !api->copy || !api->summary) {
        printf("missing export in %s\n", path);
        FreeLibrary(api->mod);
        memset(api, 0, sizeof(*api));
        return 0;
    }
    return 1;
}

/* Decode the selected frames, folding each zeroed-then-blitted buffer plus the
   frame index, exactly as RunGolden() does: the value only matches if every frame
   is reproduced byte for byte, including regions nobody blitted (they read as
   zero because the buffer is cleared first). Prints the hash, returns 1 on
   success; on any failure the buffer and the Bink handle are released. */
static int hash_frames(const BINK_API* api, const char* file, int sf, int bpp, int limit) {
    int info[31];                        /* BINKSUMMARY: 31 s32 fields */
    unsigned w, h, frames, i, dims[3];
    unsigned long long hash = 0xcbf29ce484222325ULL;
    unsigned char* buf;
    int pitch;
    void* b;

    memset(info, 0, sizeof(info));
    b = api->open(file, 0);
    if (!b) { printf("BinkOpen failed: %s\n", file); return 0; }
    api->summary(b, info);
    w = (unsigned)info[0];
    h = (unsigned)info[1];
    frames = (unsigned)info[8];
    if (!w || !h || !frames) {
        printf("bad summary %ux%u frames=%u\n", w, h, frames);
        api->close(b);
        return 0;
    }
    if (limit > 0 && (unsigned)limit < frames) frames = (unsigned)limit;

    pitch = (int)((w * (unsigned)bpp + 15u) & ~15u);
    buf = (unsigned char*)calloc(1, (size_t)pitch * h);
    if (!buf) { printf("oom\n"); api->close(b); return 0; }

    dims[0] = w; dims[1] = h; dims[2] = frames;
    hash = fnv1a(dims, sizeof(dims), hash);

    for (i = 0; i < frames; i++) {
        if (api->do_frame(b) != 0) {
            printf("BinkDoFrame failed at frame %u\n", i);
            free(buf);
            api->close(b);
            return 0;
        }
        memset(buf, 0, (size_t)pitch * h);
        api->copy(b, buf, pitch, (int)h, 0, 0, sf);
        hash = fnv1a(buf, (size_t)pitch * h, hash);
        hash = fnv1a(&i, sizeof(i), hash);
        api->next_frame(b);
    }

    free(buf);
    api->close(b);
    printf("surf=%d %ux%u frames=%d pitch=%d hash=0x%016llX\n",
           sf, w, h, frames, pitch, hash);
    return 1;
}

int main(int argc, char** argv) {
    int sf = 10, bpp, ok, limit = 0;
    BINK_API api;

    if (argc < 3) {
        printf("usage: golden_hash <dll> <file.bik> [surface] [frames]\n");
        return 2;
    }
    if (argc > 3) sf = atoi(argv[3]);
    if (argc > 4) limit = atoi(argv[4]);
    bpp = bpp_for_surface(sf);
    if (bpp < 0) {
        printf("surface %d has no packed 1/2/3/4-byte pitch\n", sf);
        return 2;
    }
    if (!load_api(argv[1], &api)) return 1;
    ok = hash_frames(&api, argv[2], sf, bpp, limit);
    FreeLibrary(api.mod);
    return ok ? 0 : 1;
}
