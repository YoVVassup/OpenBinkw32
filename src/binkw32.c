// ============================================================================
// binkw32.c — Main DLL entry point and API dispatch
// ============================================================================

#include "binkw32.h"
#include "bink_audio.h"
#include "bink_video_decoder.h"
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Simple waveOut audio output
// ============================================================================

#define BINK_AUDIO_BUFFERS 4
#define BINK_AUDIO_BUFFER_SAMPLES 2048

// Forward declarations for memory and log functions (defined later)
void* bink_malloc(unsigned int size);
void bink_free(void* ptr);
extern FILE* g_binkLog;

static HWAVEOUT g_waveOut = NULL;
static WAVEHDR g_waveHdr[BINK_AUDIO_BUFFERS];
static s16* g_waveData[BINK_AUDIO_BUFFERS];
static int g_waveHead = 0;
static int g_waveSampleRate = 0;
static int g_waveChannels = 0;

static void bink_audio_output_init(int sampleRate, int channels) {
    if (g_binkLog) { fprintf(g_binkLog, "  bink_audio_output_init ENTER: sr=%d ch=%d g_waveOut=%p\n",
        sampleRate, channels, (void*)(uintptr_t)g_waveOut); fflush(g_binkLog); }
    if (g_waveOut) return;
    g_waveSampleRate = sampleRate;
    g_waveChannels = channels;

    WAVEFORMATEX wfx = {0};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = channels;
    wfx.nSamplesPerSec = sampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = channels * 2;
    wfx.nAvgBytesPerSec = sampleRate * wfx.nBlockAlign;

    if (waveOutOpen(&g_waveOut, WAVE_MAPPER, (WAVEFORMATEX*)&wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g_waveOut = NULL;
        if (g_binkLog) { fprintf(g_binkLog, "  waveOutOpen FAILED\n"); fflush(g_binkLog); }
        return;
    }
    if (g_binkLog) { fprintf(g_binkLog, "  waveOutOpen OK: g_waveOut=%p\n", (void*)(uintptr_t)g_waveOut); fflush(g_binkLog); }

    for (int i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        g_waveData[i] = (s16*)bink_malloc(BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16));
        memset(g_waveData[i], 0, BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16));
        memset(&g_waveHdr[i], 0, sizeof(WAVEHDR));
        g_waveHdr[i].lpData = (LPSTR)g_waveData[i];
        g_waveHdr[i].dwBufferLength = BINK_AUDIO_BUFFER_SAMPLES * channels * sizeof(s16);
        g_waveHdr[i].dwFlags = WHDR_DONE;
        waveOutPrepareHeader(g_waveOut, &g_waveHdr[i], sizeof(WAVEHDR));
    }
    g_waveHead = 0;
    if (g_binkLog) { fprintf(g_binkLog, "  waveOut OK: %dHz %dch\n", sampleRate, channels); fflush(g_binkLog); }
}

static void bink_audio_output_write(const s16* samples, int numSamples) {
    static int writeCount = 0;
    writeCount++;
    if (g_binkLog && writeCount <= 5) {
        int nonzero = 0;
        int total = numSamples * g_waveChannels;
        for (int i = 0; i < total; i++) {
            if (samples[i] != 0) nonzero++;
        }
        fprintf(g_binkLog, "  audio_output_write #%d: samples=%d, nonzero=%d/%d\n",
            writeCount, numSamples, nonzero, total);
        fflush(g_binkLog);
    }
    if (g_binkLog && writeCount == 100) {
        fprintf(g_binkLog, "  audio_output_write #100 reached\n");
        fflush(g_binkLog);
    }
    if (!g_waveOut) return;

    int copySamples = numSamples;
    if (copySamples > BINK_AUDIO_BUFFER_SAMPLES)
        copySamples = BINK_AUDIO_BUFFER_SAMPLES;

    memcpy(g_waveData[g_waveHead], samples, copySamples * g_waveChannels * sizeof(s16));
    g_waveHdr[g_waveHead].dwBytesRecorded = copySamples * g_waveChannels * sizeof(s16);
    g_waveHdr[g_waveHead].dwFlags &= ~(WHDR_DONE | WHDR_INQUEUE);
    MMRESULT res = waveOutWrite(g_waveOut, &g_waveHdr[g_waveHead], sizeof(WAVEHDR));

    if (g_binkLog && writeCount <= 3) {
        fprintf(g_binkLog, "  waveOutWrite #%d: samples=%d, res=%u, flags=0x%x\n",
            writeCount, copySamples, res, g_waveHdr[g_waveHead].dwFlags);
        fflush(g_binkLog);
    }

    g_waveHead = (g_waveHead + 1) % BINK_AUDIO_BUFFERS;
}

static void bink_audio_output_close(void) {
    if (!g_waveOut) return;
    waveOutReset(g_waveOut);
    for (int i = 0; i < BINK_AUDIO_BUFFERS; i++) {
        waveOutUnprepareHeader(g_waveOut, &g_waveHdr[i], sizeof(WAVEHDR));
        if (g_waveData[i]) { bink_free(g_waveData[i]); g_waveData[i] = NULL; }
    }
    waveOutClose(g_waveOut);
    g_waveOut = NULL;
}

// ============================================================================
// Forward declarations from implementation modules
// ============================================================================

