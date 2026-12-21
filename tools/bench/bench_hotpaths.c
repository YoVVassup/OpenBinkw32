// Hot-path microbenchmarks for openbinkw32.
//
// Usage: bench_hotpaths <file.bik> <binkw32.dll>
//
// Measures:
//   - deblock_plane on 1920x1080 Y, 960x540 U and 960x540 V planes with the
//     default configuration (passes=2, thresh=12);
//   - bink_audio_decode directly against the library sources on the real
//     packets of every audio track in the file (timing covers decode calls only);
//   - audio through the DLL public path: BinkDoFrame + BinkGetTrackData over
//     252 frame iterations, so the result reflects the DLL's own code generation.

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "binkw32.h"
#include "bink_audio.h"
#include "bink_config.h"
#include "bink_deblock.h"

#define DEBLOCK_ITERS 100
#define AUDIO_REPEATS 20
#define DLL_FRAMES 252
#define DLL_PCM_CAP (4u << 20)
#define MAX_TRACKS 32

static double sec_between(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER freq) {
    return (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
}

static int track_rate(u32 packed) {
    int rate = (int)(packed >> 16);
    return rate ? rate : 22050;
}

static int track_channels(u32 packed) {
    return (packed & 0x2000) ? 2 : 1;
}

// ---------------------------------------------------------------------------
// Deblocking
// ---------------------------------------------------------------------------

static void fill_plane(uint8_t* plane, int width, int height) {
    for (int y = 0; y < height; y++) {
        uint8_t* row = plane + (size_t)y * (size_t)width;
        for (int x = 0; x < width; x++)
            row[x] = (uint8_t)((x / 8 + y / 8 + (x & 7)) & 0xFF);
    }
}

static int bench_deblock(void) {
    const int w = 1920, h = 1080, cw = 960, ch = 540;
    size_t ySize = (size_t)w * (size_t)h;
    size_t cSize = (size_t)cw * (size_t)ch;
    uint8_t* buf = (uint8_t*)malloc(ySize + 2 * cSize);
    LARGE_INTEGER freq, t0, t1;

    if (!buf) {
        fprintf(stderr, "bench_hotpaths: deblock allocation failed\n");
        return 0;
    }
    uint8_t* y = buf;
    uint8_t* u = buf + ySize;
    uint8_t* v = u + cSize;
    fill_plane(y, w, h);
    fill_plane(u, cw, ch);
    fill_plane(v, cw, ch);

    g_binkConfig.deblock_passes = 2;
    g_binkConfig.deblock_thresh = 12;

    for (int i = 0; i < 5; i++) {
        deblock_plane(y, w, w, h);
        deblock_plane(u, cw, cw, ch);
        deblock_plane(v, cw, cw, ch);
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < DEBLOCK_ITERS; i++) {
        deblock_plane(y, w, w, h);
        deblock_plane(u, cw, cw, ch);
        deblock_plane(v, cw, cw, ch);
    }
    QueryPerformanceCounter(&t1);

    double frameSec = sec_between(t0, t1, freq) / (double)DEBLOCK_ITERS;
    printf("RESULT hotpath=deblock width=%d height=%d passes=%d thresh=%d frames=%d "
           "us_per_frame=%.3f fps=%.2f\n",
           w, h, g_binkConfig.deblock_passes, g_binkConfig.deblock_thresh,
           DEBLOCK_ITERS, frameSec * 1e6, 1.0 / frameSec);

    free(buf);
    return 1;
}

// ---------------------------------------------------------------------------
// Static audio decode
// ---------------------------------------------------------------------------

typedef struct {
    const uint8_t* data;
    int size;
} PACKET;

typedef struct {
    PACKET* pkts;
    int count;
    int cap;
    u32 packed;                 // TrackSizes[t]: rate in high 16 bits, flags low
} TRACK;

typedef struct {
    unsigned char* file;
    TRACK tracks[MAX_TRACKS];
    int numTracks;
} AUDIO_DATA;

static void free_audio(AUDIO_DATA* a) {
    for (int t = 0; t < a->numTracks; t++) free(a->tracks[t].pkts);
    free(a->file);
}

static int add_packet(TRACK* tr, const uint8_t* data, int size) {
    if (tr->count == tr->cap) {
        int cap = tr->cap ? tr->cap * 2 : 64;
        PACKET* p = (PACKET*)realloc(tr->pkts, (size_t)cap * sizeof(*p));
        if (!p) return 0;
        tr->pkts = p;
        tr->cap = cap;
    }
    tr->pkts[tr->count].data = data;
    tr->pkts[tr->count].size = size;
    tr->count++;
    return 1;
}

static int read_file(const char* path, unsigned char** out, long* outSize) {
    FILE* f = fopen(path, "rb");
    long size;
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 0;
    }
    unsigned char* buf = (unsigned char*)malloc((size_t)size);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return 0;
    }
    fclose(f);
    *out = buf;
    *outSize = size;
    return 1;
}

