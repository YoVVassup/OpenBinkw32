// audio_diff.c — bit-exact audio comparison between two binkw32 DLLs.
//
// Usage: audio_diff <our.dll> <file.bik> [orig.dll]
//   orig.dll defaults to BINK_ORIG_DLL env var, then common install paths.
// Exits 0 on bit-exact match, 1 on mismatch, 2 on usage/setup error.
//
// Every mismatching sample is counted (the walk does not stop at the first
// one): the first few are printed with their location so a residual drift
// can be located, and the tail line reports the total so two candidate
// kernels can be compared by diff count, not just pass/fail.

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bink_audio.h"
#include "audio_walk.h"

typedef signed short s16;

typedef HBINK (__stdcall *PFN_Open)(const char*, unsigned);
typedef int    (__stdcall *PFN_Close)(HBINK);
typedef int    (__stdcall *PFN_DoFrame)(HBINK);
typedef int    (__stdcall *PFN_Next)(HBINK);
typedef void*  (__stdcall *PFN_OpenTrack)(HBINK, int);
typedef int    (__stdcall *PFN_CloseTrack)(void*);
typedef int    (__stdcall *PFN_GetTrackData)(void*, void*);

#define PCM_CAP (1 << 20)

static const char* resolve_orig(const char* arg) {
    if (arg && *arg) return arg;
    const char* env = getenv("BINK_ORIG_DLL");
    if (env && *env) return env;
    static const char* const cands[] = {
        "E:\\\\Git\\\\Proxy_Bink32w\\\\Real\\\\binkw32_1.0q.dll",
        "I:\\\\Git\\\\Proxy_Bink32w\\\\Real\\\\binkw32_1.0q.dll", NULL };
    for (const char* const* p = cands; *p; p++)
        if (GetFileAttributesA(*p) != INVALID_FILE_ATTRIBUTES) return *p;
    return cands[0];
}

typedef struct {
    FILE* dump;
    int channels;
} INTERNAL_SINK;

static void sink_ready_internal(void* user, const AUDIO_WALK_RESULT* res) {
    INTERNAL_SINK* s = (INTERNAL_SINK*)user;
    if (res && res->numTracks > 0)
        s->channels = res->track[0].channels > 0 ? res->track[0].channels : 1;
    else
        s->channels = 1;
}

