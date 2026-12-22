// ============================================================================
// test_simd_parity.cpp — Full-DLL frame hashes across binkw32.ini simd= tiers.
//
// Each simd mode needs its own DLL load so DllMain reads a binkw32.ini for
// that mode and the SIMD probes start uncached. The test copies the built
// binkw32.dll into a unique temp directory per mode, writes the ini, loads
// that copy, and hashes decoded frames the same way tools/compare/golden_hash.c
// does. All simd tiers must produce identical hashes for the same file and
// deblocking setting.
// ============================================================================

#include <gtest/gtest.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../include/binkw32.h"

#ifndef BINK_TEST_FIXTURE_DIR
#define BINK_TEST_FIXTURE_DIR ""
#endif
#ifndef BINK_TEST_THIRD_PARTY_DIR
#define BINK_TEST_THIRD_PARTY_DIR ""
#endif

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef void  (__stdcall *PFN_NextFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef void  (__stdcall *PFN_Summary)(void*, BINKSUMMARY*);

static unsigned long long SimdFnv1a(const void* data, size_t len, unsigned long long h) {
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

// Decode `maxFrames` frames through the loaded DLL and fold the same bytes as
// golden_hash.c: dimensions, then each zeroed-then-blitted buffer plus index.
static int DecodeHash(HMODULE mod, const char* file, int surface, int bpp,
                      int maxFrames, unsigned long long* outHash) {
    PFN_Open fn_open = (PFN_Open)GetProcAddress(mod, "_BinkOpen@8");
    PFN_Close fn_close = (PFN_Close)GetProcAddress(mod, "_BinkClose@4");
    PFN_DoFrame fn_do = (PFN_DoFrame)GetProcAddress(mod, "_BinkDoFrame@4");
    PFN_NextFrame fn_next = (PFN_NextFrame)GetProcAddress(mod, "_BinkNextFrame@4");
    PFN_Copy fn_copy = (PFN_Copy)GetProcAddress(mod, "_BinkCopyToBuffer@28");
    PFN_Summary fn_summary = (PFN_Summary)GetProcAddress(mod, "_BinkGetSummary@8");
    if (!fn_open || !fn_close || !fn_do || !fn_next || !fn_copy || !fn_summary)
        return 1;

    void* b = fn_open(file, 0);
    if (!b) return 2;

    BINKSUMMARY summary;
    memset(&summary, 0, sizeof(summary));
    fn_summary(b, &summary);
    int w = summary.Width;
    int h = summary.Height;
    u32 frames = (u32)summary.TotalFrames;
    if (w <= 0 || h <= 0 || frames == 0) {
        fn_close(b);
        return 3;
    }
    if ((u32)maxFrames > 0 && (u32)maxFrames < frames) frames = (u32)maxFrames;

    int pitch = (w * bpp + 15) & ~15;
    unsigned char* buf = (unsigned char*)calloc(1, (size_t)pitch * (size_t)h);
    if (!buf) {
        fn_close(b);
        return 4;
    }

    unsigned long long hash = 0xcbf29ce484222325ULL;
    u32 dims[3] = { (u32)w, (u32)h, frames };
    hash = SimdFnv1a(dims, sizeof(dims), hash);

    int rc = 0;
    for (u32 i = 0; i < frames; i++) {
        if (fn_do(b) != 0) {
            rc = 5;
            break;
        }
        memset(buf, 0, (size_t)pitch * (size_t)h);
        fn_copy(b, buf, pitch, h, 0, 0, surface);
        hash = SimdFnv1a(buf, (size_t)pitch * (size_t)h, hash);
        hash = SimdFnv1a(&i, sizeof(i), hash);
        fn_next(b);
    }

    free(buf);
    fn_close(b);
    if (rc == 0) *outHash = hash;
    return rc;
}

// Copy the test-directory binkw32.dll into a fresh temp folder with a matching
// binkw32.ini, load it, hash one decode, then unload and remove the folder.
static int HashWithMode(const char* file, int surface, int bpp, int maxFrames,
                        int deblocking, const char* simd,
                        unsigned long long* outHash) {
    char exePath[MAX_PATH];
    if (!GetModuleFileNameA(NULL, exePath, MAX_PATH)) return 10;
    char* slash = strrchr(exePath, '\\');
    if (!slash) return 10;
    strcpy(slash + 1, "binkw32.dll");
    const char* srcDll = exePath;

    char tempBase[MAX_PATH];
    if (!GetTempPathA(MAX_PATH, tempBase)) return 11;

    static volatile LONG counter = 0;
    char dir[MAX_PATH];
    BOOL made = FALSE;
    for (int attempt = 0; attempt < 100 && !made; attempt++) {
        LONG n = InterlockedIncrement(&counter);
        snprintf(dir, sizeof(dir), "%sopenbinkw32_simd_%lu_%ld",
                 tempBase, GetCurrentProcessId(), n);
        made = CreateDirectoryA(dir, NULL);
    }
    if (!made) return 12;

    char dllPath[MAX_PATH], iniPath[MAX_PATH];
    snprintf(dllPath, sizeof(dllPath), "%s\\binkw32.dll", dir);
    snprintf(iniPath, sizeof(iniPath), "%s\\binkw32.ini", dir);

    int rc = 0;
    HMODULE mod = NULL;
    if (!CopyFileA(srcDll, dllPath, FALSE)) {
        rc = 13;
    } else {
        FILE* f = fopen(iniPath, "w");
        if (!f) {
            rc = 14;
        } else {
            fprintf(f, "[openbinkw32]\ndeblocking=%d\nsimd=%s\n", deblocking, simd);
            fclose(f);
            mod = LoadLibraryA(dllPath);
            if (!mod) rc = 15;
        }
    }

    if (rc == 0) rc = DecodeHash(mod, file, surface, bpp, maxFrames, outHash);

    if (mod) FreeLibrary(mod);
    DeleteFileA(iniPath);
    DeleteFileA(dllPath);
    RemoveDirectoryA(dir);
    return rc;
}

// expected[0] = deblocking=0 hash, expected[1] = deblocking=1 hash.
// Values match tools/compare/golden_hash.c on surface 565 for these frame
// counts; pin them so all SIMD tiers drifting together is also a failure.
static void ExpectSimdParity(const char* dir, const char* name, int maxFrames,
                             const unsigned long long expected[2]) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* probe = fopen(path, "rb");
    if (!probe) GTEST_SKIP() << "fixture missing at " << path;
    fclose(probe);

    static const char* modes[] = { "auto", "sse2", "sse41", "off" };
    for (int deblocking = 0; deblocking <= 1; deblocking++) {
        unsigned long long hashes[4] = { 0, 0, 0, 0 };
        for (int m = 0; m < 4; m++) {
            int rc = HashWithMode(path, BINKSURFACE565, 2, maxFrames,
                                  deblocking, modes[m], &hashes[m]);
            ASSERT_EQ(rc, 0) << name << " deblocking=" << deblocking
                             << " simd=" << modes[m];
        }
        EXPECT_EQ(hashes[0], expected[deblocking])
            << name << " deblocking=" << deblocking
            << " auto=0x" << std::hex << hashes[0]
            << " expected=0x" << expected[deblocking];
        for (int m = 1; m < 4; m++) {
            EXPECT_EQ(hashes[0], hashes[m])
                << name << " deblocking=" << deblocking
                << " auto=0x" << std::hex << hashes[0]
                << " " << modes[m] << "=0x" << hashes[m];
        }
    }
}

TEST(SimdParity, Ra2HashMatchesAcrossSimdTiers) {
    static const unsigned long long expected[2] = {
        0xDEEAA4E0B786AC54ULL,  // deblocking=0
        0xC23F8EE6CF559D00ULL,  // deblocking=1
    };
    ExpectSimdParity(BINK_TEST_FIXTURE_DIR, "ra2.bik", 60, expected);
}

TEST(SimdParity, YuriMovieHashMatchesAcrossSimdTiers) {
    static const unsigned long long expected[2] = {
        0xF6F75EC2AFD36853ULL,  // deblocking=0
        0xF6F75EC2AFD36853ULL,  // deblocking=1 (same on these 30 frames)
    };
    ExpectSimdParity(BINK_TEST_THIRD_PARTY_DIR, "yuri_movie.bik", 30, expected);
}
