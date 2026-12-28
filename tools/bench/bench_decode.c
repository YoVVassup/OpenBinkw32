// Decode-throughput benchmark for a Bink DLL (ours, or the orig 1.0q DLL).
//
// Usage: bench_decode <dll> <file.bik> [frames] [surface] [options]
//   frames  default: all frames in the file
//   surface default: 10 (BINKSURFACE565); 0=decode only, 1/2=24bpp,
//           3..6=32bpp, 7..14=16bpp/yuv. Surface 0 skips BinkCopyToBuffer,
//           so the number is comparable to FFmpeg. Surface 15 is not supported.
//   --nothreadedio  add BINKNOTHREADEDIO: no background IO thread and no
//           Sleep(1) pacing wait, for measuring pure frame work
//   --dx N, --dy N  non-negative destination offsets for BinkCopyToBuffer
//   --dirty         call BinkGetRects after every decoded frame
//   --alpha         add BINKALPHA to the BinkOpen flags
//   --tracks        open every audio track and call BinkGetTrackData per frame
//   --goto          call BinkGoto before each frame (targets 1, 4, 7, 10, ...)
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
typedef int   (__stdcall *pfn_BinkGetRects)(HBINK, int);
typedef void* (__stdcall *pfn_BinkOpenTrack)(HBINK, int);
typedef void  (__stdcall *pfn_BinkCloseTrack)(void*);
typedef int   (__stdcall *pfn_BinkGetTrackData)(void*, void*);
typedef int   (__stdcall *pfn_BinkGetTrackType)(HBINK, int);
typedef int   (__stdcall *pfn_BinkGoto)(HBINK, int, int);

#define MAX_BENCH_TRACKS 32
#define TRACK_PCM_BYTES (4u << 20)

static int cmp_ll(const void* a, const void* b) {
    long long x = *(const long long*)a, y = *(const long long*)b;
    return (x > y) - (x < y);
}

static int usage(const char* prog) {
    printf("usage: %s <dll> <file.bik> [frames] [surface] [--nothreadedio] [--dx N] [--dy N] [--dirty] [--alpha] [--tracks] [--goto]\n", prog);
    return 2;
}

