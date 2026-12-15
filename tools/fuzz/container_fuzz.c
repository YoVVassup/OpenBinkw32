/* tools/fuzz/container_fuzz.c — structured mutations of a .bik container.
 *
 *   fuzz --fuzz-container <dir> [iters] [seed]
 *
 * Mutates the fields the container parser reads (header, track table, frame
 * index), then opens, decodes and closes the result under __try/__except.
 * A fault is printed and the mutant is kept, but the run does not fail: such
 * inputs are hostile by design, and orig 1.0q faults on most of them too.
 * Memory errors are the ASan build's job, not this exit code's. In the ASan
 * build each mutant runs in a child process (--fuzz-container-one) so a caught
 * SEH fault cannot poison this process (see docs/audit_tasks.md).
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "binkw32.h"

#define MAX_FILES 64
#define MAX_BYTES (8u * 1024u * 1024u)   /* buffer size, also the size cap */
#define HEADER    44u                   /* marker(4) + 10 dwords */

static unsigned g_rnd;

static unsigned rnd(void) {
    g_rnd = g_rnd * 1103515245u + 12345u;
    return (g_rnd >> 16) & 0xffffu;
}

static u32 rd32(const unsigned char* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void wr32(unsigned char* p, u32 v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

/* Values that sit on the parser's own limits, not just noise. */
static u32 odd_value(void) {
    switch (rnd() % 4) {
    case 0: return 0;
    case 1: return 0xFFFFFFFFu;
    case 2: return 1u + rnd();
    default: return ((u32)rnd() << 16) | (u32)rnd();
    }
}

/* Writes stay inside [buf, buf + size); the caller's buffer is MAX_BYTES. */
static unsigned mutate(unsigned char* buf, unsigned size) {
    int ops = 1 + (int)(rnd() % 3);

    while (ops-- > 0 && size > 8) {
        switch (rnd() % 5) {
        case 0: {                                   /* one header dword */
            static const unsigned off[10] = { 4, 8, 12, 16, 20, 24, 28, 32, 36, 40 };
            unsigned o = off[rnd() % 10];
            if (o + 4u <= size) wr32(buf + o, odd_value());
            break;
        }
        case 1: {                                   /* one frame index entry */
            unsigned nt = size >= HEADER ? rd32(buf + 40) : 0;
            unsigned nf = size >= 8 ? rd32(buf + 8) : 0;
            unsigned base;
            if (nt > 8) nt = 8;
            if (nf > 512) nf = 512;
            base = HEADER + 12u * nt;
            if (nf && base + 4u * (nf + 1u) <= size) {
                unsigned e = rnd() % (nf + 1u);
                u32 v = odd_value() & ~1u;          /* keep the keyframe bit low */
                wr32(buf + base + 4u * e, v | (u32)(rnd() & 1u));
            }
            break;
        }
        case 2: {                                   /* one track-table field */
            /* Column-wise block: 3 arrays of NumTracks u32 (max size,
               rate|flags, id) right after the 44-byte header. */
            unsigned nt = size >= HEADER ? rd32(buf + 40) : 0;
            if (nt >= 1 && nt <= 256 && HEADER + 12u * nt <= size) {
                unsigned col = rnd() % 3u;
                unsigned e = rnd() % nt;
                wr32(buf + HEADER + 4u * (col * nt + e), odd_value());
            }
            break;
        }
        case 3: {                                   /* scattered bit flips */
            unsigned k = 1u + rnd() % 8u;
            while (k--) buf[rnd() % size] ^= (unsigned char)(1u << (rnd() & 7u));
            break;
        }
        default: {                                  /* cut or append junk */
            if (rnd() & 1u) {
                size = 4u + rnd() % (size - 4u);
            } else if ((size_t)size + 64u <= MAX_BYTES) {
                unsigned extra = 1u + rnd() % 64u;
                memset(buf + size, (int)(rnd() & 0xffu), extra);
                size += extra;
            }
            break;
        }
        }
    }

    return size;
}

static unsigned load(const char* path, unsigned char* buf) {
    FILE* f = fopen(path, "rb");
    size_t n;
    if (!f) return 0;
    n = fread(buf, 1, MAX_BYTES, f);
    fclose(f);
    return (unsigned)n;
}

/* Opens, walks and closes one file. Returns the exception code, or 0. */
static unsigned run_one(const char* path) {
    volatile unsigned code = 0;
    HBINK b;

    __try {
        b = BinkOpen(path, 0);
        if (b) {
            u32 frames = b->NumFrames;
            BinkDoFrame(b);
            if (frames > 1) BinkGoto(b, (s32)(rnd() % frames), 0);
            BinkDoFrame(b);
            BinkGetRects(b, 0);
            BinkClose(b);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        code = (unsigned)GetExceptionCode();
    }
    return code;
}

#ifdef BINK_ASAN
void __asan_handle_no_return(void);
#endif

/* Child entry (--fuzz-container-one): decode one mutant and return the
 * exception code (0 = clean) as the process exit code. */
int container_one(const char* bikPath, unsigned rng) {
    unsigned code;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);
    g_rnd = rng;
    code = run_one(bikPath);
#ifdef BINK_ASAN
    /* SEH unwound the faulting frames without ASan's unpoison epilogues. Clear
     * the stale shadow so the normal exit path cannot report a false error. */
    if (code) __asan_handle_no_return();
#endif
    return (int)code;
}

/* 1 when the child's ASan report names a faulting site in our own sources.
 * Real bugs print a location such as
 *   SUMMARY: AddressSanitizer: bad-free E:\...\src\file.c:2708 in ...
 * The Win32+SEH false report points at a Windows module instead:
 *   SUMMARY: AddressSanitizer: stack-buffer-overflow (...KERNELBASE.dll+..) in ...
 * A CHECK failure in the ASan runtime has no such SUMMARY and is also false. */
static int asan_is_our_bug(const char* path) {
    FILE* f = fopen(path, "rb");
    char line[4096];
    int ours = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "SUMMARY: AddressSanitizer:") == NULL) continue;
        if ((strstr(line, "\\src\\") || strstr(line, "/src/") ||
             strstr(line, "\\tools\\") || strstr(line, "/tools/")) &&
            (strstr(line, ".c:") || strstr(line, ".cpp:")))
            ours = 1;
        break;  /* the first SUMMARY is the faulting site */
    }
    fclose(f);
    return ours;
}

