#pragma once
#ifndef BINK_DEBLOCK_H
#define BINK_DEBLOCK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void deblock_plane(uint8_t* plane, int stride, int width, int height);

#ifdef __cplusplus
}
#endif

#endif /* BINK_DEBLOCK_H */
