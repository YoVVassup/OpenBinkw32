// ============================================================================
// audio_correctness.c — per-track audio digests and raw PCM dumps
//
//   audio_correctness --api      FILE.bik [crc0 crc1 ...]
//   audio_correctness --internal FILE.bik [--track N] [--frames N]
//                                          [--dump OUT.pcm] [crc0 crc1 ...]
//
// --api walks the application-visible path: BinkOpenTrack once, then
// BinkDoFrame + BinkGetTrackData per frame, hashing the PCM the library hands
// an application. It only sees tracks that pass orig's 0x8000 open gate.
//
// --internal reads the per-frame audio packets out of the container itself
// (tools/audio_walk.c, shared with the fuzzer) and drives bink_audio_*
// directly, so DCT tracks — which the gate rejects — decode too. It hashes
// every sample each packet decodes, while --api sees the per-frame slice
// binkw32 hands an application (the duration-capped part), so the two digests
// are separate pins on the same bitstream, not two views of one number.
//
// --internal also replaces the old dct_pcm_dump tool: --dump writes one
// track's interleaved s16le PCM for the FFmpeg comparison in
// tools/compare/dct_vs_ffmpeg.ps1, --track/--frames reproduce its per-track and
// frame-window dumps. A dump names its track explicitly, because two tracks'
// samples are interleaved in time and would not be one stream.
//
// Each mode prints one line per track:
//   <mode> track=<n> rate=<Hz> ch=<n> dct=<0|1> samples=<n> bytes=<n> crc=<hex>
//   <mode> track=<n> skipped          (no track object; --api gate, or no data)
//
// Every decoded frame is folded into an FNV-1a over the track's interleaved
// s16le PCM, so the digest covers the whole window, not one frame. Trailing
// arguments are the expected CRCs in printed-track order (hex, no 0x); a
// mismatch — including a track that had to be skipped, or fewer tracks than
// CRCs — exits 1. Without them the tool only reports, which is how the goldens
// used by CTest were captured.
// ============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "binkw32.h"
#include "bink_audio.h"
#include "audio_walk.h"

#define AUDIO_PCM_CAP (1024 * 1024)     // per-frame PCM scratch, bytes

typedef struct {
    const char* dumpPath;
    int track;                          // -1 = every track
    int maxFrames;                      // 0 = every frame
} INTERNAL_OPTS;

typedef struct {
    int rate;
    int channels;
    int dct;
    unsigned samples;
    unsigned bytes;
    u32 crc;
} TRACKDIGEST;

