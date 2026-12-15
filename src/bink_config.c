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
    .blit_mode = "10q",
    .log = 0,
    .simd = "auto"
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
        else if (strcmp(key, "deblock_passes") == 0) {
            int v = atoi(val);
            if (v < 1) v = 1; if (v > 3) v = 3;
            cfg->deblock_passes = v;
        }
        else if (strcmp(key, "deblock_thresh") == 0) {
            int v = atoi(val);
            if (v < 4) v = 4; if (v > 20) v = 20;
            cfg->deblock_thresh = v;
        }
        else if (strcmp(key, "use_ffmpeg") == 0) cfg->use_ffmpeg = atoi(val) ? 1 : 0;
        else if (strcmp(key, "ffmpeg_codec") == 0) snprintf(cfg->ffmpeg_codec, sizeof(cfg->ffmpeg_codec), "%s", val);
        else if (strcmp(key, "format") == 0) snprintf(cfg->format, sizeof(cfg->format), "%s", val);
        else if (strcmp(key, "blit_mode") == 0) snprintf(cfg->blit_mode, sizeof(cfg->blit_mode), "%s", val);
        else if (strcmp(key, "log") == 0) cfg->log = atoi(val) ? 1 : 0;
        else if (strcmp(key, "simd") == 0) snprintf(cfg->simd, sizeof(cfg->simd), "%s", val);
    }
    fclose(f);
}

/* Map the ini simd string to a tier cap: -1 = auto (CPU detect), 0 = off,
 * 1 = sse2, 2 = sse41, 3 = avx2. Unknown/empty values fall back to auto. */
static int simd_cap(void) {
    const char* s = g_binkConfig.simd;
    if (!s || !*s || strcmp(s, "auto") == 0) return -1;
    if (strcmp(s, "off") == 0) return 0;
    if (strcmp(s, "sse2") == 0) return 1;
    if (strcmp(s, "sse41") == 0) return 2;
    if (strcmp(s, "avx2") == 0) return 3;
    return -1;
}

int bink_simd_allows(int tier) {
    int cap = simd_cap();
    return cap < 0 || cap >= tier;
}
