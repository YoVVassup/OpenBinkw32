#pragma once
#ifndef BINK_THREAD_H
#define BINK_THREAD_H

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (BINKAPI* BINKBGENTRY)(u32 bink, u32 arg);

void* bink_thread_spawn(BINKBGENTRY entry, u32 param, u32 arg3);
void bink_thread_free(void* pkg);
void BINKAPI bink_bg_loop(u32 binkU, u32 arg);

#ifdef __cplusplus
}
#endif

#endif /* BINK_THREAD_H */
