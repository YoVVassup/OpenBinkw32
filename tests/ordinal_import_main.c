// ============================================================================
// ordinal_import_main.c — smoke test for the ordinal-import path.
//
// Linked against an import library built with NONAME (ordinal) entries, so
// every call below resolves through the DLL's ordinal table rather than by
// name. Returns 0 on success.
// ============================================================================

#include <stdio.h>
#include <windows.h>
#include "../include/binkw32.h"

int main(void) {
    // BinkLogoAddress is a plain (no-arg) export; a nonzero return proves
    // the ordinal import resolved to the real function.
    void* logo = BinkLogoAddress();
    if (!logo) {
        fprintf(stderr, "BinkLogoAddress returned NULL (ordinal import broken?)\n");
        return 1;
    }
    // BinkOpen on a missing file must return NULL, not crash.
    HBINK b = BinkOpen("C:\\\\no_such_file.bik", 0);
    if (b) {
        fprintf(stderr, "BinkOpen unexpectedly succeeded\n");
        BinkClose(b);
        return 1;
    }
    // _BinkGetError / _radmalloc smoke (different ordinals).
    if (radmalloc(16) == NULL) {
        fprintf(stderr, "radmalloc returned NULL\n");
        return 1;
    }
    printf("ordinal_import: OK (logo=%p)\n", logo);
    return 0;
}