int bink_container_open(BINKSTRUCT* bink, const char* filename, u32 flags);
void bink_container_close(BINKSTRUCT* bink);
int bink_video_decode_frame(BINKSTRUCT* bink);
int bink_video_decode_plane(BINKSTRUCT* bink, int plane);
void bink_video_goto(BINKSTRUCT* bink, int frame);
int bink_video_should_skip(BINKSTRUCT* bink);
void bink_blit_to_buffer(BINKSTRUCT* bink, void* buffer, int pitch,
    int height, int x, int y, int flags);

// ============================================================================
// DLL state
// ============================================================================

static HMODULE g_hModule = NULL;
static char g_errorString[256] = "";

// Global audio state — decoders stored here, not in BINKSTRUCT (layout mismatch)
#define MAX_BINK_HANDLES 16
typedef struct {
    void* bink;
    void** decoders;
    void** buffers;
    u32 numTracks;
    u32 bufSize;
} AudioState;
static AudioState g_audioState[MAX_BINK_HANDLES];
static int g_audioStateCount = 0;

static int audio_state_find(void* bink) {
    for (int i = 0; i < g_audioStateCount; i++)
        if (g_audioState[i].bink == bink) return i;
    return -1;
}

static int audio_state_add(void* bink) {
    if (g_audioStateCount >= MAX_BINK_HANDLES) return -1;
    g_audioState[g_audioStateCount].bink = bink;
    g_audioState[g_audioStateCount].decoders = NULL;
    g_audioState[g_audioStateCount].buffers = NULL;
    g_audioState[g_audioStateCount].numTracks = 0;
    g_audioState[g_audioStateCount].bufSize = 0;
    return g_audioStateCount++;
}

static void audio_state_remove(void* bink) {
    int idx = audio_state_find(bink);
    if (idx < 0) return;
    if (g_audioState[idx].decoders) {
        for (u32 i = 0; i < g_audioState[idx].numTracks; i++) {
            if (g_audioState[idx].decoders[i]) {
                bink_audio_free((BINKAUDIO*)g_audioState[idx].decoders[i]);
                bink_free(g_audioState[idx].decoders[i]);
            }
        }
        bink_free(g_audioState[idx].decoders);
    }
    if (g_audioState[idx].buffers) {
        for (u32 i = 0; i < g_audioState[idx].numTracks; i++) {
            if (g_audioState[idx].buffers[i]) bink_free(g_audioState[idx].buffers[i]);
        }
        bink_free(g_audioState[idx].buffers);
    }
    g_audioState[idx] = g_audioState[g_audioStateCount - 1];
    g_audioStateCount--;
}
static void* (*g_mallocFunc)(unsigned int) = NULL;
static void (*g_freeFunc)(void*) = NULL;
FILE* g_binkLog = NULL;
static const char* g_lastFunc = "none";
static int g_lastOrd = 0;
static void* g_soundOpenFunc = NULL;
static void* g_soundParam = NULL;
static s32 g_soundTrack = 0;
static s32 g_videoOnOff = 1;
static s32 g_soundOnOff = 1;
static s32 g_pauseState = 0;
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; \
     } while(0)
#define MARK_FUNC(name) do { g_lastFunc = name; \
     } while(0)

// ============================================================================
// Memory management
// ============================================================================

void* bink_malloc(u32 size) {
    if (g_mallocFunc) return g_mallocFunc(size);
    return malloc(size);
}

void bink_free(void* ptr) {
    if (g_freeFunc) g_freeFunc(ptr);
    else free(ptr);
}

void bink_log_init(void) {
    if (g_binkLog) return;
    char path[MAX_PATH];
    if (GetModuleFileNameA(NULL, path, MAX_PATH)) {
        char* lastSlash = strrchr(path, '\\');
        if (lastSlash) {
            strcpy_s(lastSlash + 1, MAX_PATH - (lastSlash + 1 - path), "bink.log");
            fopen_s(&g_binkLog, path, "w");
        }
    }
    if (!g_binkLog) {
        g_binkLog = fopen("bink.log", "w");
    }
}

// ============================================================================
// DLL entry point
// ============================================================================

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    (void)reserved;
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        g_waveOut = NULL;  // Reset on fresh load
        bink_log_init();
        if (g_binkLog) { fprintf(g_binkLog, "=== DLL_PROCESS_ATTACH ===\n"); fflush(g_binkLog); }
        break;
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}

// ============================================================================
// Error handling
// ============================================================================

s32 __stdcall BinkGetError(void) {
    LOG_ORD(21);
    return (s32)g_errorString;
}

void __stdcall BinkSetError(const char* error) {
    LOG_ORD(42);
    if (error) {
        strncpy_s(g_errorString, sizeof(g_errorString), error, _TRUNCATE);
    } else {
        g_errorString[0] = '\0';
    }
}

const char* __stdcall BinkGetErrorString(void) {
    return g_errorString;
}

// ============================================================================
// Core API: Open/Close
// ============================================================================

