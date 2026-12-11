/* tools/fuzz/container_libfuzzer.c — libFuzzer entry point for the container
   parser. Compile with clang-cl and -fsanitize=fuzzer (and optionally
   -fsanitize=address) to fuzz bink_container_open on raw .bik bytes:

       clang-cl /nologo /fsanitize=fuzzer,address tools/fuzz/container_libfuzzer.c \
           <library sources> /I include /link /SAFESEH:NO

   The harness feeds the fuzzer's buffer straight to BinkOpen via the
   BINKFROMMEMORY flag, so no temp file is needed. */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "binkw32.h"

#ifdef __cplusplus
extern "C" {
#endif

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 44 || size > (8u * 1024u * 1024u)) return 0;

    /* BINKFROMMEMORY: the filename argument is the caller's file image. */
    HBINK b = BinkOpen((const char*)data, 0x4000000u);
    if (b) {
        __try {
            BinkDoFrame(b);
            if (b->NumFrames > 1) BinkGoto(b, 0, 0);
            BinkDoFrame(b);
            BinkGetRects(b, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        BinkClose(b);
    }
    return 0;
}

#ifdef __cplusplus
}
#endif
EOF