static void sink_pcm_internal(void* user, int track, int samples, const s16* pcm) {
    INTERNAL_SINK* s = (INTERNAL_SINK*)user;
    (void)track;
    if (s->dump) {
        int ch = s->channels > 0 ? s->channels : 1;
        fwrite(pcm, sizeof(s16), (size_t)samples * (size_t)ch, s->dump);
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: audio_diff <our.dll> <file.bik> [orig.dll]\n");
        return 2;
    }

    HMODULE ho = LoadLibraryA(argv[1]);
    HMODULE hm = LoadLibraryA(resolve_orig(argc >= 4 ? argv[3] : NULL));
    if (!ho || !hm) {
        fprintf(stderr, "LoadLibrary failed ours=%p (err=%lu) orig=%p (err=%lu)\n",
                (void*)ho, GetLastError(), (void*)hm, GetLastError());
        return 1;
    }

    PFN_Open        o_open  = (PFN_Open)GetProcAddress(ho, "_BinkOpen@8");
    PFN_Open        m_open  = (PFN_Open)GetProcAddress(hm, "_BinkOpen@8");
    PFN_Close       o_close = (PFN_Close)GetProcAddress(ho, "_BinkClose@4");
    PFN_Close       m_close = (PFN_Close)GetProcAddress(hm, "_BinkClose@4");
    PFN_DoFrame     o_do    = (PFN_DoFrame)GetProcAddress(ho, "_BinkDoFrame@4");
    PFN_DoFrame     m_do    = (PFN_DoFrame)GetProcAddress(hm, "_BinkDoFrame@4");
    PFN_Next        o_next  = (PFN_Next)GetProcAddress(ho, "_BinkNextFrame@4");
    PFN_Next        m_next  = (PFN_Next)GetProcAddress(hm, "_BinkNextFrame@4");
    PFN_OpenTrack   o_ot    = (PFN_OpenTrack)GetProcAddress(ho, "_BinkOpenTrack@8");
    PFN_OpenTrack   m_ot    = (PFN_OpenTrack)GetProcAddress(hm, "_BinkOpenTrack@8");
    PFN_CloseTrack  o_ct    = (PFN_CloseTrack)GetProcAddress(ho, "_BinkCloseTrack@4");
    PFN_CloseTrack  m_ct    = (PFN_CloseTrack)GetProcAddress(hm, "_BinkCloseTrack@4");
    PFN_GetTrackData o_gtd  = (PFN_GetTrackData)GetProcAddress(ho, "_BinkGetTrackData@8");
    PFN_GetTrackData m_gtd  = (PFN_GetTrackData)GetProcAddress(hm, "_BinkGetTrackData@8");

    if (!o_open || !m_open || !o_do || !m_do || !o_ot || !m_ot || !o_gtd || !m_gtd) {
        fprintf(stderr, "missing export\n");
        return 1;
    }

    HBINK bo = o_open(argv[2], 0);
    HBINK bm = m_open(argv[2], 0);
    if (!bo || !bm) {
        fprintf(stderr, "open failed ours=%p orig=%p\n", (void*)bo, (void*)bm);
        return 1;
    }

    unsigned nt     = *(unsigned*)((unsigned char*)bm + 0xF0);
    unsigned frames = *(unsigned*)((unsigned char*)bm + 8);

    void** to = calloc(nt ? nt : 1, sizeof(void*));
    void** tm = calloc(nt ? nt : 1, sizeof(void*));
    s16* bufO = malloc(PCM_CAP);
    s16* bufM = malloc(PCM_CAP);
    if (!to || !tm || !bufO || !bufM) { fprintf(stderr, "oom\n"); return 1; }

    for (unsigned t = 0; t < nt; t++) {
        to[t] = o_ot(bo, (int)t);
        tm[t] = m_ot(bm, (int)t);
    }

    /* AUDIO_DIFF_DUMP=<prefix> writes <prefix>.ours.pcm / <prefix>.orig.pcm
       (s16le, frames back to back) for offline localisation of a drift. */
    const char* dumpPrefix = getenv("AUDIO_DIFF_DUMP");
    FILE* fO = NULL;
    FILE* fM = NULL;
    if (dumpPrefix && *dumpPrefix) {
        char path[1024];
        snprintf(path, sizeof path, "%s.ours.pcm", dumpPrefix);
        fO = fopen(path, "wb");
        snprintf(path, sizeof path, "%s.orig.pcm", dumpPrefix);
        fM = fopen(path, "wb");
    }

    int fails = 0;
    unsigned long long diffs = 0, samples = 0;
    for (unsigned i = 0; i < frames; i++) {
        if (o_do(bo) != 0 || m_do(bm) != 0) {
            fprintf(stderr, "DoFrame failed at %u\n", i);
            fails = 1; break;
        }
        for (unsigned t = 0; t < nt; t++) {
            if (!to[t] || !tm[t]) continue;
            int bo_bytes = o_gtd(to[t], bufO);
            int bm_bytes = m_gtd(tm[t], bufM);
            if (bo_bytes != bm_bytes) {
                fprintf(stderr, "MISMATCH track=%u frame=%u: bytes ours=%d orig=%d\n",
                        t, i, bo_bytes, bm_bytes);
                fails = 1; goto done;
            }
            if (bo_bytes > 0) samples += (unsigned)bo_bytes / 2;
            if (fO && fM && bo_bytes > 0) {
                fwrite(bufO, 1, (size_t)bo_bytes, fO);
                fwrite(bufM, 1, (size_t)bo_bytes, fM);
            }
            if (bo_bytes > 0 && memcmp(bufO, bufM, bo_bytes) != 0) {
                for (int k = 0; k + 1 < bo_bytes; k += 2) {
                    if (((unsigned char*)bufO)[k]     != ((unsigned char*)bufM)[k] ||
                        ((unsigned char*)bufO)[k + 1] != ((unsigned char*)bufM)[k + 1]) {
                        if (diffs < 8)
                            fprintf(stderr, "DIFF track=%u frame=%u sample=%d gidx=%llu: ours=%04X orig=%04X\n",
                                    t, i, k / 2, (unsigned long long)(samples + k / 2),
                                    ((unsigned char*)bufO)[k] | (((unsigned char*)bufO)[k + 1] << 8),
                                    ((unsigned char*)bufM)[k] | (((unsigned char*)bufM)[k + 1] << 8));
                        diffs++;
                        fails = 1;
                    }
                }
            }
        }
        if (i + 1 < frames) { o_next(bo); m_next(bm); }
    }

    /* Internal full-accumulator dump: walk the container and decode packets
       with our bink_audio decoder, writing the complete PCM (including the
       overlap-add tail beyond the duration cap) to <prefix>.internal.pcm.
       This complements the API-path comparison above, which is capped by
       trackBytes and cannot see the tail samples. */
    if (dumpPrefix && *dumpPrefix) {
        char ipath[1024];
        snprintf(ipath, sizeof ipath, "%s.internal.pcm", dumpPrefix);
        FILE* fi = fopen(ipath, "wb");
        if (fi) {
            INTERNAL_SINK sink;
            AUDIO_WALK_RESULT ires;
            memset(&sink, 0, sizeof(sink));
            sink.dump = fi;
            /* Re-open our DLL's audio via the container walk. */
            int irc = audio_walk(argv[2], 0, -1, sink_ready_internal, sink_pcm_internal, &sink, &ires);
            if (irc != 0)
                fprintf(stderr, "audio_diff: internal walk failed (rc=%d)\n", irc);
            fclose(fi);
            fprintf(stderr, "audio_diff: wrote full accumulator to %s (%llu samples)\n",
                    ipath, (unsigned long long)ires.samples);
        }
    }

done:
    for (unsigned t = 0; t < nt; t++) {
        if (to[t] && o_ct) o_ct(to[t]);
        if (tm[t] && m_ct) m_ct(tm[t]);
    }
    if (fO) fclose(fO);
    if (fM) fclose(fM);
    free(to); free(tm); free(bufO); free(bufM);
    if (o_close) o_close(bo);
    if (m_close) m_close(bm);

    if (!fails)
        printf("audio_diff: %u track(s), %u frame(s), %llu sample(s) - bit-exact OK\n",
               nt, frames, samples);
    else
        fprintf(stderr, "audio_diff: %llu of %llu sample(s) differ\n", diffs, samples);
    return fails ? 1 : 0;
}