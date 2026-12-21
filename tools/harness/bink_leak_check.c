/* ============================================================================
 * bink_leak_check — minimal open/close workload for external leak detectors.
 *
 * Usage: bink_leak_check <file.bik> [file.bik ...]
 *
 * Loads binkw32.dll from the executable directory and repeatedly opens and
 * closes every given file: each open mode (0 and BINKALPHA) runs alone and
 * as a concurrent pair of handles, for two rounds, so a leak in BinkOpen or
 * BinkClose cannot hide behind handle reuse. Files named bik_malformed_* may
 * either fail BinkOpen or open a safe handle; a missing file exercises the
 * early failure path.
 *
 * Designed to run under Dr. Memory (-leaks_only), see docs/leak-check.md.
 * No test framework is linked, so the only allocations come from the CRT,
 * the harness and the DLL.
 * ========================================================================== */

#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef void* HBINK;
typedef HBINK (__stdcall *pfn_BinkOpen)(const char*, unsigned int);
typedef void (__stdcall *pfn_BinkClose)(HBINK);

#define BINKALPHA 0x00100000u

static int is_malformed_fixture(const char* path) {
    return strstr(path, "bik_malformed_") != (const char*)NULL;
}

static void close_handle(pfn_BinkClose close_fn, HBINK* handle) {
    if (*handle) {
        close_fn(*handle);
        *handle = NULL;
    }
}

static int check_single(pfn_BinkOpen open_fn, pfn_BinkClose close_fn,
                        const char* path, unsigned int flags, int expect_open) {
    HBINK handle = open_fn(path, flags);
    if (!handle) {
        if (expect_open) {
            printf("FAIL: BinkOpen flags=0x%X failed: %s\n", flags, path);
            return 1;
        }
        return 0;
    }
    close_fn(handle);
    handle = NULL;
    return 0;
}

static int check_pair(pfn_BinkOpen open_fn, pfn_BinkClose close_fn,
                      const char* path, unsigned int flags) {
    HBINK first = open_fn(path, flags);
    HBINK second = first ? open_fn(path, flags) : NULL;
    int failed = (!first || !second);
    if (failed) {
        printf("FAIL: second concurrent BinkOpen flags=0x%X failed: %s\n",
               flags, path);
    }
    close_handle(close_fn, &second);
    close_handle(close_fn, &first);
    return failed;
}

int main(int argc, char** argv) {
    HMODULE dll;
    pfn_BinkOpen open_fn;
    pfn_BinkClose close_fn;
    int failures = 0;
    int i, round, mode;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <file.bik> [file.bik ...]\n", argv[0]);
        return 2;
    }

    dll = LoadLibraryA("binkw32.dll");
    if (!dll) {
        fprintf(stderr, "FAIL: LoadLibraryA(binkw32.dll): error %lu\n",
                GetLastError());
        return 1;
    }
    open_fn = (pfn_BinkOpen)(void*)GetProcAddress(dll, "_BinkOpen@8");
    close_fn = (pfn_BinkClose)(void*)GetProcAddress(dll, "_BinkClose@4");
    if (!open_fn || !close_fn) {
        fprintf(stderr, "FAIL: missing _BinkOpen@8 or _BinkClose@4\n");
        FreeLibrary(dll);
        return 1;
    }

    for (i = 1; i < argc; i++) {
        int expect_open = !is_malformed_fixture(argv[i]);
        for (round = 0; round < 2; round++) {
            for (mode = 0; mode < 2; mode++) {
                unsigned int flags = mode ? BINKALPHA : 0u;
                failures += check_single(open_fn, close_fn, argv[i], flags,
                                         expect_open);
                if (expect_open)
                    failures += check_pair(open_fn, close_fn, argv[i], flags);
            }
        }
    }

    {
        char temp[MAX_PATH];
        char missing[MAX_PATH];
        DWORD len = GetTempPathA(MAX_PATH, temp);
        if (len != 0 && len < MAX_PATH) {
            snprintf(missing, sizeof(missing),
                     "%sbink_leak_check_missing.bik", temp);
            DeleteFileA(missing);
            {
                HBINK handle = open_fn(missing, 0);
                if (handle) {
                    printf("FAIL: missing file opened: %s\n", missing);
                    close_handle(close_fn, &handle);
                    failures++;
                }
            }
        }
    }

    FreeLibrary(dll);
    if (failures) {
        printf("bink_leak_check: FAILED (%d failure(s))\n", failures);
        return 1;
    }
    printf("bink_leak_check: OK (%d file(s))\n", argc - 1);
    return 0;
}