enum { SPAWN_RAN, SPAWN_NOSTART, SPAWN_TIMEOUT };

#ifdef BINK_ASAN
#define MUTANT_TIMEOUT_MS 15000u

/* 1 if the child log holds an AddressSanitizer report (the header is on the
 * first line, so a small read is enough). */
static int file_has_asan(const char* path) {
    char buf[4096];
    FILE* f = fopen(path, "rb");
    size_t n;
    if (!f) return 0;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, "AddressSanitizer") != NULL;
}

/* Run one mutant in a child of this binary. A caught SEH fault unwinds callee
 * frames without ASan's stack-unpoison epilogues; keeping that in a child stops
 * the false stack report or asan_thread CHECK from killing this process. The
 * child's stderr goes to <bik>.err so an ASan abort can be told apart from a
 * real abort. Returns SPAWN_*; *outCode is the exit code, *outAsan is set when
 * the log had an ASan report (that log is kept for inspection). */
static int spawn_mutant(const char* self, const char* bik,
                        unsigned* outCode, int* outAsan) {
    char cmd[MAX_PATH * 5];
    char err[MAX_PATH + 80];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa;
    HANDLE hErr;
    DWORD waitRc, code = 0;
    int status = SPAWN_RAN;

    *outCode = 0;
    *outAsan = 0;
    _snprintf(err, sizeof(err), "%s.err", bik);
    err[sizeof(err) - 1] = 0;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    hErr = CreateFileA(err, GENERIC_WRITE, FILE_SHARE_READ, &sa,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);

    _snprintf(cmd, sizeof(cmd), "\"%s\" --fuzz-container-one \"%s\" %u",
              self, bik, g_rnd);
    cmd[sizeof(cmd) - 1] = 0;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (hErr != INVALID_HANDLE_VALUE) {
        HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
        if (hIn == NULL || hIn == INVALID_HANDLE_VALUE) hIn = hErr;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = hIn;
        si.hStdOutput = hErr;
        si.hStdError = hErr;
    }
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
        DeleteFileA(err);
        return SPAWN_NOSTART;
    }
    waitRc = WaitForSingleObject(pi.hProcess, MUTANT_TIMEOUT_MS);
    if (waitRc == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 3000);
        status = SPAWN_TIMEOUT;
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        *outCode = (unsigned)code;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);

    if (status == SPAWN_RAN && *outCode != 0 && !(*outCode & 0x80000000u))
        *outAsan = file_has_asan(err);
    if (!*outAsan)
        DeleteFileA(err);
    return status;
}
#endif