HBINK __stdcall BinkOpen(const char* filename, u32 flags) {
    LOG_ORD(34);
    BINKSTRUCT* bink;

    if (!(flags & 0x800000)) {
        if (!filename || filename[0] == '\0') {
            BinkSetError("No filename specified");
            return NULL;
        }
    }

    bink = (BINKSTRUCT*)bink_malloc(sizeof(BINKSTRUCT));
    if (!bink) {
        BinkSetError("Out of memory");
        return NULL;
    }
    memset(bink, 0, sizeof(BINKSTRUCT));
    // Don't set offset 492 to -1 — let audio system work naturally
    if (!bink_container_open(bink, filename, flags)) {
        bink_free(bink);
        return NULL;
    }
    // Initialize audio decoders for each track — store in global state (BINKSTRUCT layout mismatch)
    if (bink->NumTracks > 0) {
        // Reset waveOut for new video
        if (g_waveOut) {
            bink_audio_output_close();
        }
        int si = audio_state_add(bink);
        if (si >= 0) {
            g_audioState[si].numTracks = bink->NumTracks;
            g_audioState[si].decoders = (void**)bink_malloc(bink->NumTracks * sizeof(void*));
            g_audioState[si].buffers = (u8**)bink_malloc(bink->NumTracks * sizeof(u8*));
            memset(g_audioState[si].decoders, 0, bink->NumTracks * sizeof(void*));
            memset(g_audioState[si].buffers, 0, bink->NumTracks * sizeof(u8*));

            if (g_binkLog) {
                fprintf(g_binkLog, "BinkOpen: %u audio tracks found\n", bink->NumTracks);
                fflush(g_binkLog);
            }

            for (u32 i = 0; i < bink->NumTracks; i++) {
                // TrackSizes packs: upper 16 bits = sample rate, lower 16 bits = flags
                u32 packed = bink->TrackSizes ? bink->TrackSizes[i] : 0;
                u32 sampleRate = packed >> 16;
                u32 trackFlags = packed & 0xFFFF;
                if (sampleRate == 0) sampleRate = 22050;
                int useDct = (trackFlags & 0x1000) ? 1 : 0;
                int channels = (trackFlags & 0x2000) ? 2 : 1;

                if (g_binkLog) {
                    fprintf(g_binkLog, "  track %u: packed=0x%08x flags=0x%x sr=%u ch=%d dct=%d\n",
                        i, packed, trackFlags, sampleRate, channels, useDct);
                    fflush(g_binkLog);
                }
                BINKAUDIO* audio = (BINKAUDIO*)bink_malloc(sizeof(BINKAUDIO));
                if (audio) {
                    bink_audio_init(audio, sampleRate, channels, useDct);
                    int blockSize = bink_audio_get_block_size(audio);
                    u32 bufSize = blockSize * channels * sizeof(s16);
                    s16* buf = (s16*)bink_malloc(bufSize);
                    memset(buf, 0, bufSize);
                    g_audioState[si].decoders[i] = audio;
                    g_audioState[si].buffers[i] = buf;
                    g_audioState[si].bufSize = bufSize;
                }
            }
        }
    }

    // Initialize video decoder
    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)bink_malloc(sizeof(BINKVIDEODECODER));
    if (dec) {
        memset(dec, 0, sizeof(BINKVIDEODECODER));
        if (bink_video_decoder_init(dec, bink->Width, bink->Height)) {
            bink->VideoDecoder = dec;
            bink->yStride = dec->yStride;
            bink->uvStride = dec->uvStride;
        } else {
            bink_free(dec);
        }
    }

    return bink;
}

HBINK __stdcall BinkOpenWithOptions(const char* filename, u32 flags, void* unused) {
    (void)unused;
    return BinkOpen(filename, flags);
}

void __stdcall BinkClose(HBINK bink) { LOG_ORD(16);
    if (g_binkLog) { fprintf(g_binkLog, "BinkClose(%p) NumTracks=%u AudioDecoders=%p\n",
        bink, bink ? bink->NumTracks : 0, bink ? (void*)bink->AudioDecoders : NULL); fflush(g_binkLog); }
    if (!bink) { return; }

    BinkPause(bink, 1);

    if (bink->BackgroundThread == 1) {
        bink->BackgroundThread = 0;
        while (!bink->BackgroundThread) Sleep(1);
    }

    // Free audio from global state
    audio_state_remove(bink);

    bink_container_close(bink);

    if (bink->YPlane) { bink_free(bink->YPlane); bink->YPlane = NULL; }
    if (bink->UPlane) { bink_free(bink->UPlane); bink->UPlane = NULL; }
    if (bink->VPlane) { bink_free(bink->VPlane); bink->VPlane = NULL; }

    if (bink->VideoDecoder) {
        bink_video_decoder_free((BINKVIDEODECODER*)bink->VideoDecoder);
        bink_free(bink->VideoDecoder);
        bink->VideoDecoder = NULL;
    }

    // Close waveOut
    bink_audio_output_close();

    memset(bink, 0, 0x3A0);
    bink_free(bink);
}

// ============================================================================
// Core API: Video decoding
// ============================================================================

