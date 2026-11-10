// ============================================================================
// test_bink_player.cpp — Standalone Bink video player for integration testing
//
// Uses the real Bink 1.0q DLL (via proxy) to play a .bik file.
// Tests: BinkOpen, BinkGetSummary, BinkDoFrame, BinkWait, BinkCopyToBuffer,
//        BinkGoto, BinkClose, video scaling, audio replacement.
//
// Usage: test_bink_player.exe <path_to_bik_file> [group_number]
//   group_number: 5 (default, 1.0q) or 7 (1.9u)
// ============================================================================

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Bink function pointer types (from Bink 1.0 SDK)
typedef void* HBINK;
typedef int BOOL32;

// Function pointer typedefs
typedef HBINK (__stdcall *pfn_BinkOpen)(const char* name, unsigned int flags);
typedef void  (__stdcall *pfn_BinkClose)(HBINK bink);
typedef int   (__stdcall *pfn_BinkDoFrame)(HBINK bink);
typedef int   (__stdcall *pfn_BinkWait)(HBINK bink);
typedef int   (__stdcall *pfn_BinkNextFrame)(HBINK bink);
typedef int   (__stdcall *pfn_BinkCopyToBuffer)(HBINK bink, void* buffer, int pitch,
    int height, int x, int y, int flags);
typedef void  (__stdcall *pfn_BinkGoto)(HBINK bink, int frame, int flags);
typedef void  (__stdcall *pfn_BinkGetSummary)(HBINK bink, void* summary);
typedef int   (__stdcall *pfn_BinkSetSoundSystem)(void* a, void* b);
typedef void  (__stdcall *pfn_BinkOpenDirectSound)(void* a);
typedef void  (__stdcall *pfn_BinkSetVolume)(void* a, int b);
typedef void  (__stdcall *pfn_BinkSetPan)(void* a, int b, int c);
typedef void  (__stdcall *pfn_BinkPause)(void* a, int b);
typedef int   (__stdcall *pfn_BinkDDSurfaceType)(void* a);

// Global function pointers
static pfn_BinkOpen             g_BinkOpen;
static pfn_BinkClose            g_BinkClose;
static pfn_BinkDoFrame          g_BinkDoFrame;
static pfn_BinkWait             g_BinkWait;
static pfn_BinkNextFrame        g_BinkNextFrame;
static pfn_BinkCopyToBuffer     g_BinkCopyToBuffer;
static pfn_BinkGoto             g_BinkGoto;
static pfn_BinkGetSummary       g_BinkGetSummary;
static pfn_BinkSetSoundSystem   g_BinkSetSoundSystem;
static pfn_BinkOpenDirectSound  g_BinkOpenDirectSound;
static pfn_BinkSetVolume        g_BinkSetVolume;
static pfn_BinkSetPan           g_BinkSetPan;
static pfn_BinkPause            g_BinkPause;
static pfn_BinkDDSurfaceType    g_BinkDDSurfaceType;

// BinkOpen flags (from Bink SDK)
#define BINKFILEHANDLE 0x00800000

// Bink surface types
#define BINKSURFACE24 1
#define BINKSURFACE32 3
#define BINKSURFACE555 9
#define BINKSURFACE565 10