int main(int argc, char** argv) {
    const char* dllPath = NULL;
    const char* bikPath = NULL;
    int maxFrames = 0;
    int surface = 10;
    int noThreadedIo = 0;
    int dirty = 0, alpha = 0, tracksMode = 0, gotoMode = 0;
    int dx = 0, dy = 0;
    int positional = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--nothreadedio") == 0) {
            noThreadedIo = 1;
        } else if (strcmp(argv[i], "--dirty") == 0) {
            dirty = 1;
        } else if (strcmp(argv[i], "--alpha") == 0) {
            alpha = 1;
        } else if (strcmp(argv[i], "--tracks") == 0) {
            tracksMode = 1;
        } else if (strcmp(argv[i], "--goto") == 0) {
            gotoMode = 1;
        } else if (strcmp(argv[i], "--dx") == 0 || strcmp(argv[i], "--dy") == 0) {
            int isDx = (argv[i][3] == 'x');
            char* end = NULL;
            if (i + 1 >= argc) return usage(argv[0]);
            long v = strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || v < 0 || v > 4096) {
                printf("ERROR: bad %s value: %s\n", isDx ? "--dx" : "--dy", argv[i]);
                return 2;
            }
            if (isDx) dx = (int)v; else dy = (int)v;
        } else if (argv[i][0] == '-') {
            return usage(argv[0]);
        } else {
            switch (positional++) {
                case 0: dllPath = argv[i]; break;
                case 1: bikPath = argv[i]; break;
                case 2: maxFrames = atoi(argv[i]); break;
                case 3: surface = atoi(argv[i]); break;
                default: return usage(argv[0]);
            }
        }
    }
    if (!dllPath || !bikPath) return usage(argv[0]);
    if (surface < 0 || surface > 14) {
        printf("ERROR: unsupported surface %d (use 0..14)\n", surface);
        return 2;
    }
    int blit = (surface != 0);
    int bpp = (surface == 1 || surface == 2) ? 3
            : (surface >= 3 && surface <= 6) ? 4 : 2;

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
    pfn_BinkGetRects BinkGetRects = (pfn_BinkGetRects)GetProcAddress(h, "_BinkGetRects@8");
    pfn_BinkOpenTrack BinkOpenTrack = (pfn_BinkOpenTrack)GetProcAddress(h, "_BinkOpenTrack@8");
    pfn_BinkCloseTrack BinkCloseTrack = (pfn_BinkCloseTrack)GetProcAddress(h, "_BinkCloseTrack@4");
    pfn_BinkGetTrackData BinkGetTrackData = (pfn_BinkGetTrackData)GetProcAddress(h, "_BinkGetTrackData@8");
    pfn_BinkGetTrackType BinkGetTrackType = (pfn_BinkGetTrackType)GetProcAddress(h, "_BinkGetTrackType@8");
    pfn_BinkGoto BinkGoto = (pfn_BinkGoto)GetProcAddress(h, "_BinkGoto@12");
    if (gotoMode && !BinkGoto) {
        printf("ERROR: _BinkGoto@12 export not found\n");
        return 1;
    }
    if (dirty && !BinkGetRects) {
        printf("ERROR: _BinkGetRects@8 export not found\n");
        return 1;
    }
    if (tracksMode && (!BinkOpenTrack || !BinkCloseTrack || !BinkGetTrackData || !BinkGetTrackType)) {
        printf("ERROR: required audio track export not found\n");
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
       pacing wait in BinkDoFrame. BINKALPHA enables the alpha plane. */
    HBINK bink = BinkOpen(bikPath, 0x00080000u | (noThreadedIo ? 0x08000000u : 0u)
                                   | (alpha ? 0x00100000u : 0u));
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
    int destHeight = (int)hgt + dy;
    void* buffer = NULL;
    if (blit) {
        unsigned cols = w + (unsigned)dx;
        pitch = (int)((cols * (unsigned)bpp + 15) & ~15u);
        buffer = VirtualAlloc(NULL, (SIZE_T)pitch * (SIZE_T)destHeight, MEM_COMMIT, PAGE_READWRITE);
    }
    long long* ticks = (long long*)malloc(sizeof(long long) * (size_t)maxFrames);
    void* trackObj[MAX_BENCH_TRACKS];
    int nTracks = 0;
    void* pcmBuf = NULL;
    if ((blit && !buffer) || !ticks) {
        printf("ERROR: allocation failed\n");
        if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
        free(ticks);
        BinkClose(bink);
        return 1;
    }
    if (tracksMode) {
        for (int t = 0; t < MAX_BENCH_TRACKS && BinkGetTrackType(bink, t); t++) {
            void* obj = BinkOpenTrack(bink, t);
            if (obj) trackObj[nTracks++] = obj;
        }
        pcmBuf = malloc(TRACK_PCM_BYTES);
        if (nTracks == 0 || !pcmBuf) {
            printf("ERROR: %s\n", nTracks == 0 ? "no audio tracks" : "audio buffer allocation failed");
            for (int k = 0; k < nTracks; k++) BinkCloseTrack(trackObj[k]);
            free(pcmBuf);
            if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
            free(ticks);
            BinkClose(bink);
            return 1;
        }
    }

    LARGE_INTEGER freq, t0, t1, wall0, wall1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&wall0);

    int done = 0;
    int failed = 0;
    for (int i = 0; i < maxFrames; i++) {
        QueryPerformanceCounter(&t0);
        if (gotoMode)
            BinkGoto(bink, ((i % 4) * 3) + 1, 0);
        int r = BinkDoFrame(bink);
        if (r) break;
        if (dirty && BinkGetRects(bink, 0) < 0) {
            printf("ERROR: BinkGetRects failed at frame %d\n", i);
            failed = 1;
            break;
        }
        if (tracksMode) {
            for (int k = 0; k < nTracks; k++) {
                if (BinkGetTrackData(trackObj[k], pcmBuf) < 0) {
                    printf("ERROR: BinkGetTrackData failed for track %d at frame %d\n", k, i);
                    failed = 1;
                    break;
                }
            }
            if (failed) break;
        }
        if (blit) {
            /* BinkCopyToBuffer returns 0 when it copies the frame and
               non-zero when the frame is skipped (no blit happened). */
            int cr = BinkCopyToBuffer(bink, buffer, pitch, destHeight, dx, dy, surface);
            if (cr != 0) {
                printf("ERROR: BinkCopyToBuffer returned %d at frame %d (surface=%d dx=%d dy=%d)\n",
                       cr, i, surface, dx, dy);
                failed = 1;
                break;
            }
        }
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
    printf("video=%ux%u frames=%d surface=%d dx=%d dy=%d dirty=%d alpha=%d tracks=%d goto=%d\n",
           w, hgt, done, surface, dx, dy, dirty, alpha, tracksMode, gotoMode);
    printf("RESULT fps=%.2f wall_ms=%.1f file_MBps=%.2f out_MBps=%.2f median_ms=%.3f p95_ms=%.3f min_ms=%.3f\n",
           (double)done / seconds, seconds * 1000.0, fileMB / seconds, outMB / seconds,
           medMs, p95Ms, minMs);

    for (int k = 0; k < nTracks; k++) BinkCloseTrack(trackObj[k]);
    free(pcmBuf);
    if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
    free(ticks);
    BinkClose(bink);
    return (done > 0 && !failed) ? 0 : 1;
}
