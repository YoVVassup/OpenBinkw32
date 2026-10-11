#pragma once
#ifndef BINK_LOG_H
#define BINK_LOG_H

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

extern FILE* g_binkLog;

/* BINK_LOG / BINK_FFLUSH — null-safe wrappers around g_binkLog.
 * When logging is off (g_binkLog == NULL, the default), the macro
 * compiles to a single NULL check — zero formatting cost in hot
 * decode loops. Replaces ~124 raw fprintf(g_binkLog, ...) sites
 * that dominated decompT when the log file was open. */
#define BINK_LOG(...)  do { if (g_binkLog) fprintf(g_binkLog, __VA_ARGS__); } while (0)
#define BINK_FFLUSH()  do { if (g_binkLog) fflush(g_binkLog); } while (0)

void bink_log_init(void);

#ifdef __cplusplus
}
#endif

#endif /* BINK_LOG_H */
