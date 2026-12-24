// Decode-throughput benchmark for a Bink DLL (ours, or the orig 1.0q DLL).
//
// Usage: bench_decode <dll> <file.bik> [frames] [surface] [--nothreadedio]
//   frames  default: all frames in the file
//   surface default: 10 (BINKSURFACE565); 3=32bpp, 1=24bpp, 0=decode only
//           (0 skips BinkCopyToBuffer, so the number is comparable to FFmpeg)
//   --nothreadedio  add BINKNOTHREADEDIO: no background IO thread and no
//           Sleep(1) pacing wait, for measuring pure frame work
//
// The loop runs at maximum speed: BinkWait is skipped, so the number is
// decode + blit throughput, not playback rate. Run each DLL in its own
// process (the orig DLL keeps state between decodes).

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* HBINK;
typedef HBINK (__stdcall *pfn_BinkOpen)(const char*, unsigned);
typedef void  (__stdcall *pfn_BinkClose)(HBINK);
typedef int   (__stdcall *pfn_BinkDoFrame)(HBINK);
typedef int   (__stdcall *pfn_BinkNextFrame)(HBINK);
typedef int   (__stdcall *pfn_BinkCopyToBuffer)(HBINK, void*, int, int, int, int, int);
typedef void  (__stdcall *pfn_BinkGetSummary)(HBINK, void*);

static int cmp_ll(const void* a, const void* b) {
    long long x = *(const long long*)a, y = *(const long long*)b;
    return (x > y) - (x < y);
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("usage: %s <dll> <file.bik> [frames] [surface] [--nothreadedio]\n", argv[0]);
        return 2;
    }

    int noThreadedIo = 0;
    for (int i = 5; i < argc; i++) {
        if (strcmp(argv[i], "--nothreadedio") == 0) {
            noThreadedIo = 1;
        } else {
            printf("usage: %s <dll> <file.bik> [frames] [surface] [--nothreadedio]\n", argv[0]);
            return 2;
        }
    }

    const char* dllPath = argv[1];
    const char* bikPath = argv[2];
    int maxFrames = (argc > 3) ? atoi(argv[3]) : 0;
    int surface = (argc > 4) ? atoi(argv[4]) : 10;
    int blit = (surface != 0);
    int bpp = (surface == 3) ? 4 : (surface == 1) ? 3 : 2;

    HMODULE h = LoadLibraryA(dllPath);
    if (!h) {
        printf("ERROR: LoadLibrary(%s) failed: %lu\n", dllPath, GetLastError());
        return 1;
    }
    pfn_BinkOpen BinkOpen = (pfn_BinkOpen)GetProcAddress(h, "_BinkOpen@8");
    pfn_BinkClose BinkClose = (pfn_BinkClose)GetProcAddress(h, "_BinkClose@4");
    pfn_BinkDoFrame BinkDoFrame = (pfn_BinkDoFrame)GetProcAddress(h, "_BinkDoFrame@4");
    pfn_BinkNextFrame BinkNextFrame = (pfn_BinkNextFrame)GetProcAddress(h, "_BinkNextFrame@4");
    pfn_BinkCopyToBuffer BinkCopyToBuffer = (pfn_BinkCopyToBuffer)GetProcAddress(h, "_BinkCopyToBuffer@28");
    pfn_BinkGetSummary BinkGetSummary = (pfn_BinkGetSummary)GetProcAddress(h, "_BinkGetSummary@8");
    if (!BinkOpen || !BinkClose || !BinkDoFrame || !BinkNextFrame ||
        !BinkCopyToBuffer || !BinkGetSummary) {
        printf("ERROR: required Bink export not found\n");
        return 1;
    }

    FILE* fp = fopen(bikPath, "rb");
    if (!fp) {
        printf("ERROR: cannot open %s\n", bikPath);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    long fileSize = ftell(fp);
    fclose(fp);

    /* BINKNOSKIP forces every frame through BinkDoFrame; without it the
       original DLL skips frames when BinkWait is not called. Optional
       BINKNOTHREADEDIO avoids the background thread and the Sleep(1)
       pacing wait in BinkDoFrame. */
    HBINK bink = BinkOpen(bikPath, 0x00080000u | (noThreadedIo ? 0x08000000u : 0u));
    if (!bink) {
        printf("ERROR: BinkOpen failed\n");
        return 1;
    }

    unsigned char summary[512] = {0};
    BinkGetSummary(bink, summary);
    unsigned w = *(unsigned*)(summary + 0);
    unsigned hgt = *(unsigned*)(summary + 4);
    unsigned total = *(unsigned*)(summary + 32);
    if (!w || !hgt || !total) {
        printf("ERROR: bad summary %ux%u frames=%u\n", w, hgt, total);
        BinkClose(bink);
        return 1;
    }
    if (maxFrames <= 0 || (unsigned)maxFrames > total) maxFrames = (int)total;

    int pitch = 0;
    void* buffer = NULL;
    if (blit) {
        pitch = (int)((w * (unsigned)bpp + 15) & ~15u);
        buffer = VirtualAlloc(NULL, (SIZE_T)pitch * hgt, MEM_COMMIT, PAGE_READWRITE);
    }
    long long* ticks = (long long*)malloc(sizeof(long long) * (size_t)maxFrames);
    if ((blit && !buffer) || !ticks) {
        printf("ERROR: allocation failed\n");
        if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
        free(ticks);
        BinkClose(bink);
        return 1;
    }

    LARGE_INTEGER freq, t0, t1, wall0, wall1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&wall0);

    int done = 0;
    for (int i = 0; i < maxFrames; i++) {
        QueryPerformanceCounter(&t0);
        int r = BinkDoFrame(bink);
        if (r) break;
        if (blit)
            BinkCopyToBuffer(bink, buffer, pitch, (int)hgt, 0, 0, surface);
        QueryPerformanceCounter(&t1);
        ticks[done++] = t1.QuadPart - t0.QuadPart;
        BinkNextFrame(bink);
    }

    QueryPerformanceCounter(&wall1);
    double seconds = (double)(wall1.QuadPart - wall0.QuadPart) / (double)freq.QuadPart;
    if (seconds <= 0.0) seconds = 1e-9;

    qsort(ticks, (size_t)done, sizeof(long long), cmp_ll);
    double medMs = (done > 0) ? 1000.0 * (double)ticks[done / 2] / (double)freq.QuadPart : 0.0;
    double p95Ms = (done > 0) ? 1000.0 * (double)ticks[(done * 95) / 100] / (double)freq.QuadPart : 0.0;
    double minMs = (done > 0) ? 1000.0 * (double)ticks[0] / (double)freq.QuadPart : 0.0;
    double fileMB = (double)fileSize / (1024.0 * 1024.0);
    double outMB = blit
        ? (double)w * (double)hgt * (double)bpp * (double)done / (1000.0 * 1000.0)
        : 0.0;

    printf("dll=%s\n", dllPath);
    printf("file=%s size=%ld bytes\n", bikPath, fileSize);
    printf("video=%ux%u frames=%d surface=%d\n", w, hgt, done, surface);
    printf("RESULT fps=%.2f wall_ms=%.1f file_MBps=%.2f out_MBps=%.2f median_ms=%.3f p95_ms=%.3f min_ms=%.3f\n",
           (double)done / seconds, seconds * 1000.0, fileMB / seconds, outMB / seconds,
           medMs, p95Ms, minMs);

    if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
    free(ticks);
    BinkClose(bink);
    return done > 0 ? 0 : 1;
}
