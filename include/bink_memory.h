#pragma once
// ============================================================================
// bink_memory.h — the library's RADSetMemory-aware allocator pair
//
// Defined in binkw32.c. Everything that owns library memory must go through
// this pair: handing bink_free a plain malloc/calloc pointer (or vice versa)
// frees it with the wrong allocator once the application has installed
// RADSetMemory hooks. BinkClose releases the video planes with bink_free, so
// the decoders allocate them with bink_malloc.
// ============================================================================

#ifdef __cplusplus
extern "C" {
#endif

void* bink_malloc(unsigned int size);
void  bink_free(void* ptr);

#ifdef __cplusplus
}
#endif
