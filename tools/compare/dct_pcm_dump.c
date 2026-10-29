// ============================================================================
// dct_pcm_dump.c — decode one Bink audio track straight from the bitstream
//
// The public BinkOpenTrack keeps orig's 0x8000 gate, so DCT tracks (0x1000)
// are unreachable through the DLL API even though BinkOpen sets a decoder up
// for every track. This tool links the same sources as the DLL, walks the
// frames itself and calls bink_audio_* directly, so a DCT track can be dumped
// as raw interleaved s16le and compared against FFmpeg's binkaudio_dct.
//
//   dct_pcm_dump <in.bik> <out.pcm> [track=0] [maxFrames=0]
//
// prints one line:
//   rate=<Hz> ch=<n> dct=<0|1> samples=<n> bytes=<n> crc=<XXXXXXXX>
// ============================================================================

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "../include/binkw32.h"
#include "../include/bink_audio.h"

static u32 fnv(u32 h, const void* data, size_t n) {
    const u8* p = (const u8*)data;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

int main(int argc, char** argv) {
    const char* inPath;
    const char* outPath;
    int wantTrack, maxFrames;
    HBINK b;
    u32 packed, rate, flags, nt, frames, i, crc;
    int useDct, channels;
    BINKAUDIO audio;
    FILE* out;
    HANDLE hFile;
    u8* frameBuf = NULL;
    u32 frameCap = 0;
    long long bytes = 0, samples = 0;

    if (argc < 3) {
        fprintf(stderr, "usage: dct_pcm_dump <in.bik> <out.pcm> [track=0] [maxFrames=0]\n");
        return 2;
    }
    inPath = argv[1];
    outPath = argv[2];
    wantTrack = argc > 3 ? atoi(argv[3]) : 0;
    maxFrames = argc > 4 ? atoi(argv[4]) : 0;

    b = BinkOpen(inPath, 0);
    if (!b) { fprintf(stderr, "BinkOpen failed\n"); return 1; }

    nt = b->NumTracks;
    printf("file=%s w=%u h=%u frames=%u nt=%u\n",
           inPath, b->Width, b->Height, b->NumFrames, nt);

    if (!b->TrackSizes || !b->FrameOffsets || !b->FileHandle ||
        wantTrack < 0 || (u32)wantTrack >= nt) {
        fprintf(stderr, "no track %d\n", wantTrack);
        BinkClose(b);
        return 1;
    }

    packed = b->TrackSizes[wantTrack];
    rate = packed >> 16;
    flags = packed & 0xFFFF;
    useDct = (flags & 0x1000) != 0;
    channels = (flags & 0x2000) ? 2 : 1;
    if (rate == 0) rate = 22050;
    printf("track=%d rate=%u ch=%d dct=%d flags=0x%X max=%u id=%u\n",
           wantTrack, rate, channels, useDct, flags,
           b->TrackMaxSizes ? b->TrackMaxSizes[wantTrack] : 0,
           b->TrackIDs ? b->TrackIDs[wantTrack] : 0);

    memset(&audio, 0, sizeof(audio));
    if (!bink_audio_init(&audio, (int)rate, channels, useDct)) {
        fprintf(stderr, "bink_audio_init failed\n");
        BinkClose(b);
        return 1;
    }

    out = fopen(outPath, "wb");
    if (!out) { fprintf(stderr, "cannot write %s\n", outPath); BinkClose(b); return 1; }

    hFile = (HANDLE)b->FileHandle;
    frames = b->NumFrames;
    if (maxFrames > 0 && (u32)maxFrames < frames) frames = (u32)maxFrames;
    crc = 2166136261u;

    for (i = 0; i < frames; i++) {
        u32 absOffset = (b->FrameOffsets[i] & 0xFFFFFFFE) + b->HandleBaseOffset;
        u32 frameEnd = (i + 1 < b->NumFrames)
            ? ((b->FrameOffsets[i + 1] & 0xFFFFFFFE) + b->HandleBaseOffset)
            : b->FileSize;
        u32 frameSize, rem;
        u8* p;
        u32 t;
        DWORD got = 0;
        LARGE_INTEGER li;

        if (frameEnd <= absOffset) continue;
        frameSize = frameEnd - absOffset;
        if (frameSize > frameCap) {
            u8* grown = (u8*)realloc(frameBuf, frameSize);
            if (!grown) break;
            frameBuf = grown;
            frameCap = frameSize;
        }
        li.QuadPart = absOffset;
        if (!SetFilePointerEx(hFile, li, NULL, FILE_BEGIN)) break;
        if (!ReadFile(hFile, frameBuf, frameSize, &got, NULL) || got != frameSize) break;

        // Each frame is [u32 audioSize][audioSize bytes] per track, then video.
        p = frameBuf;
        rem = frameSize;
        for (t = 0; t < nt && rem >= 4; t++) {
            u32 audioSize = *(u32*)p;
            p += 4; rem -= 4;
            if (audioSize > rem) break;
            if (t == (u32)wantTrack && audioSize >= 8) {
                int decoded = bink_audio_decode(&audio, p + 4, (int)audioSize - 4);
                int s, ch;
                for (s = 0; s < decoded; s++) {
                    s16 tmp[8];
                    for (ch = 0; ch < channels && ch < 8; ch++) {
                        float* plane = bink_audio_get_output(&audio, ch);
                        float sample = plane[s] * 32768.0f;
                        long r = lrintf(sample);
                        if (r > 32767) r = 32767;
                        if (r < -32768) r = -32768;
                        tmp[ch] = (s16)r;
                    }
                    crc = fnv(crc, tmp, (size_t)channels * sizeof(s16));
                    fwrite(tmp, sizeof(s16), (size_t)channels, out);
                    bytes += (long long)channels * (long long)sizeof(s16);
                    samples++;
                }
            }
            p += audioSize;
            rem -= audioSize;
        }
    }

    free(frameBuf);
    fclose(out);
    bink_audio_free(&audio);
    printf("rate=%u ch=%d dct=%d samples=%lld bytes=%lld crc=%08X\n",
           rate, channels, useDct, samples, bytes, crc);
    BinkClose(b);
    return 0;
}
