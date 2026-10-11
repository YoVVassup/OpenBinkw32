#pragma once
#ifndef BINK_CONFIG_H
#define BINK_CONFIG_H

typedef struct {
    int deblocking;
    int deblock_passes;
    int deblock_thresh;
    int use_ffmpeg;
    char ffmpeg_codec[64];
    char format[32];
} BinkConfig;

void bink_config_load(BinkConfig* cfg, const char* path);
extern BinkConfig g_binkConfig;

#endif