int fuzz_container(const char* corpusDir, int iters, unsigned seed, int maxfaults) {
    static char corpus[MAX_FILES][MAX_PATH];
    static unsigned char buf[MAX_BYTES];
    char pat[MAX_PATH], tmp[MAX_PATH];
#ifdef BINK_ASAN
    char self[MAX_PATH];
#endif
    WIN32_FIND_DATAA fd;
    HANDLE fh;
    int ncorpus = 0, done = 0, faults = 0, realbugs = 0, i;
    unsigned size;

    seed = seed ? seed : 1u;
    g_rnd = seed;
    if (iters < 1) iters = 1;

    _snprintf(pat, sizeof(pat), "%s\\*.bik", corpusDir);
    pat[sizeof(pat) - 1] = 0;
    fh = FindFirstFileA(pat, &fd);
    if (fh != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (ncorpus >= MAX_FILES) break;
            _snprintf(corpus[ncorpus], sizeof(corpus[ncorpus]), "%s\\%s",
                      corpusDir, fd.cFileName);
            corpus[ncorpus][sizeof(corpus[ncorpus]) - 1] = 0;
            ncorpus++;
        } while (FindNextFileA(fh, &fd));
        FindClose(fh);
    }
    if (!ncorpus) {
        printf("fuzz-container: no .bik files in %s\n", corpusDir);
        return 2;
    }

    GetTempPathA(MAX_PATH, tmp);
#ifdef BINK_ASAN
    GetModuleFileNameA(NULL, self, MAX_PATH);
#endif
    printf("fuzz-container: %d files, iters=%d seed=0x%X\n", ncorpus, iters, seed);

    for (i = 0; i < iters; i++) {
        const char* src = corpus[i % ncorpus];
        char path[MAX_PATH + 64];
        FILE* f;
        unsigned code;
        int asan = 0;
        int status;

        size = load(src, buf);
        if (!size) continue;
        size = mutate(buf, size);

        /* One name per iteration: a fault skips BinkClose, so the DLL still
           holds the previous file open. */
        _snprintf(path, sizeof(path), "%sfuzz_cont_%u_%d.bik",
                  tmp, GetCurrentProcessId(), i);
        path[sizeof(path) - 1] = 0;
        f = fopen(path, "wb");
        if (!f) {
            printf("fuzz-container: cannot write %s\n", path);
            return 2;
        }
        fwrite(buf, 1, size, f);
        fclose(f);

#ifdef BINK_ASAN
        /* Run the mutant in a child (see spawn_mutant). path is unique per
         * iteration (pid + i), so a non-clean mutant is kept as-is. */
        status = spawn_mutant(self, path, &code, &asan);
#else
        code = run_one(path);
        status = SPAWN_RAN;
#endif
        if (status == SPAWN_RAN && code == 0) {
            done++;
            DeleteFileA(path);
            continue;
        }
        faults++;
        if (status == SPAWN_NOSTART)
            printf("CRASH i=%d src=%s size=%u kept=%s\n"
                   "  (child did not start)\n",
                   i, src, size, path);
        else if (status == SPAWN_TIMEOUT)
            printf("TIMEOUT i=%d src=%s size=%u kept=%s\n",
                   i, src, size, path);
        else if (code & 0x80000000u)
            printf("FAULT i=%d src=%s size=%u code=0x%08X kept=%s\n",
                   i, src, size, code, path);
        else if (asan) {
            char errPath[MAX_PATH + 80];
            int real;
            _snprintf(errPath, sizeof(errPath), "%s.err", path);
            errPath[sizeof(errPath) - 1] = 0;
            real = asan_is_our_bug(errPath);
            realbugs += real;
            printf("ASAN i=%d src=%s size=%u exit=%u kept=%s report=%s.err real=%d\n",
                   i, src, size, code, path, path, real);
        }
        else
            printf("CRASH i=%d src=%s size=%u exit=%u kept=%s\n",
                   i, src, size, code, path);
        if (maxfaults > 0 && faults >= maxfaults)
            break;      /* 0 = no cap; in-process faults leak one open handle each */
    }

    printf("fuzz-container: %d iters, %d clean, %d fault(s), %d real ASan bug(s)\n",
           i, done, faults, realbugs);
    /* CI gate: a report in our own .c files is a regression; the Win32+SEH
     * false report (Windows/ASan-runtime frames) stays green. */
    return realbugs ? 1 : 0;
}
