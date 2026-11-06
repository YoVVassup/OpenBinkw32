#pragma once
#ifndef BINK_CONFIG_H
#define BINK_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int deblocking;
    int deblock_passes;
    int deblock_thresh;
    int use_ffmpeg;
    char ffmpeg_codec[64];
    char format[32];
    char blit_mode[16];
    int log;              /* 1 = write bink.log (env BINK_LOG=1 also enables) */
    char simd[16];        /* auto | off | sse2 | sse41 | avx2 (max tier cap) */
} BinkConfig;

void bink_config_load(BinkConfig* cfg, const char* path);
/* tier: 1=sse2, 2=sse41, 3=avx2 — is the tier allowed under g_binkConfig.simd? */
int bink_simd_allows(int tier);
extern BinkConfig g_binkConfig;

#ifdef __cplusplus
}
#endif

#endif