s32 __stdcall BinkDoFrame(HBINK bink) { LOG_ORD(20);
    if (!bink) return 0;

    BINKVIDEODECODER* dec = (BINKVIDEODECODER*)bink->VideoDecoder;
    if (g_binkLog) {
        fprintf(g_binkLog, "DF:%p F=%d N=%u\n", dec, bink->FrameNum, bink->NumFrames);
        fflush(g_binkLog);
    }
    if (dec) {
        if (bink->FileHandle && bink->FrameOffsets && bink->FrameNum < (s32)bink->NumFrames) {
            u32 frameOffset = bink->FrameOffsets[bink->FrameNum] & 0xFFFFFFFE;
            u32 absOffset = frameOffset + bink->HandleBaseOffset;

            // Allocate Y/U/V planes if needed
            if (!bink->YPlane && bink->Width > 0 && bink->Height > 0) {
                int yS = ((bink->Width + 15) & ~15);
                int uvS = (((bink->Width / 2) + 15) & ~15);
                int uvH = bink->Height / 2;
                bink->yStride = yS;
                bink->uvStride = uvS;
                bink->YPlane = (u8*)bink_malloc(yS * bink->Height + 4096);
                bink->UPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                bink->VPlane = (u8*)bink_malloc(uvS * uvH + 4096);
                if (bink->YPlane) memset(bink->YPlane, 0, yS * bink->Height);
                if (bink->UPlane) memset(bink->UPlane, 0, uvS * uvH);
                if (bink->VPlane) memset(bink->VPlane, 0, uvS * uvH);
            }

            if (absOffset > 0) {
                LARGE_INTEGER li;
                li.QuadPart = absOffset;
                SetFilePointerEx(bink->FileHandle, li, NULL, FILE_BEGIN);

                u32 frameEnd = (bink->FrameNum + 1 < (s32)bink->NumFrames)
                    ? (bink->FrameOffsets[bink->FrameNum + 1] & 0xFFFFFFFE) + bink->HandleBaseOffset
                    : bink->FileSize;
                u32 frameSize = frameEnd - absOffset;
                if (frameSize > 0 && frameSize < 1024 * 1024) {
                    u8* frameBuf = (u8*)bink_malloc(frameSize);
                    if (frameBuf) {
                        DWORD bytesRead = 0;
                        ReadFile(bink->FileHandle, frameBuf, frameSize, &bytesRead, NULL);

                        u8* videoData = frameBuf;
                        u32 videoSize = frameSize;
                        int si = audio_state_find(bink);
                        u32 numAudioTracks = (si >= 0) ? g_audioState[si].numTracks : 0;
                        if (numAudioTracks > 0 && g_binkLog) {
                            fprintf(g_binkLog, "  AUDIO: si=%d tracks=%u g_waveOut=%p frame=%u\n",
                                si, numAudioTracks, (void*)(uintptr_t)g_waveOut, bink->FrameNum);
                            fflush(g_binkLog);
                        }
                        for (u32 t = 0; t < numAudioTracks; t++) {
                            if (videoSize < 4) break;
                            u32 audioSize = *(u32*)videoData;
                            videoData += 4;
                            videoSize -= 4;
                            if (audioSize > videoSize) break;
                            if (g_binkLog && bink->FrameNum < 5) {
                                fprintf(g_binkLog, "  frame=%u audioSize=%u videoSize=%u\n", bink->FrameNum, audioSize, videoSize);
                                fflush(g_binkLog);
                            }
                            // Decode audio track from global state
                            if (g_audioState[si].decoders && g_audioState[si].decoders[t]) {
                                BINKAUDIO* audio = (BINKAUDIO*)g_audioState[si].decoders[t];
                                if (g_binkLog && audioSize > 0 && bink->FrameNum < 20) {
                                    fprintf(g_binkLog, "  audio[%d]: frame=%u size=%u first16=", t, bink->FrameNum, audioSize);
                                    for (int j = 0; j < 16 && j < (int)audioSize; j++)
                                        fprintf(g_binkLog, "%02x", videoData[j]);
                                    fprintf(g_binkLog, " sr=%d ch=%d dct=%d\n",
                                        audio->sampleRate, audio->channels, audio->useDct);
                                    fflush(g_binkLog);
                                }
                                if (audioSize >= 8) {
                                    bink_audio_decode(audio, videoData + 4, audioSize - 4);
                                    // Initialize waveOut on first audio decode
                                    if (!g_waveOut) {
                                        int outputRate = audio->useDct ? audio->sampleRate : (audio->sampleRate / audio->channels);
                                        bink_audio_output_init(outputRate, audio->channels);
                                    }
                                    // Output decoded audio to waveOut
                                    if (g_waveOut) {
                                        int samplesPerChannel = bink_audio_get_block_size(audio);
                                        int channels = audio->channels;
                                        int totalSamples = samplesPerChannel * channels;
                                        s16* pcmBuf = (s16*)bink_malloc(totalSamples * sizeof(s16));
                                        if (pcmBuf) {
                                            for (int s = 0; s < samplesPerChannel; s++) {
                                                for (int ch = 0; ch < channels; ch++) {
                                                    float* plane = bink_audio_get_output(audio, ch);
                                                    float sample = plane[s] * 32768.0f;
                                                    if (sample > 32767.0f) sample = 32767.0f;
                                                    if (sample < -32768.0f) sample = -32768.0f;
                                                    pcmBuf[s * channels + ch] = (s16)sample;
                                                }
                                            }
                                            bink_audio_output_write(pcmBuf, samplesPerChannel);
                                            bink_free(pcmBuf);
                                        }
                                    }
                                    // Also copy to AudioBuffer for BinkGetTrackData
                                    if (g_audioState[si].buffers && g_audioState[si].buffers[t]) {
                                        int samplesPerChannel = bink_audio_get_block_size(audio);
                                        int channels = audio->channels;
                                        s16* out = (s16*)g_audioState[si].buffers[t];
                                        for (int s = 0; s < samplesPerChannel; s++) {
                                            for (int ch = 0; ch < channels; ch++) {
                                                float* plane = bink_audio_get_output(audio, ch);
                                                float sample = plane[s] * 32768.0f;
                                                if (sample > 32767.0f) sample = 32767.0f;
                                                if (sample < -32768.0f) sample = -32768.0f;
                                                out[s * channels + ch] = (s16)sample;
                                            }
                                        }
                                    }
                                } // if audioSize >= 8
                            }
                            videoData += audioSize;
                            videoSize -= audioSize;
                        }

                        BINKBITSTREAM bs = {0};
                        bs.buffer = videoData;
                        bs.bufferRemaining = videoSize;
                        bink_video_decoder_decode_frame(dec, &bs);

                        int W = bink->Width;
                        int H = bink->Height;
                        int yS = dec->yStride;
                        int uvS = dec->uvStride;
                        int uvW = W / 2, uvH = H / 2;

                        for (int y = 0; y < H; y++)
                            memcpy(bink->YPlane + y * yS, dec->yPlane + y * yS, W);
                        for (int y = 0; y < uvH; y++) {
                            memcpy(bink->UPlane + y * uvS, dec->uPlane + y * uvS, uvW);
                            memcpy(bink->VPlane + y * uvS, dec->vPlane + y * uvS, uvW);
                        }

                        bink_free(frameBuf);
                    }
                }
            }

            // Gray fallback if Y is still all zeros
            if (bink->YPlane && bink->Width > 0 && bink->Height > 0) {
                int yS = bink->yStride ? bink->yStride : bink->Width;
                int nonzero = 0;
                for (u32 i = 0; i < bink->Width && i < 100; i++)
                    if (bink->YPlane[i]) nonzero++;
                if (nonzero == 0) {
                    for (u32 row = 0; row < bink->Height; row++)
                        memset(bink->YPlane + row * yS, 128, bink->Width);
                    int uvS = bink->uvStride ? bink->uvStride : (bink->Width / 2);
                    int uvW = bink->Width / 2;
                    int uvH = bink->Height / 2;
                    for (u32 row = 0; row < (u32)uvH; row++) {
                        memset(bink->UPlane + row * uvS, 128, uvW);
                        memset(bink->VPlane + row * uvS, 128, uvW);
                    }
                }
            }
        }
    } else {
        bink_video_decode_frame(bink);
    }

    return 0;
}

