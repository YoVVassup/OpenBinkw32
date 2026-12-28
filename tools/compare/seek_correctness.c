// ============================================================================
// seek_correctness.c — standalone check of BinkGoto on a real multi-track .bik
//
// Opens a 2-track .bik, decodes the first kFrames frames sequentially to build
// a reference, then seeks to a fixed set of targets (forward and backward) and
// compares the decoded video surface (BINKSURFACE565) and the PCM of both
// audio tracks against that reference. Exits non-zero on any mismatch.
//
// It also folds every seek result into a single FNV-1a hash and prints
//   seek_hash=<hex>
// so the whole check can be pinned by a hash in CTest without keeping the
// (large) reference bytes. Optional trailing arguments are expected hashes in
// printed order; a mismatch exits 1.
//
// Usage:
//   seek_correctness FILE.bik [hash]
// ============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "binkw32.h"
#include "audio_walk.h"

#define KFRAMES 22
static const int TARGETS[] = {5, 12, 20, 9, 14, 3, 18, 7};
#define NTARGETS 8

int main(int argc, char** argv) {
    const char* path;
    HBINK bSeq, bSeek;
    BINKSUMMARY summary;
    int w, h, pitch;
    u8 *pixels;
    u8 *pcm;
    size_t pcmCap = 1 << 20;
    void *t0, *t1, *s0, *s1;
    // reference storage
    u8 **refPix;
    u8 ***refPcm;   // [frame][track]
    size_t **refPcmLen;
    int needed[KFRAMES];
    int i, ti;
    u32 hash = 2166136261u;
    int rc = 0;
    u32 expectedHash = 0;
    int hasExpected = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: seek_correctness FILE.bik [hash]\n");
        return 2;
    }
    path = argv[1];
    if (argc >= 3) {
        char* end = NULL;
        unsigned long v = strtoul(argv[2], &end, 16);
        if (!end || *end) { fprintf(stderr, "bad hash: %s\n", argv[2]); return 2; }
        expectedHash = (u32)v;
        hasExpected = 1;
    }

    memset(needed, 0, sizeof(needed));
    for (ti = 0; ti < NTARGETS; ti++) needed[TARGETS[ti] - 1] = 1;

    bSeq = BinkOpen(path, BINKNOTHREADEDIO);
    if (!bSeq) { fprintf(stderr, "BinkOpen failed: %s\n", path); return 1; }
    if (bSeq->NumTracks < 2) { fprintf(stderr, "need >=2 tracks\n"); BinkClose(bSeq); return 1; }
    memset(&summary, 0, sizeof(summary));
    BinkGetSummary(bSeq, &summary);
    w = summary.Width; h = summary.Height;
    if (w <= 0 || h <= 0) { fprintf(stderr, "bad dimensions\n"); BinkClose(bSeq); return 1; }
    if (bSeq->NumFrames < KFRAMES) { fprintf(stderr, "need >= %d frames\n", KFRAMES); BinkClose(bSeq); return 1; }
    pitch = (w * 2 + 15) & ~15;

    pixels = (u8*)malloc((size_t)pitch * h);
    pcm = (u8*)malloc(pcmCap);
    if (!pixels || !pcm) { fprintf(stderr, "oom\n"); return 1; }

    refPix = (u8**)calloc(KFRAMES, sizeof(u8*));
    refPcm = (u8***)calloc(KFRAMES, sizeof(u8**));
    refPcmLen = (size_t**)calloc(KFRAMES, sizeof(size_t*));
    for (i = 0; i < KFRAMES; i++) {
        refPcm[i] = (u8**)calloc(2, sizeof(u8*));
        refPcmLen[i] = (size_t*)calloc(2, sizeof(size_t));
    }

    t0 = BinkOpenTrack(bSeq, 0);
    t1 = BinkOpenTrack(bSeq, 1);
    if (!t0 || !t1) { fprintf(stderr, "open track failed\n"); return 1; }

    size_t totalPcm[2] = {0, 0};
    for (i = 0; i < KFRAMES; i++) {
        if (BinkDoFrame(bSeq) != 0) { fprintf(stderr, "DoFrame failed %d\n", i); rc = 1; break; }
        memset(pixels, 0xAB, (size_t)pitch * h);
        s32 r = BinkCopyToBuffer(bSeq, pixels, pitch, h, 0, 0, BINKSURFACE565);
        if (!(r == 0 || r == 1)) { fprintf(stderr, "CopyToBuffer %d\n", r); rc = 1; break; }
        if (needed[i]) {
            refPix[i] = (u8*)malloc((size_t)pitch * h);
            memcpy(refPix[i], pixels, (size_t)pitch * h);
        }
        void* tracks[2] = { t0, t1 };
        for (int t = 0; t < 2; t++) {
            s32 n = BinkGetTrackData(tracks[t], pcm);
            if (n < 0) { fprintf(stderr, "GetTrackData %d\n", n); rc = 1; break; }
            if ((size_t)n > pcmCap) { fprintf(stderr, "pcm too big\n"); rc = 1; break; }
            totalPcm[t] += (size_t)n;
            if (needed[i]) {
                refPcm[i][t] = (u8*)malloc(n > 0 ? n : 1);
                memcpy(refPcm[i][t], pcm, n);
                refPcmLen[i][t] = (size_t)n;
            }
        }
        if (rc) break;
        if (i + 1 < KFRAMES) BinkNextFrame(bSeq);
    }
    BinkCloseTrack(t1); BinkCloseTrack(t0);
    BinkClose(bSeq);
    if (rc) return rc;
    if (totalPcm[0] == 0 || totalPcm[1] == 0) { fprintf(stderr, "no pcm decoded\n"); return 1; }

    bSeek = BinkOpen(path, BINKNOTHREADEDIO);
    if (!bSeek) { fprintf(stderr, "BinkOpen seek failed\n"); return 1; }
    s0 = BinkOpenTrack(bSeek, 0);
    s1 = BinkOpenTrack(bSeek, 1);
    if (!s0 || !s1) { fprintf(stderr, "open seek track failed\n"); return 1; }

    int nonEmptyPcm[2] = {0, 0};
    for (ti = 0; ti < NTARGETS; ti++) {
        int target = TARGETS[ti];
        int frame = target - 1;
        if (BinkGoto(bSeek, target, 0) != 0) { fprintf(stderr, "Goto %d failed\n", target); rc = 1; break; }
        if (bSeek->FrameNum != (u32)frame) { fprintf(stderr, "FrameNum %d != %d\n", bSeek->FrameNum, frame); rc = 1; break; }
        if (BinkDoFrame(bSeek) != 0) { fprintf(stderr, "DoFrame seek %d failed\n", target); rc = 1; break; }

        memset(pixels, 0xAB, (size_t)pitch * h);
        s32 r = BinkCopyToBuffer(bSeek, pixels, pitch, h, 0, 0, BINKSURFACE565);
        if (!(r == 0 || r == 1)) { fprintf(stderr, "CopyToBuffer seek %d\n", r); rc = 1; break; }
        if (refPix[frame] == NULL) { fprintf(stderr, "no ref pixels %d\n", target); rc = 1; break; }
        if (memcmp(pixels, refPix[frame], (size_t)pitch * h) != 0) {
            fprintf(stderr, "video mismatch target %d\n", target); rc = 1; break;
        }

        void* tracks[2] = { s0, s1 };
        for (int t = 0; t < 2; t++) {
            s32 n = BinkGetTrackData(tracks[t], pcm);
            if (n < 0) { fprintf(stderr, "GetTrackData seek %d t%d\n", target, t); rc = 1; break; }
            if ((size_t)n != refPcmLen[frame][t]) {
                fprintf(stderr, "pcm size mismatch target %d t%d: %d vs %zu\n", target, t, n, refPcmLen[frame][t]); rc = 1; break;
            }
            if (n > 0 && memcmp(pcm, refPcm[frame][t], n) != 0) {
                fprintf(stderr, "pcm mismatch target %d t%d\n", target, t); rc = 1; break;
            }
            if (n > 0) nonEmptyPcm[t]++;
        }
        if (rc) break;
        // fold video + pcm into hash (recompute cleanly)
        hash = audio_walk_fnv1a(hash, refPix[frame], (size_t)pitch * h);
        for (int t = 0; t < 2; t++) {
            if (refPcmLen[frame][t] > 0)
                hash = audio_walk_fnv1a(hash, refPcm[frame][t], refPcmLen[frame][t]);
        }
    }

    BinkCloseTrack(s1); BinkCloseTrack(s0);
    BinkClose(bSeek);

    if (rc) return rc;
    if (nonEmptyPcm[0] == 0 || nonEmptyPcm[1] == 0) {
        fprintf(stderr, "no non-empty pcm checked\n"); return 1;
    }

    printf("seek_hash=%08X\n", hash);
    if (hasExpected && hash != expectedHash) {
        fprintf(stderr, "hash mismatch: got %08X, expected %08X\n", hash, expectedHash);
        return 1;
    }
    return 0;
}