static int load_audio(const char* path, AUDIO_DATA* a) {
    HBINK hb = BinkOpen(path, 0);
    BINKSTRUCT* b = (BINKSTRUCT*)hb;
    long fileSize = 0;

    memset(a, 0, sizeof(*a));
    if (!b) {
        fprintf(stderr, "bench_hotpaths: BinkOpen failed: %s\n", path);
        return 0;
    }
    if (!read_file(path, &a->file, &fileSize)) {
        fprintf(stderr, "bench_hotpaths: cannot read %s\n", path);
        BinkClose(hb);
        return 0;
    }

    a->numTracks = (int)b->NumTracks;
    if (a->numTracks > MAX_TRACKS) a->numTracks = MAX_TRACKS;
    if (a->numTracks == 0) {
        fprintf(stderr, "bench_hotpaths: %s has no audio tracks\n", path);
        BinkClose(hb);
        free_audio(a);
        return 0;
    }
    for (int t = 0; t < a->numTracks; t++)
        a->tracks[t].packed = b->TrackSizes ? b->TrackSizes[t] : 0;

    for (u32 i = 0; i < b->NumFrames; i++) {
        u32 absOffset = (b->FrameOffsets[i] & 0xFFFFFFFEu) + b->HandleBaseOffset;
        u32 frameEnd = (i + 1 < b->NumFrames)
            ? ((b->FrameOffsets[i + 1] & 0xFFFFFFFEu) + b->HandleBaseOffset)
            : b->FileSize;
        if (frameEnd > (u32)fileSize) frameEnd = (u32)fileSize;
        if (absOffset >= (u32)fileSize || frameEnd <= absOffset) continue;

        const uint8_t* p = a->file + absOffset;
        u32 rem = frameEnd - absOffset;
        for (int t = 0; t < a->numTracks && rem >= 4; t++) {
            u32 audioSize;
            memcpy(&audioSize, p, 4);
            p += 4;
            rem -= 4;
            if (audioSize < 4 || audioSize > rem) break;
            if (audioSize >= 8 && !add_packet(&a->tracks[t], p + 4, (int)audioSize - 4)) {
                fprintf(stderr, "bench_hotpaths: packet allocation failed\n");
                BinkClose(hb);
                free_audio(a);
                return 0;
            }
            p += audioSize;
            rem -= audioSize;
        }
    }

    BinkClose(hb);
    return 1;
}

static int bench_audio(const char* path) {
    AUDIO_DATA a;
    int ok = 1;

    if (!load_audio(path, &a)) return 0;

    for (int t = 0; t < a.numTracks; t++) {
        TRACK* tr = &a.tracks[t];
        int rate = track_rate(tr->packed);
        int channels = track_channels(tr->packed);
        int dct = (tr->packed & 0x1000) ? 1 : 0;
        LARGE_INTEGER freq, t0, t1;
        double totalSec = 0.0;
        unsigned long long totalSamples = 0;

        if (tr->count == 0) continue;

        QueryPerformanceFrequency(&freq);
        for (int r = 0; r < AUDIO_REPEATS; r++) {
            BINKAUDIO au;
            if (!bink_audio_init(&au, rate, channels, dct)) {
                fprintf(stderr, "bench_hotpaths: bink_audio_init failed for track %d\n", t);
                ok = 0;
                goto done;
            }

            QueryPerformanceCounter(&t0);
            for (int k = 0; k < tr->count; k++) {
                int decoded = bink_audio_decode(&au, tr->pkts[k].data, tr->pkts[k].size);
                if (decoded <= 0) {
                    fprintf(stderr, "bench_hotpaths: track %d packet %d decoded=%d\n",
                            t, k, decoded);
                    bink_audio_free(&au);
                    ok = 0;
                    goto done;
                }
                totalSamples += (unsigned long long)decoded;
            }
            QueryPerformanceCounter(&t1);
            bink_audio_free(&au);
            totalSec += sec_between(t0, t1, freq);
        }

        {
            double passSec = totalSec / (double)AUDIO_REPEATS;
            unsigned long long samples = totalSamples / AUDIO_REPEATS;
            double samplesPerSec = (double)samples / passSec;
            printf("RESULT hotpath=audio file=%s track=%d rate=%d channels=%d dct=%d "
                   "packets=%d repeats=%d samples_per_pass=%llu ms=%.3f ms_per_pass=%.3f "
                   "samples_per_s=%.1f realtime_x=%.1f\n",
                   path, t, rate, channels, dct, tr->count, AUDIO_REPEATS,
                   samples, totalSec * 1e3, passSec * 1e3,
                   samplesPerSec, samplesPerSec / (double)rate);
        }
    }

done:
    free_audio(&a);
    return ok;
}