s32 __stdcall BinkDoFramePlane(HBINK bink, s32 plane) {
    if (!bink) return 0;
    return bink_video_decode_plane(bink, plane);
}

void __stdcall BinkNextFrame(HBINK bink) { LOG_ORD(33);
    if (!bink) return;
    bink->FrameNum++;
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        bink->FrameNum = 0;
    }
}

s32 __stdcall BinkWait(HBINK bink) { LOG_ORD(53);
    if (!bink) return 0;
    return bink_video_should_skip(bink);
}

void __stdcall BinkGoto(HBINK bink, s32 frame, s32 flags) { LOG_ORD(30);
    if (!bink) return;
    (void)flags;
    bink_video_goto(bink, frame);
}

s32 __stdcall BinkGetKeyFrame(HBINK bink, s32 frame, s32 flags) { if (!bink) return 0;
    (void)flags;
    for (int i = frame; i >= 0; i--) {
        if (bink->FrameOffsets && (bink->FrameOffsets[i] & 1)) {
            return i;
        }
    }
    return 0;
}

// ============================================================================
// Core API: Copy to buffer
// ============================================================================

s32 __stdcall BinkCopyToBuffer(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 flags) {
    LOG_ORD(18);
    if (!bink || !buffer) return 0;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    return 1;
}

s32 __stdcall BinkCopyToBufferRect(HBINK bink, void* buffer, s32 pitch,
    s32 height, s32 x, s32 y, s32 srcX, s32 srcY,
    s32 srcWidth, s32 srcHeight, s32 flags) {
    if (!bink || !buffer) return 0;
    (void)srcX; (void)srcY; (void)srcWidth; (void)srcHeight;
    bink_blit_to_buffer(bink, buffer, pitch, height, x, y, flags);
    return 1;
}

s32 __stdcall BinkGetRects(HBINK bink, s32 flags) {
    if (!bink) return 0;
    (void)flags;
    return 0;
}

// ============================================================================
// Info API
// ============================================================================

void __stdcall BinkGetSummary(HBINK bink, BINKSUMMARY* summary) { if (!bink || !summary) return;
    memset(summary, 0, 0x7C);
    s32* b = (s32*)bink;
    s32* s = (s32*)summary;
    s[0] = b[0];          // Width
    s[1] = b[1];          // Height
    s[3] = b[147];        // FrameRate
    s[4] = b[148];        // FrameRateDiv
    s[5] = b[5];          // FileFrameRate
    s[6] = b[6];          // FileFrameRateDiv
    s[7] = b[146];        // TotalFrames
    s[8] = b[2];          // FrameCount
    s[9] = b[128];        // FramesPlayed
    s[11] = b[218];       // AudioLanguages
    s[12] = b[219];       // SubtitleLanguages
    s[13] = b[145];       // ReadErrorCount
    s[14] = b[80];        // OpenFlags
    s[15] = b[143];       // MaxFrameSize
    s[16] = b[144];       // AverageFrameSize
    s[17] = b[81];        // FrameRates
    s[18] = b[82];        // FrameRatesDiv
    s[19] = (b[77] > 0 && b[79] >= 0)
        ? (s32)(1000ULL * (u32)b[77] / ((u32)b[79] + 1))
        : b[0];           // ActualRate (computed)
    s[20] = b[136];       // IFrameCount
    s[21] = b[138];       // PFrameCount
    s[22] = b[137];       // BFrameCount
    s[23] = b[139];       // DroppedFrames
    s[27] = b[83];        // VideoBitrate
    s[28] = b[84];        // AudioBitrate
    s[29] = b[61];        // SlowestFrame
    s[30] = b[62] + 1;    // SlowestFrameNum
}