static u32 fnv1a(u32 h, const void* data, size_t n) {
    const u8* p = (const u8*)data;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

static void digest_init(TRACKDIGEST* d, int rate, int channels, int dct) {
    memset(d, 0, sizeof(*d));
    d->rate = rate;
    d->channels = channels;
    d->dct = dct;
    d->crc = 2166136261u;
}

static void digest_add(TRACKDIGEST* d, const void* pcm, unsigned bytes) {
    d->crc = fnv1a(d->crc, pcm, bytes);
    d->bytes += bytes;
    d->samples += bytes / ((unsigned)d->channels * sizeof(s16));
}

// Print a decoded track and compare it with the next expected CRC, if any.
// `ei` walks the expectation list in printed-track order, so a track filter
// (--track) needs no special casing here.
static int report_track(const char* mode, int track, const TRACKDIGEST* d,
                        int nexpect, const u32* expect, int* ei) {
    printf("%s track=%d rate=%d ch=%d dct=%d samples=%u bytes=%u crc=%08X\n",
           mode, track, d->rate, d->channels, d->dct, d->samples, d->bytes,
           d->crc);
    if (*ei >= nexpect) return 0;
    if (d->crc == expect[*ei]) { (*ei)++; return 0; }
    fprintf(stderr, "%s track=%d crc mismatch: got %08X, expected %08X\n",
            mode, track, d->crc, expect[(*ei)++]);
    return 1;
}

// Every expected CRC must have been consumed by a printed track; a skipped or
// filtered-out track leaves one behind, which is a failure too.
static int expected_all_reported(int nexpect, int reported) {
    if (reported == nexpect) return 0;
    fprintf(stderr, "%d CRCs given, %d track(s) decoded\n", nexpect, reported);
    return 1;
}

// ---------------------------------------------------------------------------
// --api: public track objects
// ---------------------------------------------------------------------------

static int run_api(const char* path, int nexpect, const u32* expect) {
    HBINK b;
    TRACKDIGEST dg[AUDIO_WALK_MAX_TRACKS];
    void* tracks[AUDIO_WALK_MAX_TRACKS];
    u32 nt, frames, t, i;
    s16* buf;
    int rc = 0, ei = 0;

    b = BinkOpen(path, 0);
    if (!b) { fprintf(stderr, "BinkOpen failed: %s\n", path); return 1; }

    nt = b->NumTracks;
    if (nt == 0 || nt > AUDIO_WALK_MAX_TRACKS) {
        fprintf(stderr, "no audio tracks in %s (NumTracks=%u)\n", path, nt);
        BinkClose(b);
        return 1;
    }

    buf = (s16*)malloc(AUDIO_PCM_CAP);
    if (!buf) { BinkClose(b); return 1; }

    for (t = 0; t < nt; t++) {
        u32 packed = b->TrackSizes[t];
        int rate = (int)(packed >> 16);
        tracks[t] = BinkOpenTrack(b, (s32)t);
        digest_init(&dg[t], rate ? rate : 22050,
                    (packed & 0x2000) ? 2 : 1, (packed & 0x1000) != 0);
    }

    frames = b->NumFrames;
    for (i = 0; i < frames && rc == 0; i++) {
        if (BinkDoFrame(b) != 0) {
            fprintf(stderr, "BinkDoFrame failed at %u/%u\n", i, frames);
            rc = 1;
            break;
        }
        for (t = 0; t < nt; t++) {
            s32 bytes;
            if (!tracks[t]) continue;
            bytes = BinkGetTrackData(tracks[t], buf);
            if (bytes <= 0) continue;
            if ((unsigned)bytes > AUDIO_PCM_CAP) {
                fprintf(stderr, "track %u frame %u: %d bytes exceeds the %d-byte buffer\n",
                        t, i, bytes, AUDIO_PCM_CAP);
                rc = 1;
                break;
            }
            digest_add(&dg[t], buf, (unsigned)bytes);
        }
        if (i + 1 < frames) BinkNextFrame(b);
    }

    printf("file=%s tracks=%u frames=%u mode=api\n", path, nt, frames);
    for (t = 0; t < nt; t++) {
        if (tracks[t]) {
            rc |= report_track("api", (int)t, &dg[t], nexpect, expect, &ei);
            BinkCloseTrack(tracks[t]);
        } else {
            // A skipped track prints no digest, so it cannot satisfy the next
            // expected CRC; the count check below turns that into a failure.
            printf("api track=%u skipped\n", t);
        }
    }
    rc |= expected_all_reported(nexpect, ei);

    free(buf);
    BinkClose(b);
    return rc;
}

// ---------------------------------------------------------------------------
// --internal: shared container walk + bink_audio_*
// ---------------------------------------------------------------------------

typedef struct {
    TRACKDIGEST dg[AUDIO_WALK_MAX_TRACKS];
    FILE* dump;
} INTERNAL_SINK;

static void sink_ready(void* user, const AUDIO_WALK_RESULT* res) {
    INTERNAL_SINK* s = (INTERNAL_SINK*)user;
    int t;
    for (t = 0; t < res->numTracks; t++)
        digest_init(&s->dg[t], res->track[t].rate, res->track[t].channels,
                    res->track[t].dct);
}

static void sink_pcm(void* user, int track, int samples, const s16* pcm) {
    INTERNAL_SINK* s = (INTERNAL_SINK*)user;
    TRACKDIGEST* d = &s->dg[track];
    unsigned bytes = (unsigned)samples * (unsigned)d->channels * sizeof(s16);
    digest_add(d, pcm, bytes);
    if (s->dump)
        fwrite(pcm, sizeof(s16), (size_t)samples * (unsigned)d->channels, s->dump);
}

static int run_internal(const char* path, const INTERNAL_OPTS* o,
                        int nexpect, const u32* expect) {
    AUDIO_WALK_RESULT res;
    INTERNAL_SINK sink;
    FILE* dump = NULL;
    int rc, ei = 0, t;

    if (o->dumpPath && o->track < 0) {
        fprintf(stderr, "--dump needs an explicit --track\n");
        return 2;
    }
    if (o->dumpPath && !(dump = fopen(o->dumpPath, "wb"))) {
        fprintf(stderr, "cannot write %s\n", o->dumpPath);
        return 1;
    }

    memset(&sink, 0, sizeof(sink));
    sink.dump = dump;
    rc = audio_walk(path, o->maxFrames, o->track, sink_ready, sink_pcm, &sink, &res);
    if (dump) fclose(dump);
    if (rc) return rc;

    printf("file=%s tracks=%d frames=%u mode=internal\n",
           path, res.numTracks, res.framesWalked);
    for (t = 0; t < res.numTracks; t++) {
        if (o->track >= 0 && t != o->track) continue;
        if (res.track[t].ready)
            rc |= report_track("internal", t, &sink.dg[t], nexpect, expect, &ei);
        else
            printf("internal track=%u skipped\n", t);
    }
    rc |= expected_all_reported(nexpect, ei);
    return rc;
}

// ---------------------------------------------------------------------------

int main(int argc, char** argv) {
    INTERNAL_OPTS opts;
    u32 expect[AUDIO_WALK_MAX_TRACKS];
    int nexpect = 0;
    int i;
    int internalMode;

    memset(&opts, 0, sizeof(opts));
    opts.track = -1;

    if (argc < 3) {
        fprintf(stderr,
                "usage: audio_correctness --api FILE.bik [crc0 crc1 ...]\n"
                "       audio_correctness --internal FILE.bik [--track N]\n"
                "                         [--frames N] [--dump OUT.pcm] [crc0 ...]\n"
                "  --dump writes the PCM of the one track named by --track.\n"
                "  CRCs are hex per-track digests in printed-track order;\n"
                "  omitting them just reports the digests.\n");
        return 2;
    }

    internalMode = strcmp(argv[1], "--internal") == 0;
    if (!internalMode && strcmp(argv[1], "--api") != 0) {
        fprintf(stderr, "unknown mode: %s\n", argv[1]);
        return 2;
    }

    for (i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            if (!internalMode) { fprintf(stderr, "--dump is only valid with --internal\n"); return 2; }
            opts.dumpPath = argv[++i];
        } else if (strcmp(argv[i], "--track") == 0 && i + 1 < argc) {
            if (!internalMode) { fprintf(stderr, "--track is only valid with --internal\n"); return 2; }
            opts.track = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            if (!internalMode) { fprintf(stderr, "--frames is only valid with --internal\n"); return 2; }
            opts.maxFrames = atoi(argv[++i]);
        } else {
            char* end = NULL;
            unsigned long v = strtoul(argv[i], &end, 16);
            if (!end || *end || nexpect >= AUDIO_WALK_MAX_TRACKS) {
                fprintf(stderr, "bad argument: %s\n", argv[i]);
                return 2;
            }
            expect[nexpect++] = (u32)v;
        }
    }

    if (internalMode) return run_internal(argv[2], &opts, nexpect, expect);
    if (strcmp(argv[1], "--api") == 0) return run_api(argv[2], nexpect, expect);
    fprintf(stderr, "unknown mode: %s\n", argv[1]);
    return 2;
}