// ---------------------------------------------------------------------------
// Audio decode through the DLL public API
// ---------------------------------------------------------------------------

typedef HBINK (__stdcall *FN_Open)(const char*, unsigned);
typedef void  (__stdcall *FN_Close)(HBINK);
typedef s32   (__stdcall *FN_DoFrame)(HBINK);
typedef void  (__stdcall *FN_NextFrame)(HBINK);
typedef void* (__stdcall *FN_OpenTrack)(HBINK, s32);
typedef s32   (__stdcall *FN_GetTrackData)(void*, void*);
typedef void  (__stdcall *FN_CloseTrack)(void*);

typedef struct {
    void* obj;
    int index;
    u32 packed;
    unsigned long long samples;
} DLL_TRACK;

static int bench_audio_dll(const char* path, const char* dllPath) {
    HMODULE h = LoadLibraryA(dllPath);
    FN_Open open;
    FN_Close close;
    FN_DoFrame doFrame;
    FN_NextFrame nextFrame;
    FN_OpenTrack openTrack;
    FN_GetTrackData getTrackData;
    FN_CloseTrack closeTrack;
    HBINK b = NULL;
    HBINK meta = NULL;
    DLL_TRACK tracks[MAX_TRACKS] = {0};
    static uint8_t pcm[DLL_PCM_CAP];
    int nt = 0;
    int ok = 0;

    if (!h) {
        fprintf(stderr, "bench_hotpaths: LoadLibrary(%s) failed: %lu\n",
                dllPath, GetLastError());
        return 0;
    }
    open = (FN_Open)GetProcAddress(h, "_BinkOpen@8");
    close = (FN_Close)GetProcAddress(h, "_BinkClose@4");
    doFrame = (FN_DoFrame)GetProcAddress(h, "_BinkDoFrame@4");
    nextFrame = (FN_NextFrame)GetProcAddress(h, "_BinkNextFrame@4");
    openTrack = (FN_OpenTrack)GetProcAddress(h, "_BinkOpenTrack@8");
    getTrackData = (FN_GetTrackData)GetProcAddress(h, "_BinkGetTrackData@8");
    closeTrack = (FN_CloseTrack)GetProcAddress(h, "_BinkCloseTrack@4");
    if (!open || !close || !doFrame || !nextFrame || !openTrack ||
        !getTrackData || !closeTrack) {
        fprintf(stderr, "bench_hotpaths: required Bink export not found in %s\n", dllPath);
        FreeLibrary(h);
        return 0;
    }

    meta = BinkOpen(path, 0);
    b = open(path, BINKNOSKIP);
    if (!meta || !b) {
        fprintf(stderr, "bench_hotpaths: DLL BinkOpen failed: %s\n", path);
        goto done;
    }

    {
        BINKSTRUCT* mb = (BINKSTRUCT*)meta;
        int numTracks = (int)mb->NumTracks;
        if (numTracks > MAX_TRACKS) numTracks = MAX_TRACKS;
        for (int t = 0; t < numTracks; t++) {
            void* obj = openTrack(b, t);
            if (!obj) continue;
            tracks[nt].obj = obj;
            tracks[nt].index = t;
            tracks[nt].packed = mb->TrackSizes ? mb->TrackSizes[t] : 0;
            nt++;
        }
    }
    BinkClose(meta);
    meta = NULL;
    if (nt == 0) {
        fprintf(stderr, "bench_hotpaths: DLL exposes no public audio tracks in %s\n", path);
        goto done;
    }

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (int fi = 0; fi < DLL_FRAMES; fi++) {
        if (doFrame(b) != 0) {
            fprintf(stderr, "bench_hotpaths: BinkDoFrame failed at frame %d\n", fi);
            goto done;
        }
        for (int k = 0; k < nt; k++) {
            s32 bytes = getTrackData(tracks[k].obj, pcm);
            if (bytes > 0)
                tracks[k].samples += (unsigned long long)bytes /
                    (unsigned)(track_channels(tracks[k].packed) * (int)sizeof(s16));
        }
        if (fi + 1 < DLL_FRAMES) nextFrame(b);
    }
    QueryPerformanceCounter(&t1);

    {
        double sec = sec_between(t0, t1, freq);
        if (sec <= 0.0) sec = 1e-9;
        for (int k = 0; k < nt; k++) {
            int rate = track_rate(tracks[k].packed);
            double samplesPerSec = (double)tracks[k].samples / sec;
            printf("RESULT hotpath=audio_dll file=%s dll=%s track=%d rate=%d channels=%d "
                   "frames=%d samples=%llu ms=%.3f samples_per_s=%.1f realtime_x=%.1f\n",
                   path, dllPath, tracks[k].index, rate, track_channels(tracks[k].packed),
                   DLL_FRAMES, tracks[k].samples, sec * 1e3, samplesPerSec,
                   samplesPerSec / (double)rate);
        }
    }
    ok = 1;

done:
    for (int k = 0; k < nt; k++) closeTrack(tracks[k].obj);
    if (b) close(b);
    if (meta) BinkClose(meta);
    FreeLibrary(h);
    return ok;
}