void __stdcall BinkGetRealtime(HBINK bink, BINKSUMMARY* summary, s32 gran) {
    if (!bink || !summary) return;
    BinkGetSummary(bink, summary);
    (void)gran;
}

void __stdcall BinkGetPalette(HBINK bink) { (void)bink; }

s32 __stdcall BinkGetFrameBuffersInfo(HBINK bink, void* info) {
    if (!bink || !info) return 0;
    memset(info, 0, 64);
    return 1;
}

s32 __stdcall BinkRegisterFrameBuffers(HBINK bink, void* buffers) {
    if (!bink) return 0;
    (void)buffers;
    return 1;
}

// ============================================================================
// Stubs
// ============================================================================

static u8 g_logoData[64] = {0};
s32 __stdcall BinkLogoAddress(void) { return (s32)(uintptr_t)g_logoData; }
void __stdcall BinkFreeGlobals(void) {
    if (g_binkLog) {
        fprintf(g_binkLog, "BinkFreeGlobals called!\n");
        fflush(g_binkLog);
        fclose(g_binkLog);
        g_binkLog = NULL;
    }
}

void __stdcall BinkGetPlatformInfo(void* info) {
    if (info) memset(info, 0, 32);
}

s32 __stdcall BinkSetSoundSystem(void* func, s32 param) {
    LOG_ORD(49);
    g_soundOpenFunc = func;
    g_soundParam = (void*)(intptr_t)param;
    return 1;
}

void __stdcall BinkOpenDirectSound(void* param) { LOG_ORD(35); (void)param; g_soundParam = param; }
void __stdcall BinkOpenWaveOut(void* param) { LOG_ORD(38); (void)param; }
void __stdcall BinkOpenMiles(void* param) { LOG_ORD(36); (void)param; }

s32 __stdcall BinkOpenTrack(HBINK bink, s32 track) { LOG_ORD(37);
    if (!bink || track < 0 || (u32)track >= bink->NumTracks) return 0;
    bink->AudioTrackOpened = track;
    return 1;
}

void __stdcall BinkCloseTrack(HBINK bink) { LOG_ORD(17);
    if (!bink) return;
    bink->AudioTrackOpened = -1;
}

s32 __stdcall BinkGetTrackData(HBINK bink, s32 track) { LOG_ORD(26);
    if (!bink || track < 0 || (u32)track >= bink->NumTracks) return 0;
    if (!bink->AudioDecoders || !bink->AudioBuffers) return 0;
    if (!bink->AudioDecoders[track]) return 0;
    return (s32)(uintptr_t)bink->AudioBuffers[track];
}

s32 __stdcall BinkGetTrackType(HBINK bink, s32 track) {
    LOG_ORD(29); (void)track;
    if (!bink) return 0;
    return 0x61;
}

s32 __stdcall BinkGetTrackMaxSize(HBINK bink, s32 track) {
    LOG_ORD(28);
    if (!bink || track < 0 || (u32)track >= bink->NumTracks) return 0;
    return (s32)bink->AudioBufferSize;
}

s32 __stdcall BinkGetTrackID(HBINK bink, s32 track) {
    LOG_ORD(27);
    if (!bink || track < 0 || (u32)track >= bink->NumTracks || !bink->TrackIDs) return 0;
    return (s32)bink->TrackIDs[track];
}

void __stdcall BinkSetVolume(HBINK bink, s32 volume) { LOG_ORD(52);
    if (!bink) return;
    ((s32*)bink)[692/4] = volume;
}
void __stdcall BinkSetPan(HBINK bink, s32 pan) { LOG_ORD(46);
    if (!bink) return;
    ((s32*)bink)[696/4] = pan;
}
void __stdcall BinkSetSpeakerVolumes(HBINK bink, s32* volumes, s32 numBins, s32* volumes2, s32 numBins2) {
    if (!bink) return;
    (void)volumes; (void)numBins; (void)volumes2; (void)numBins2;
}
s32 __stdcall BinkSetSoundTrack(HBINK bink) { LOG_ORD(50);
    if (!bink) return 0;
    return 1;
}
s32 __stdcall BinkSetSoundTrack4(HBINK bink) {
    if (!bink) return 0;
    return 1;
}
void __stdcall BinkSetSoundOnOff(HBINK bink, s32 on) { LOG_ORD(48);
    if (!bink) return;
    g_soundOnOff = on;
    ((s32*)bink)[564/4] = on;
}
void __stdcall BinkSetVideoOnOff(HBINK bink, s32 on) { LOG_ORD(51);
    if (!bink) return;
    g_videoOnOff = on;
    ((s32*)bink)[564/4] = on;
}
void __stdcall BinkPause(HBINK bink, s32 pause) { LOG_ORD(39);
    if (!bink) return;
    g_pauseState = pause;
    ((s32*)bink)[252/4] = pause;
}
void __stdcall BinkSetWillLoop(HBINK bink, s32 loop) {
    if (!bink) return;
    ((s32*)bink)[560/4] = loop;
}
void __stdcall BinkService(HBINK bink) { LOG_ORD(41);
    if (!bink) return;
    if (bink->FrameNum >= (s32)bink->NumFrames) {
        bink->FrameNum = 0;
    }
}
static u32 g_lastFrameTime = 0;
s32 __stdcall BinkShouldSkip(HBINK bink) {
    if (!bink) return 0;

    // If paused, always skip (wait)
    if (bink->Paused) return 1;

    u32 now = (u32)RADTimerRead();

    // Calculate target frame interval from FrameRate/FrameRateDiv
    u32 targetMs = 16; // default ~60fps
    if (bink->FrameRate > 0 && bink->FrameRateDiv > 0) {
        targetMs = (1000 * bink->FrameRateDiv) / bink->FrameRate;
    }

    // Initialize timing on first call
    if (g_lastFrameTime == 0) {
        g_lastFrameTime = now;
        return 0;
    }

    u32 elapsed = now - g_lastFrameTime;
    if (elapsed < targetMs) {
        return 1; // Not time yet — caller should wait
    }

    // Time to decode — update timestamp ONLY when returning 0
    // This prevents multiple BinkWait calls per frame from resetting the timer
    g_lastFrameTime = now;
    return 0;
}

