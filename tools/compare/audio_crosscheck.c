// audio_crosscheck.c — compare our decoded PCM against an external PCM dump.
//
// Our PCM comes from tools/audio_walk.c, the same accumulator the golden
// digests pin (bit-exact against the original 1.0q DLL per audio_diff). The
// other side is any raw s16le PCM file from another decoder or an older build.
// The two sides share only the .bik input, so a mismatch points at a decoder
// drift, not at shared code.
//
// A raw PCM file has no header, so the caller must state its channel count.
// The tool refuses to compare when that count (or the sample count) differs
// from ours: a 2-channel buffer and a mono buffer of the same byte length
// would otherwise compare clean and hide a layout change.
//
// Usage: audio_crosscheck <file.bik> --ref-pcm <file.pcm>
//                        [--ref-channels N] [--track N] [--tolerance N]
//   --ref-pcm P      reference PCM, raw s16le, interleaved
//   --ref-channels N channels in that file (default 1)
//   --track N        our audio track N (default 0)
//   --tolerance N    allow |delta| <= N per sample (default 0 = bit-exact),
//                    for references that compute in another precision
//                    (FFmpeg's binkaudio is single precision: |delta| <= 2)
//
// Exit: 0 samples equal, 1 samples differ, 2 usage or I/O error,
//       3 layout differs (channels or sample count).

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_walk.h"

typedef struct {
    s16* data;
    unsigned count;   /* samples, all channels interleaved */
    unsigned cap;     /* samples allocated */
} PCM;

/* Grow with spare room: one realloc per doubling instead of one per block. */
static int pcm_grow(PCM* p, unsigned need) {
    unsigned n;
    s16* d;
    if (need <= p->cap) return 1;
    n = p->cap ? p->cap : 65536;
    while (n < need) n *= 2;
    d = (s16*)realloc(p->data, (size_t)n * sizeof(s16));
    if (!d) return 0;
    p->data = d;
    p->cap = n;
    return 1;
}

static int pcm_read(const char* path, PCM* p) {
    FILE* f = fopen(path, "rb");
    long size;
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 ||
        (size & 1) || fseek(f, 0, SEEK_SET) != 0 ||
        !pcm_grow(p, (unsigned)(size / 2))) {
        fclose(f);
        return 0;
    }
    if (fread(p->data, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        return 0;
    }
    fclose(f);
    p->count = (unsigned)(size / 2);
    return 1;
}

typedef struct {
    PCM pcm;
    int track;        /* the one track we ask the walk for */
    int channels;     /* its layout, from the container */
    int failed;
} WALK_SINK;

static void sink_ready(void* user, const AUDIO_WALK_RESULT* res) {
    WALK_SINK* s = (WALK_SINK*)user;
    if (res->track[s->track].channels > 0)
        s->channels = res->track[s->track].channels;
}

static void sink_pcm(void* user, int track, int samples, const s16* pcm) {
    WALK_SINK* s = (WALK_SINK*)user;
    unsigned n;
    if (samples <= 0) return;
    /* Never append another track's audio: that would mix two layouts. */
    if (track != s->track || s->channels < 1) {
        s->failed = 1;
        return;
    }
    n = (unsigned)samples * (unsigned)s->channels;
    if (!pcm_grow(&s->pcm, s->pcm.count + n)) {
        s->failed = 1;
        return;
    }
    memcpy(s->pcm.data + s->pcm.count, pcm, (size_t)n * sizeof(s16));
    s->pcm.count += n;
}

int main(int argc, char** argv) {
    const char* path = NULL;
    const char* refPath = NULL;
    int wantTrack = 0;
    int refChannels = 1;
    int tolerance = 0;
    PCM ref = { 0 };
    WALK_SINK sink;
    AUDIO_WALK_RESULT res;
    unsigned i;
    int k, rc;
    unsigned long long diffs, over;
    int maxAbs = 0, shown = 0;

    for (k = 1; k < argc; k++) {
        if (strcmp(argv[k], "--ref-pcm") == 0 && k + 1 < argc) {
            refPath = argv[++k];
        } else if (strcmp(argv[k], "--ref-channels") == 0 && k + 1 < argc) {
            refChannels = atoi(argv[++k]);
        } else if (strcmp(argv[k], "--track") == 0 && k + 1 < argc) {
            wantTrack = atoi(argv[++k]);
        } else if (strcmp(argv[k], "--tolerance") == 0 && k + 1 < argc) {
            tolerance = atoi(argv[++k]);
        } else if (!path) {
            path = argv[k];
        } else {
            fprintf(stderr, "audio_crosscheck: unexpected argument '%s'\n", argv[k]);
            return 2;
        }
    }
    if (!path || !refPath || refChannels < 1 || tolerance < 0 ||
        wantTrack < 0 || wantTrack >= AUDIO_WALK_MAX_TRACKS) {
        fprintf(stderr, "usage: audio_crosscheck <file.bik> --ref-pcm <file.pcm>"
                        " [--ref-channels N] [--track N] [--tolerance N]\n");
        return 2;
    }
    if (!pcm_read(refPath, &ref)) {
        fprintf(stderr, "audio_crosscheck: cannot read %s (need raw s16le)\n", refPath);
        return 2;
    }

    memset(&sink, 0, sizeof(sink));
    sink.track = wantTrack;
    rc = audio_walk(path, 0, wantTrack, sink_ready, sink_pcm, &sink, &res);
    if (rc != 0 || sink.failed || sink.channels < 1) {
        fprintf(stderr, "audio_crosscheck: our walk failed (rc=%d)\n", rc);
        free(ref.data);
        free(sink.pcm.data);
        return 2;
    }

    printf("track %d: ours %d Hz, %d ch, %u samples | ref %d ch, %u samples\n",
           wantTrack, res.track[wantTrack].rate, sink.channels, sink.pcm.count,
           refChannels, ref.count);

    if (sink.channels != refChannels) {
        fprintf(stderr, "audio_crosscheck: channel layout differs (%d vs %d); "
                        "pass --ref-channels %d\n",
                sink.channels, refChannels, sink.channels);
        free(ref.data);
        free(sink.pcm.data);
        return 3;
    }
    if (sink.pcm.count != ref.count) {
        fprintf(stderr, "audio_crosscheck: sample count differs (%u vs %u)\n",
                sink.pcm.count, ref.count);
        free(ref.data);
        free(sink.pcm.data);
        return 3;
    }

    diffs = 0;
    over = 0;
    for (i = 0; i < sink.pcm.count; i++) {
        int d = (int)sink.pcm.data[i] - (int)ref.data[i];
        int a = d < 0 ? -d : d;
        if (a > maxAbs) maxAbs = a;
        if (a != 0) diffs++;
        if (a > tolerance) {
            over++;
            if (shown < 8) {
                printf("DIFF sample=%u ours=%d ref=%d delta=%d\n",
                       i, (int)sink.pcm.data[i], (int)ref.data[i], d);
                shown++;
            }
        }
    }
    printf("compared %u samples: %llu differ, %llu past tolerance %d, "
           "max |delta| = %d\n", sink.pcm.count, diffs, over, tolerance, maxAbs);
    free(ref.data);
    free(sink.pcm.data);
    if (over == 0) {
        printf("audio_crosscheck: MATCH (%s)\n",
               tolerance ? "within tolerance" : "bit-exact s16");
        return 0;
    }
    printf("audio_crosscheck: MISMATCH\n");
    return 1;
}
