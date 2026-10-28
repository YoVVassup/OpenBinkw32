#include "bink_config.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

BinkConfig g_binkConfig = {
    .deblocking = 0,
    .deblock_passes = 2,
    .deblock_thresh = 12,
    .use_ffmpeg = 0,
    .ffmpeg_codec = "",
    .format = "auto",
    .blit_mode = "10q"
};

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    char* end = s + strlen(s) - 1;
    while (end > s && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) *end-- = 0;
    return s;
}

void bink_config_load(BinkConfig* cfg, const char* path) {
    if (!cfg || !path) return;
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* p = trim(line);
        if (*p == '#' || *p == '[' || *p == 0) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* key = trim(p);
        char* val = trim(eq + 1);
        if (strcmp(key, "deblocking") == 0) cfg->deblocking = atoi(val);
        else if (strcmp(key, "deblock_passes") == 0) cfg->deblock_passes = atoi(val);
        else if (strcmp(key, "deblock_thresh") == 0) cfg->deblock_thresh = atoi(val);
        else if (strcmp(key, "use_ffmpeg") == 0) cfg->use_ffmpeg = atoi(val);
        else if (strcmp(key, "ffmpeg_codec") == 0) strncpy(cfg->ffmpeg_codec, val, sizeof(cfg->ffmpeg_codec) - 1);
        else if (strcmp(key, "format") == 0) strncpy(cfg->format, val, sizeof(cfg->format) - 1);
        else if (strcmp(key, "blit_mode") == 0) strncpy(cfg->blit_mode, val, sizeof(cfg->blit_mode) - 1);
    }
    fclose(f);
}