void __stdcall BinkSetIO(void* func) { LOG_ORD(44); (void)func; }
void __stdcall BinkSetFrameRate(HBINK bink, s32 rate) { LOG_ORD(43);
    if (!bink) return;
    bink->FrameRate = rate;
}
void __stdcall BinkSetSimulate(s32 speed) { LOG_ORD(47); g_lastFrameTime = (u32)RADTimerRead(); }
void __stdcall BinkSetIOSize(s32 size) { LOG_ORD(45); (void)size; }
void __stdcall BinkSetFileOffset(HBINK bink, s32 offset) {
    if (!bink) return;
    bink->HandleBaseOffset = offset;
}
void __stdcall BinkSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
    }

s32 __stdcall BinkDDSurfaceType(void* param) {
    LOG_ORD(19);
    if (!param) return 10;
    typedef HRESULT (__stdcall *GetPixelFormat_t)(void*, void*);
    void** vtbl = *(void***)param;
    GetPixelFormat_t pGetPixelFormat = (GetPixelFormat_t)vtbl[22];
    if (pGetPixelFormat) {
        unsigned char ddpf[32] = {0};
        *(unsigned long*)ddpf = sizeof(ddpf);
        HRESULT hr = pGetPixelFormat(param, ddpf);
        if (hr >= 0) {
            unsigned long bits  = *(unsigned long*)(ddpf + 12);
            unsigned long rmask = *(unsigned long*)(ddpf + 16);
            unsigned long gmask = *(unsigned long*)(ddpf + 20);
            unsigned long bmask = *(unsigned long*)(ddpf + 24);
            if (bits == 16) {
                if (rmask == 0xF800 && gmask == 0x07E0 && bmask == 0x001F) return 10;
                if (rmask == 0x7C00 && gmask == 0x03E0 && bmask == 0x001F) return 11;
            } else if (bits == 24) {
                if (rmask == 0xFF0000) return 2;
                return 1;
            } else if (bits == 32) {
                if (rmask == 0xFF0000 && gmask == 0x00FF00 && bmask == 0x0000FF) return 3;
                return 4;
            } else if (bits == 8) {
                return 0;
            }
        }
    }
    return 10;
}

s32 __stdcall BinkDX8SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkDX9SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkBufferOpen(void* param, s32 w, s32 h, s32 flags) { (void)param; (void)w; (void)h; (void)flags; return 0; }
void __stdcall BinkBufferSetHWND(HBINK bink, void* hwnd) { LOG_ORD(10); (void)bink; (void)hwnd; }
s32 __stdcall BinkBufferClose(void* param) { LOG_ORD(4); (void)param; return 0; }
void __stdcall BinkBufferLock(void* param) { LOG_ORD(7); (void)param; }
void __stdcall BinkBufferUnlock(void* param) { LOG_ORD(14); (void)param; }
void __stdcall BinkBufferSetResolution(void* param, s32 w, s32 h) { LOG_ORD(12); (void)param; (void)w; (void)h; }
void __stdcall BinkBufferCheckWinPos(void* param, s32* x, s32* y) { LOG_ORD(2); (void)param; (void)x; (void)y; }
void __stdcall BinkBufferSetOffset(void* param, s32 x, s32 y) { LOG_ORD(11); (void)param; (void)x; (void)y; }
void __stdcall BinkBufferBlit(void* param, void* buf, s32* rect) { LOG_ORD(1); (void)param; (void)buf; (void)rect; }
void __stdcall BinkBufferSetScale(void* param, s32 w, s32 h) { LOG_ORD(13); (void)param; (void)w; (void)h; }
s32 __stdcall BinkBufferGetDescription(void* param) { LOG_ORD(5); (void)param; return 0; }
s32 __stdcall BinkBufferGetError(void) { LOG_ORD(6); return 0; }
void __stdcall BinkBufferClear(void* param, s32 color) { LOG_ORD(3); (void)param; (void)color; }
s32 __stdcall BinkIsSoftwareCursor(void* param, s32* rect) { LOG_ORD(31); (void)param; (void)rect; return 0; }
void __stdcall BinkCheckCursor(void* a, void* b, void* c, void* d, void* e) { LOG_ORD(15); (void)a; (void)b; (void)c; (void)d; (void)e; }
void __stdcall BinkBufferSetDirectDraw(void* param, void* dd) { LOG_ORD(9); (void)param; (void)dd; }
s32 __stdcall BinkRestoreCursor(void* param) { LOG_ORD(40); (void)param; return 0; }