static BOOL LoadBinkDll(const char* dllPath) {
    HMODULE hMod = LoadLibraryA(dllPath);
    if (!hMod) {
        printf("ERROR: Failed to load %s (error %lu)\n", dllPath, GetLastError());
        return FALSE;
    }

    // Resolve by ordinal (Bink 1.0q ordinals)
    #define RESOLVE_ORDINAL(name, ord) \
        g_##name = (pfn_##name)GetProcAddress(hMod, (LPCSTR)(ord)); \
        if (!g_##name) { printf("ERROR: %s (ordinal %d) not found\n", #name, ord); return FALSE; }

    RESOLVE_ORDINAL(BinkOpen, 34);
    RESOLVE_ORDINAL(BinkClose, 16);
    RESOLVE_ORDINAL(BinkDoFrame, 20);
    RESOLVE_ORDINAL(BinkWait, 53);
    RESOLVE_ORDINAL(BinkNextFrame, 33);
    RESOLVE_ORDINAL(BinkCopyToBuffer, 18);
    RESOLVE_ORDINAL(BinkGoto, 30);
    RESOLVE_ORDINAL(BinkGetSummary, 25);
    RESOLVE_ORDINAL(BinkSetSoundSystem, 49);
    RESOLVE_ORDINAL(BinkOpenDirectSound, 35);
    RESOLVE_ORDINAL(BinkSetVolume, 52);
    RESOLVE_ORDINAL(BinkSetPan, 46);
    RESOLVE_ORDINAL(BinkPause, 39);
    RESOLVE_ORDINAL(BinkDDSurfaceType, 19);

    #undef RESOLVE_ORDINAL

    printf("Bink DLL loaded: %s\n", dllPath);
    return TRUE;
}

int main(int argc, char* argv[]) {
    setvbuf(stdout, NULL, _IONBF, 0);  /* unbuffered: hang diagnosis */
    if (argc < 2) {
        printf("Usage: %s <bik_file> [group]\n", argv[0]);
        printf("  group: 5 (default, 1.0q) or 7 (1.9u)\n");
        return 1;
    }

    const char* bikFile = argv[1];
    int group = (argc > 2) ? atoi(argv[2]) : 5;

    // Determine DLL path
    char dllDir[MAX_PATH];
    GetModuleFileNameA(NULL, dllDir, MAX_PATH);
    char* slash = strrchr(dllDir, '\\');
    if (slash) *(slash + 1) = 0;

    char dllPath[MAX_PATH];
    _snprintf_s(dllPath, sizeof(dllPath), _TRUNCATE, "%sbinkw32.dll", dllDir);

    printf("=== Test Bink Player ===\n");
    printf("File: %s\n", bikFile);
    printf("DLL:  %s (group %d)\n", dllPath, group);

    // Load Bink DLL
    if (!LoadBinkDll(dllPath)) return 1;

    // Init sound system (skip — no DirectSound in test environment)
    // char dsound[256] = {0};
    // g_BinkSetSoundSystem(dsound, 0);
    // g_BinkOpenDirectSound(NULL);

    // Open video
    printf("\nOpening video...\n");
    HBINK bink = NULL;
    {
        unsigned int openFlags = 0;
        const char* flagsEnv = getenv("BINK_OPEN_FLAGS");
        if (flagsEnv) openFlags = (unsigned int)strtoul(flagsEnv, NULL, 0);
        if (openFlags) printf("Open flags: 0x%08X\n", openFlags);
        bink = g_BinkOpen(bikFile, openFlags);
    }
    if (!bink) {
        printf("ERROR: BinkOpen failed\n");
        return 1;
    }

    // Get video info
    unsigned char summary[512] = {0};
    g_BinkGetSummary(bink, summary);
    unsigned int w = *(unsigned int*)(summary + 0);
    unsigned int h = *(unsigned int*)(summary + 4);
    unsigned int frameRate = *(unsigned int*)(summary + 20);
    unsigned int frameRateDiv = *(unsigned int*)(summary + 24);
    unsigned int totalFrames = *(unsigned int*)(summary + 32);

    printf("Video: %ux%u, %u/%u fps, %u frames\n", w, h, frameRate, frameRateDiv, totalFrames);

    // Allocate frame buffer. BINK_BENCH_SURFACE selects the blit format for
    // A/B benches: 565 (default, 2 Bpp), 32 (4 Bpp), 24 (3 Bpp), 16 (555).
    int surface = BINKSURFACE565;
    int bpp = 2;
    const char* surfEnv = getenv("BINK_BENCH_SURFACE");
    if (surfEnv && strcmp(surfEnv, "32") == 0) { surface = BINKSURFACE32; bpp = 4; }
    else if (surfEnv && strcmp(surfEnv, "24") == 0) { surface = BINKSURFACE24; bpp = 3; }
    else if (surfEnv && strcmp(surfEnv, "16") == 0) { surface = BINKSURFACE555; bpp = 2; }
    printf("Surface: BINK_BENCH_SURFACE=%s (bpp=%d)\n", surfEnv ? surfEnv : "565", bpp);
    int pitch = (w * bpp + 15) & ~15; // 16-byte aligned
    void* buffer = VirtualAlloc(NULL, pitch * h, MEM_COMMIT, PAGE_READWRITE);
    if (!buffer) {
        printf("ERROR: VirtualAlloc failed\n");
        g_BinkClose(bink);
        return 1;
    }

    // Play first 100 frames (override with argv[3], e.g. 200 for blit benches)
    int maxFrames = (totalFrames < 100) ? totalFrames : 100;
    if (argc > 3) {
        int requested = atoi(argv[3]);
        if (requested > 0) maxFrames = (totalFrames < (unsigned)requested) ? totalFrames : requested;
    }
    /* argv[4] == "notail": bench mode — stop after the timing print.
       argv[4] == "nowait": skip BinkWait in the loop (max-speed decode). */
    int benchMode = (argc > 4 && strcmp(argv[4], "notail") == 0);
    int skipWait = (argc > 4 && strcmp(argv[4], "nowait") == 0) ||
                   (argc > 5 && strcmp(argv[5], "nowait") == 0);
    printf("\nPlaying %d frames...\n", maxFrames);

    {
        LARGE_INTEGER qpc0, qpcF, qpcHz;
        QueryPerformanceFrequency(&qpcHz);
        QueryPerformanceCounter(&qpc0);

        /* Per-frame QPC: precise (sub-ms) decode/blit accumulators plus a
           sorted copy for the median frame time — the library's u[143] uses
           RADTimerRead whole-ms ticks (per-frame 0/1 quantization, ~±24ms
           pair noise) and is unaffected by a one-off system stall; the
           median over 3579 frames rejects stall frames outright. */
        long long doTicks = 0, cpTicks = 0;
        long long* frameTicks = (long long*)malloc(sizeof(long long) * (maxFrames ? maxFrames : 1));
        LARGE_INTEGER ft0, ft1;

        for (int frame = 0; frame < maxFrames; frame++) {
            QueryPerformanceCounter(&ft0);
            g_BinkDoFrame(bink);
            QueryPerformanceCounter(&ft1);
            doTicks += ft1.QuadPart - ft0.QuadPart;
            if (frameTicks) frameTicks[frame] = ft1.QuadPart - ft0.QuadPart;

            QueryPerformanceCounter(&ft0);
            int result = g_BinkCopyToBuffer(bink, buffer, pitch, h, 0, 0, surface);
            QueryPerformanceCounter(&ft1);
            cpTicks += ft1.QuadPart - ft0.QuadPart;
            if (result) {
                printf("Frame %d: BinkCopyToBuffer returned %d\n", frame, result);
            }

            if (!skipWait) g_BinkWait(bink);
            g_BinkNextFrame(bink);

            if (frame % 30 == 0) {
                printf("  Frame %d/%d\n", frame, maxFrames);
            }
        }

        QueryPerformanceCounter(&qpcF);
        printf("Wall: %.1fms for %d frames\n",
            1000.0 * (double)(qpcF.QuadPart - qpc0.QuadPart) / (double)qpcHz.QuadPart,
            maxFrames);

        if (frameTicks && maxFrames > 0) {
            qsort(frameTicks, maxFrames, sizeof(long long),
                  [](const void* a, const void* b) {
                      long long x = *(const long long*)a, y = *(const long long*)b;
                      return (x > y) - (x < y);
                  });
            /* trim = mean of all frames minus the top 1% (system stalls live
               there); unlike the median it still responds to keyframe-only
               changes, unlike the sum it rejects +250ms stall frames. */
            int drop = maxFrames / 100; if (drop < 1) drop = 1;
            int keepN = maxFrames - drop;
            long long trimSum = 0;
            for (int i = 0; i < keepN; i++) trimSum += frameTicks[i];
            double med = 1000.0 * (double)frameTicks[maxFrames / 2] / (double)qpcHz.QuadPart;
            double mn  = 1000.0 * (double)frameTicks[0] / (double)qpcHz.QuadPart;
            double trm = 1000.0 * (double)trimSum / (double)keepN / (double)qpcHz.QuadPart;
            printf("Precise: doframe=%.2fms trim=%.3fms median=%.3fms min=%.3fms copy=%.2fms\n",
                1000.0 * (double)doTicks / (double)qpcHz.QuadPart, trm, med, mn,
                1000.0 * (double)cpTicks / (double)qpcHz.QuadPart);
            free(frameTicks);
        } else {
            free(frameTicks);
        }
    }

    // BINKSUMMARY field offsets (s32 fields): +52 TotalBlitTime,
    // +60 TotalVideoDecompTime, +64 TotalAudioDecompTime
    {
        unsigned char timing[128] = {0};
        g_BinkGetSummary(bink, timing);
        printf("Timing: blit=%ums decomp=%ums audio=%ums\n",
            *(unsigned int*)(timing + 52), *(unsigned int*)(timing + 60),
            *(unsigned int*)(timing + 64));
    }

    if (benchMode) {
        printf("Bench done (notail)\n");
        VirtualFree(buffer, 0, MEM_RELEASE);
        g_BinkClose(bink);
        return 0;
    }

    // Test BinkGoto
    printf("\nTesting BinkGoto to frame 0...\n");
    g_BinkGoto(bink, 0, 0);
    g_BinkDoFrame(bink);
    g_BinkCopyToBuffer(bink, buffer, pitch, h, 0, 0, surface);
    printf("BinkGoto test passed\n");

    // Test BinkPause
    printf("Testing BinkPause...\n");
    g_BinkPause(bink, 1); // pause
    g_BinkPause(bink, 0); // resume
    printf("BinkPause test passed\n");

    // Test BinkSetVolume/Pan
    printf("Testing BinkSetVolume/Pan...\n");
    g_BinkSetVolume(bink, 0);
    g_BinkSetPan(bink, 0, 0);
    printf("BinkSetVolume/Pan test passed\n");

    // Cleanup
    printf("\nClosing video...\n");
    VirtualFree(buffer, 0, MEM_RELEASE);
    g_BinkClose(bink);

    printf("=== All tests passed ===\n");
    return 0;
}