// ---------------------------------------------------------------------------
// Horizontal deblock boundaries only
// ---------------------------------------------------------------------------

static int bench_deblock_horizontal(void) {
    const int w = 1920, h = 1080;
    size_t size = (size_t)w * (size_t)h;
    uint8_t* plane = (uint8_t*)malloc(size);
    LARGE_INTEGER freq, t0, t1;
    if (!plane) return 0;
    fill_plane(plane, w, h);

    g_binkConfig.deblock_passes = 2;
    g_binkConfig.deblock_thresh = 12;

    for (int i = 0; i < 5; i++) {
        for (int pass = 0; pass < g_binkConfig.deblock_passes; pass++) {
            int thresh = g_binkConfig.deblock_thresh - pass * (g_binkConfig.deblock_thresh / g_binkConfig.deblock_passes);
            if (thresh < 3) thresh = 3;
            for (int by = 0; by < h; by++) {
                uint8_t* row = plane + (size_t)by * (size_t)w;
                for (int bx = 8; bx < w; bx += 8) {
                    int left = row[bx - 1];
                    int right = row[bx];
                    int diff = right - left;
                    if (abs(diff) > thresh) continue;
                    int a = (left * 3 + right + 2) >> 2;
                    int b = (left + right * 3 + 2) >> 2;
                    row[bx - 1] = (uint8_t)a;
                    row[bx] = (uint8_t)b;
                }
            }
        }
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < DEBLOCK_ITERS; i++) {
        for (int pass = 0; pass < g_binkConfig.deblock_passes; pass++) {
            int thresh = g_binkConfig.deblock_thresh - pass * (g_binkConfig.deblock_thresh / g_binkConfig.deblock_passes);
            if (thresh < 3) thresh = 3;
            for (int by = 0; by < h; by++) {
                uint8_t* row = plane + (size_t)by * (size_t)w;
                for (int bx = 8; bx < w; bx += 8) {
                    int left = row[bx - 1];
                    int right = row[bx];
                    int diff = right - left;
                    if (abs(diff) > thresh) continue;
                    int a = (left * 3 + right + 2) >> 2;
                    int b = (left + right * 3 + 2) >> 2;
                    row[bx - 1] = (uint8_t)a;
                    row[bx] = (uint8_t)b;
                }
            }
        }
    }
    QueryPerformanceCounter(&t1);

    double frameSec = sec_between(t0, t1, freq) / (double)DEBLOCK_ITERS;
    printf("RESULT hotpath=deblock_horizontal width=%d height=%d passes=%d thresh=%d frames=%d "
           "us_per_frame=%.3f fps=%.2f\n",
           w, h, g_binkConfig.deblock_passes, g_binkConfig.deblock_thresh,
           DEBLOCK_ITERS, frameSec * 1e6, 1.0 / frameSec);

    free(plane);
    return 1;
}

int main(int argc, char** argv) {
    int ok;
    if (argc != 3) {
        printf("usage: %s <file.bik> <binkw32.dll>\n", argv[0]);
        return 2;
    }
    ok = bench_deblock();
    ok &= bench_deblock_horizontal();
    ok &= bench_audio(argv[1]);
    ok &= bench_audio_dll(argv[1], argv[2]);
    return ok ? 0 : 1;
}