s32 __stdcall BinkStartAsyncThread(HBINK bink, s32 thread) { (void)bink; (void)thread; return 0; }
void __stdcall BinkDoFrameAsync(HBINK bink, void* callback, void* user) { (void)bink; (void)callback; (void)user; }
s32 __stdcall BinkDoFrameAsyncWait(HBINK bink, s32 wait) { (void)bink; (void)wait; return 0; }
void __stdcall BinkRequestStopAsyncThread(HBINK bink) { (void)bink; }
s32 __stdcall BinkWaitStopAsyncThread(HBINK bink) { (void)bink; return 0; }
s32 __stdcall BinkDoFrameAsyncMulti(HBINK* binks, s32 count, void* callback, void* user) { (void)binks; (void)count; (void)callback; (void)user; return 0; }

void __stdcall BinkSetMixBins(HBINK bink, s32 track, s32* bins, s32 numBins) { (void)bink; (void)track; (void)bins; (void)numBins; }
void __stdcall BinkSetMixBinVolumes(HBINK bink, s32 track, s32* bins, s32* volumes, s32 numBins) { (void)bink; (void)track; (void)bins; (void)volumes; (void)numBins; }

void __stdcall ExpandBink(u8* data, u32 size, u32* offsets, s32 numFrames,
    u32 largestFrame, u32* frameSizes, u32* compressedSizes,
    u32 totalCompressed, u32 numAudioTracks, u32* trackSizes,
    u32 flags, void* unused1, void* unused2, void* unused3) {
    (void)data; (void)size; (void)offsets; (void)numFrames;
    (void)largestFrame; (void)frameSizes; (void)compressedSizes;
    (void)totalCompressed; (void)numAudioTracks; (void)trackSizes;
    (void)flags; (void)unused1; (void)unused2; (void)unused3;
}

void __stdcall ExpandBundleSizes(u8* data, u32* sizes) { (void)data; (void)sizes; }
void __stdcall RADSetMemory(void* mallocFunc, void* freeFunc) {
    g_mallocFunc = mallocFunc;
    g_freeFunc = freeFunc;
    }
// ============================================================================
// Timer — high-precision using QueryPerformanceCounter (matches original)
// ============================================================================

static LARGE_INTEGER g_perfFrequency = {0};
static LARGE_INTEGER g_perfStart = {0};
static int g_perfInitialized = 0;

s32 __stdcall RADTimerRead(void) {
    if (!g_perfInitialized) {
        g_perfInitialized = 1;
        if (!QueryPerformanceFrequency(&g_perfFrequency)) {
            g_perfFrequency.QuadPart = 0;
        } else {
            QueryPerformanceCounter(&g_perfStart);
        }
    }
    if (g_perfFrequency.QuadPart) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (s32)((1000ULL * (now.QuadPart - g_perfStart.QuadPart)) / g_perfFrequency.QuadPart);
    }
    return (s32)GetTickCount();
}
void* __stdcall radmalloc(u32 size) { return bink_malloc(size); }
void __stdcall radfree(void* ptr) { bink_free(ptr); }

void __stdcall YUV_init(void* func) { (void)func; }
void __stdcall YUV_blit_16a1bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a1bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a4bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16a4bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_16bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_16bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_24rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32abpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32abpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32bpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32bpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32rabpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32rabpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }
void __stdcall YUV_blit_32rbpp(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_32rbpp_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_UYVY(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_UYVY_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YUY2(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YUY2_mask(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; }
void __stdcall YUV_blit_YV12(void* a, s32 b, s32 c, s32 d, void* e, s32 f, s32 g, s32 h, s32 i, s32 j, s32 k, s32 l, void* m) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; }

void __stdcall BinkUseTelemetry(void* param) { (void)param; }
void __stdcall BinkUseTmLite(void* param) { (void)param; }
s32 __stdcall BinkAllocateFrameBuffers(HBINK bink, void* info, s32 count) { (void)bink; (void)info; (void)count; return 0; }
s32 __stdcall BinkGetGPUDataBuffersInfo(HBINK bink, void* info) { (void)bink; (void)info; return 0; }
s32 __stdcall BinkRegisterGPUDataBuffers(HBINK bink, void* buffers) { (void)bink; (void)buffers; return 0; }
void __stdcall BinkSetOSFileCallbacks(void* callbacks) { (void)callbacks; }
void __stdcall BinkSetLowLevelFileCallbacks(void* callbacks) { (void)callbacks; }
void __stdcall BinkSetSoundSystem2(void* func, s32 param) { (void)func; (void)param; }
s32 __stdcall BinkUtilCPUs(void) { return 1; }
void __stdcall BinkUtilFree(void* ptr) { bink_free(ptr); }
void* __stdcall BinkUtilMalloc(u32 size) { return bink_malloc(size); }
void* __stdcall BinkUtilMutexCreate(void) { return CreateMutexA(NULL, FALSE, NULL); }
void __stdcall BinkUtilMutexDestroy(void* mutex) { if (mutex) CloseHandle(mutex); }
void __stdcall BinkUtilMutexLock(void* mutex) { if (mutex) WaitForSingleObject(mutex, INFINITE); }
void __stdcall BinkUtilMutexLockTimeOut(void* mutex, u32 timeout) { if (mutex) WaitForSingleObject(mutex, timeout); }
void __stdcall BinkUtilMutexUnlock(void* mutex) { if (mutex) ReleaseMutex(mutex); }
