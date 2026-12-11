/*
 * tools/fuzz/audio_only.c
 *
 * Audio smoke mode for fuzz.exe:
 *
 *   fuzz --decode-audio FILE.bik
 *
 * Runs the same container walk as `audio_correctness --internal` (tools/
 * audio_walk.c) over every audio track and lets bink_audio_decode consume each
 * packet. Nothing is compared: the point is to put the frame-table parsing,
 * the packet-bound arithmetic and both decoders (RDFT and DCT) under ASan on
 * whatever the caller feeds in. --decode-only deliberately skips audio, since
 * the public API pushes it to a registered sound system.
 *
 * The walk is linked into this executable rather than loaded from
 * binkw32.dll, so the ASan build instruments it; it reuses the same source the
 * correctness tool does, so the tool and the fuzzer cannot drift apart.
 */

#include <stdio.h>

#include "audio_walk.h"

int decode_audio(const char* path)
{
    AUDIO_WALK_RESULT res;
    int rc = audio_walk(path, 0, -1, NULL, NULL, NULL, &res);

    if (rc) {
        fprintf(stderr, "decode_audio: %s failed: rc=%d tracks=%d\n",
                path, rc, res.numTracks);
        return 1;
    }
    if (res.numTracks == 0) {
        fprintf(stderr, "decode_audio: %s has no audio tracks; skipping\n", path);
        return 0;
    }
    if (res.samples == 0) {
        fprintf(stderr, "decode_audio: %s decoded no audio samples\n", path);
        return 1;
    }

    fprintf(stderr, "decode_audio: %s ok (%d tracks, %u frames, %llu samples)\n",
            path, res.numTracks, res.framesWalked, res.samples);
    return 0;
}
