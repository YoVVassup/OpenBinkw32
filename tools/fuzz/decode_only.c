/*
 * tools/fuzz/decode_only.c
 *
 * Decoder-only CI smoke mode for binkw32.dll: no reference DLL, no oracle.
 *
 *   fuzz --decode-only FILE.bik
 *
 * Loads binkw32.dll from the executable's directory (or the normal search
 * path), decodes every video frame, and exits 0 only if all frames decoded
 * without a read error.
 *
 * Video-only: Bink 1 audio is pushed to a registered sound system, so this
 * mode does not exercise audio.
 *
 * The DLL is loaded dynamically (not linked) to keep fuzz.exe free of an
 * import dependency: --child/--campaign must be able to load either our DLL
 * or the original 1.0q DLL into a clean process.
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include "binkw32.h"   /* BINKSTRUCT, BINKSURFACE32 */

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef void  (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef void  (__stdcall *PFN_NextFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef int   (__stdcall *PFN_GetError)(void);

/* BinkGetError returns the error string as an s32 pointer value. */
static const char* error_text(PFN_GetError geterr)
{
    const char* s = (const char*)(intptr_t)geterr();
    return (s && s[0]) ? s : "(no error text)";
}

int decode_only(const char* path)
{
    HMODULE lib;
    PFN_Open p_open;
    PFN_Close p_close;
    PFN_DoFrame p_do;
    PFN_NextFrame p_next;
    PFN_Copy p_copy;
    PFN_GetError p_err;
    BINKSTRUCT* b;
    unsigned char* buf = NULL;
    size_t pitch = 0, bufsize = 0;
    u32 i, frames, width, height;
    int rc = 1;

    lib = LoadLibraryA("binkw32.dll");
    if (!lib) {
        fprintf(stderr, "decode_only: LoadLibraryA(binkw32.dll) failed: %lu\n",
                (unsigned long)GetLastError());
        return 1;
    }

    p_open  = (PFN_Open)     GetProcAddress(lib, "_BinkOpen@8");
    p_close = (PFN_Close)    GetProcAddress(lib, "_BinkClose@4");
    p_do    = (PFN_DoFrame)  GetProcAddress(lib, "_BinkDoFrame@4");
    p_next  = (PFN_NextFrame)GetProcAddress(lib, "_BinkNextFrame@4");
    p_copy  = (PFN_Copy)     GetProcAddress(lib, "_BinkCopyToBuffer@28");
    p_err   = (PFN_GetError) GetProcAddress(lib, "_BinkGetError@0");

    if (!p_open || !p_close || !p_do || !p_next || !p_copy || !p_err) {
        fprintf(stderr, "decode_only: missing exports in binkw32.dll\n");
        FreeLibrary(lib);
        return 1;
    }

    b = (BINKSTRUCT*)p_open(path, 0);
    if (!b) {
        fprintf(stderr, "decode_only: BinkOpen failed for %s: %s\n",
                path, error_text(p_err));
        FreeLibrary(lib);
        return 1;
    }

    frames = b->NumFrames;
    width  = b->Width;
    height = b->Height;

    if (frames == 0) {
        fprintf(stderr, "decode_only: %s has zero frames\n", path);
        goto done;
    }
    if (width == 0 || height == 0) {
        fprintf(stderr, "decode_only: invalid dimensions %ux%u: %s\n",
                (unsigned)width, (unsigned)height, error_text(p_err));
        goto done;
    }

    /* Overflow-safe size for 32-bit size_t (MSVC x86). */
    pitch = (size_t)width * 4u;
    if (pitch / 4u != (size_t)width || (size_t)height > SIZE_MAX / pitch) {
        fprintf(stderr, "decode_only: frame too large (%ux%u)\n",
                (unsigned)width, (unsigned)height);
        goto done;
    }
    bufsize = pitch * (size_t)height;

    buf = (unsigned char*)malloc(bufsize);
    if (!buf) {
        fprintf(stderr, "decode_only: out of memory (%zu bytes)\n", bufsize);
        goto done;
    }

    for (i = 0; i < frames; ++i) {
        /* Non-zero => frame was not decoded (read error / past EOF). */
        if (p_do(b) != 0) {
            fprintf(stderr, "decode_only: BinkDoFrame failed at %u/%u: %s\n",
                    (unsigned)i, (unsigned)frames, error_text(p_err));
            goto done;
        }
        if (b->ReadError) {
            fprintf(stderr, "decode_only: ReadError at %u/%u: %s\n",
                    (unsigned)i, (unsigned)frames, error_text(p_err));
            goto done;
        }

        /* BINKSURFACE32 = 32bpp BGRx; pitch is width*4. */
        (void)p_copy(b, buf, (int)pitch, (int)height, 0, 0, BINKSURFACE32);

        if (i + 1u < frames)
            p_next(b);
    }

    fprintf(stderr, "decode_only: %s ok (%u frames, %ux%u)\n",
            path, (unsigned)frames, (unsigned)width, (unsigned)height);
    rc = 0;

done:
    free(buf);
    p_close(b);
    FreeLibrary(lib);
    return rc;
}
