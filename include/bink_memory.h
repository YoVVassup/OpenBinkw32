#pragma once
#ifndef BINK_MEMORY_H
#define BINK_MEMORY_H

#ifdef __cplusplus
extern "C" {
#endif

extern void* (*g_mallocFunc)(unsigned int);
extern void (*g_freeFunc)(void*);
extern void* g_memOwner;

void* bink_malloc(unsigned int size);
void  bink_free(void* ptr);
void  bink_memory_shutdown(void);
unsigned char* bink_stage_alloc(unsigned int size);
void* bink_plane_alloc(unsigned int size, int* guarded);
void  bink_plane_free(void* ptr, int guarded);

#ifdef __cplusplus
}
#endif

#endif /* BINK_MEMORY_H */
