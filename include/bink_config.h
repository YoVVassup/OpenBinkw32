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
} BinkConfig;

void bink_config_load(BinkConfig* cfg, const char* path);
extern BinkConfig g_binkConfig;

#ifdef __cplusplus
}
#endif

#endif
