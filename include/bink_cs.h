#pragma once
#ifndef BINK_CS_H
#define BINK_CS_H

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

void audio_cs_enter(void);
void audio_cs_leave(void);

void handle_cs_enter(void);
void handle_cs_leave(void);

#ifdef __cplusplus
}
#endif

#endif /* BINK_CS_H */
