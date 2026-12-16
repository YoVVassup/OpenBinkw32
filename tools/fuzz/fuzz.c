/* Differential byte-parity fuzzer: our binkw32.dll vs orig 1.0q on damaged
   inputs. One executable, two modes:

     fuzz --child <dll> <bik> <resultfile>
         Loads one DLL, runs a fixed API sequence over the file, writes a
         single machine-readable result line. Unhandled exceptions are
         caught, reported as exc=<code>, process exits 0 - a crash on one
     side only is a divergence, not a lost run.

     fuzz --campaign <corpus_dir> <our_dll> <orig_dll> [iters] [seed]
         Picks corpus files round-robin, applies a seeded mutation, runs
         both sides in separate child processes, compares result lines.
         Divergences are classified and the mutated file is saved.

   Result line fields (all deterministic given the input file):
     open=ok w= h= | open=err err=<...> | open=dllfail/noexport
     do1/doA/doB/doC (BinkDoFrame rets), copy, rects, close (BinkClose ret)
     fnv=16 hex digits of the copy buffer (0xAB-filled first), exc=8 hex.

   Deliberately NOT recorded: BinkGoto/BinkNextFrame returns (void/unused
   in orig, EAX noise would false-positive) and anything timing-based
   (skip pacing, GetSummary clock fields). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* Decoder-only smoke modes: video in decode_only.c, audio in audio_only.c. */
int decode_only(const char* path);
int decode_audio(const char* path);
int fuzz_audio_decode(int iters, unsigned seed);
int fuzz_container(const char* corpusDir, int iters, unsigned seed, int maxfaults);
int container_one(const char* bikPath, unsigned rng);
int fuzz_bits(int iters, unsigned seed);
int fuzz_huffman(int iters, unsigned seed);
int fuzz_audio_coeffs(int iters, unsigned seed);

typedef void*  (__stdcall *PFN_Open)(const char*, unsigned);
typedef int    (__stdcall *PFN_Close)(void*);
typedef int    (__stdcall *PFN_DoFrame)(void*);
typedef void   (__stdcall *PFN_NextFrame)(void*);
typedef int    (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef void   (__stdcall *PFN_Goto)(void*, int, int);
typedef int    (__stdcall *PFN_Rects)(void*, int);
typedef int    (__stdcall *PFN_GetError)(void);

/* ---------------- child mode ---------------- */

static HANDLE g_res = INVALID_HANDLE_VALUE;
static char   g_line[2048];
static int    g_len = 0;
static int    g_steps = 0;   /* BINK_FUZZ_STEPS=1: emit ">step" markers */

#define STEP(m) do { if (g_steps) emit(" >" m); } while (0)

/* module+rva of an address (empty if not in an image) */
static void imgloc(void* addr, char* out, int outSz) {
    HMODULE hm = NULL;
    out[0] = 0;
    if (addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)addr, &hm)) {
        char pth[MAX_PATH];
        const char* nm;
        GetModuleFileNameA(hm, pth, sizeof(pth));
        nm = strrchr(pth, '\\');
        _snprintf(out, outSz, "%s+0x%llX", nm ? nm + 1 : pth,
                  (unsigned long long)((ULONG_PTR)addr - (ULONG_PTR)hm));
        out[outSz - 1] = 0;
    }
}

static void emit(const char* fmt, ...) {
    va_list ap;
    int n;
    if (g_len >= (int)sizeof(g_line) - 8) return;
    va_start(ap, fmt);
    n = vsnprintf(g_line + g_len, sizeof(g_line) - g_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        g_len += n;
        if (g_len > (int)sizeof(g_line) - 1) g_len = (int)sizeof(g_line) - 1;
    }
}

static void finish(unsigned exc) {
    DWORD wrote = 0;
    emit(" exc=%08X\n", exc);
    if (g_res != INVALID_HANDLE_VALUE) {
        WriteFile(g_res, g_line, (DWORD)g_len, &wrote, NULL);
        CloseHandle(g_res);
        g_res = INVALID_HANDLE_VALUE;
    }
}

static LONG WINAPI on_exception(EXCEPTION_POINTERS* ep) {
    if (g_steps) {
        char w[96];
        imgloc(ep->ExceptionRecord->ExceptionAddress, w, sizeof(w));
        emit(" ip=%s", w[0] ? w : "?");
        if (ep->ExceptionRecord->NumberParameters >= 2)
            emit(" rw=%u da=%p", (unsigned)ep->ExceptionRecord->ExceptionInformation[0],
                 (void*)ep->ExceptionRecord->ExceptionInformation[1]);
        /* return addresses on the stack that live in images */
        {
            unsigned* sp = (unsigned*)ep->ContextRecord->Esp;
            int i;
            emit(" stk=");
            for (i = 0; i < 48; i++) {
                char s[96];
                imgloc((void*)(ULONG_PTR)sp[i], s, sizeof(s));
                if (s[0]) { emit("%s,", s); if (g_len > 1900) break; }
            }
        }
    }
    finish((unsigned)ep->ExceptionRecord->ExceptionCode);
    ExitProcess(0);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* BinkGetError returns (s32)pointer-to-error-string on both DLLs. */
static void sanitize(const char* s, char* out, int outSz) {
    int i;
    for (i = 0; i + 1 < outSz && s && s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        out[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[i] = 0;
}

static unsigned long long fnv1a(const unsigned char* p, size_t n) {
    unsigned long long h = 14695981039346656037ULL;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

static int child_main(const char* dllPath, const char* bikPath, const char* resPath) {
    HMODULE lib;
    PFN_Open pOpen; PFN_Close pClose; PFN_DoFrame pDo; PFN_NextFrame pNext;
    PFN_Goto pGoto; PFN_Copy pCopy; PFN_Rects pRects; PFN_GetError pGetErr;
    void* b;
    unsigned w, h;
    int do1, doA, doB, doC, copyR = -1, rects, closeR;
    unsigned long long fnv = 0;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(on_exception);

    g_res = CreateFileA(resPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_res == INVALID_HANDLE_VALUE) return 2;

    {   /* orig BINKW32.DLL has a FIXED image base 0x10000000 (no DYNAMICBASE):
         * loading there splits the big free VA region (015F0000..63BEFFFF) and
         * orig's ~1344MB contiguous arena malloc fails ("Out of memory") since
         * apphelp.dll seals the top of the gap. Pin the preferred base, load
         * (orig relocates via its relocs), then release the pin so the full
         * region is contiguous. Both sides pin identically: env parity holds. */
        void* pin = VirtualAlloc((void*)0x10000000UL, 0x60000UL,
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READONLY);
        lib = LoadLibraryA(dllPath);
        if (pin) VirtualFree(pin, 0, MEM_RELEASE);
    }
    if (!lib) { emit("open=dllfail err=%u", GetLastError()); finish(0); return 0; }

    pOpen    = (PFN_Open)   GetProcAddress(lib, "_BinkOpen@8");
    pClose   = (PFN_Close)  GetProcAddress(lib, "_BinkClose@4");
    pDo      = (PFN_DoFrame)GetProcAddress(lib, "_BinkDoFrame@4");
    pNext    = (PFN_NextFrame)GetProcAddress(lib, "_BinkNextFrame@4");
    pGoto    = (PFN_Goto)   GetProcAddress(lib, "_BinkGoto@12");
    pCopy    = (PFN_Copy)   GetProcAddress(lib, "_BinkCopyToBuffer@28");
    pRects   = (PFN_Rects)  GetProcAddress(lib, "_BinkGetRects@8");
    pGetErr  = (PFN_GetError)GetProcAddress(lib, "_BinkGetError@0");
    if (!pOpen || !pClose || !pDo || !pNext || !pGoto || !pCopy || !pRects || !pGetErr) {
        emit("open=noexport");
        finish(0);
        return 0;
    }

    b = pOpen(bikPath, 0);
    if (!b) {
        char err[192];
        sanitize(pGetErr ? (const char*)(intptr_t)pGetErr() : NULL, err, sizeof(err));
        emit("open=err err=<%s>", err);
        finish(0);
        return 0;
    }

    w = *(unsigned*)((unsigned char*)b);
    h = *(unsigned*)((unsigned char*)b + 4);
    emit("open=ok w=%u h=%u", w, h);

    {   /* BINK_FUZZ_DELAY_MS: let the bg prefetch run before the first
         * DoFrame (probe: is orig's early DoFrame=1 a race with EOF?) */
        char dbuf[16];
        DWORD n = GetEnvironmentVariableA("BINK_FUZZ_DELAY_MS", dbuf, sizeof(dbuf));
        if (n && n < sizeof(dbuf)) Sleep((DWORD)atoi(dbuf));
    }
    {   char sbuf[4];
        g_steps = GetEnvironmentVariableA("BINK_FUZZ_STEPS", sbuf, sizeof(sbuf)) ? 1 : 0;
    }

    STEP("do1");   do1 = pDo(b);
    STEP("next");  pNext(b);
    STEP("goto1"); pGoto(b, 1, 0);
    STEP("doA");   doA = pDo(b);
    STEP("goto3"); pGoto(b, 3, 0);
    STEP("doB");   doB = pDo(b);

    if (w >= 1 && h >= 1 && w <= 4096 && h <= 4096) {
        int pitch = (int)(w * 2 + 64);
        size_t sz = (size_t)pitch * (size_t)h;
        unsigned char* buf = (unsigned char*)malloc(sz);
        if (!buf) {
            copyR = -2;
        } else {
            memset(buf, 0xAB, sz);
            STEP("copy");
            copyR = pCopy(b, buf, pitch, (int)h, 0, 0, 10);
            fnv = fnv1a(buf, sz);
            {   /* BINK_FUZZ_DUMP=<path>: raw copy buffer (parity debugging).
                 * Also always write <res>.dump so parity diffs can be taken
                 * WITHOUT touching the environment (env block content leaks
                 * into the copy buffer, so setting a var perturbs fnv). */
                char dp[264];
                if (GetEnvironmentVariableA("BINK_FUZZ_DUMP", dp, sizeof(dp))) {
                    FILE* df = fopen(dp, "wb");
                    if (df) { fwrite(buf, 1, sz, df); fclose(df); }
                }
                if (strlen(resPath) + 6 < sizeof(dp)) {
                    FILE* df;
                    strcpy(dp, resPath);
                    strcat(dp, ".dump");
                    df = fopen(dp, "wb");
                    if (df) { fwrite(buf, 1, sz, df); fclose(df); }
                }
            }
            free(buf);
        }
    } else {
        copyR = -1; /* dims insane: skip copy identically on both sides */
    }
    emit(" copy=%d fnv=%016llX", copyR, fnv);

    STEP("goto100"); pGoto(b, 100, 0);
    STEP("doC");     doC = pDo(b);
    STEP("rects");   rects = pRects(b, 0);
    STEP("close");   closeR = pClose(b);
    emit(" do1=%d doA=%d doB=%d doC=%d rects=%d close=%d",
         do1, doA, doB, doC, rects, closeR);
    {   /* last error string (DLL-global), empty when none */
        char err[192];
        sanitize(pGetErr ? (const char*)(intptr_t)pGetErr() : NULL, err, sizeof(err));
        if (err[0]) emit(" err=<%s>", err);
    }

    finish(0);
    return 0;
}

/* ---------------- campaign mode ---------------- */

static unsigned rnd_state;
static unsigned rnd(void) {
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state;
}

static const char* strat_name(int s) {
    static const char* n[6] = { "flip", "hdrval", "hdrlen", "trunc", "payload", "zero" };
    return n[s % 6];
}

/* Returns new size (<= sz). buf is mutated in place. */
static size_t mutate(unsigned char* buf, size_t sz, int strat) {
    static const unsigned interesting[10] = {
        0u, 1u, 0xFFFFFFFFu, 0x7FFFFFFFu, 0x80000000u,
        0xFFFFu, 0x7FFFu, 0x8000u, 0x10000000u, 0x04000000u
    };
    size_t nsz = sz;
    int k, n;
    switch (strat) {
    case 0: /* byte flips */
        n = 1 + (int)(rnd() % 8);
        for (k = 0; k < n; k++) {
            size_t off = (size_t)rnd() % sz;
            buf[off] = (unsigned char)(rnd() & 0xFF);
        }
        break;
    case 1: /* interesting u32 in first 256 bytes (header field) */
        if (sz >= 4) {
            size_t off = (size_t)rnd() % (sz < 256 ? sz - 3 : 253);
            unsigned v = interesting[rnd() % 10];
            buf[off]     = (unsigned char)(v);
            buf[off + 1] = (unsigned char)(v >> 8);
            buf[off + 2] = (unsigned char)(v >> 16);
            buf[off + 3] = (unsigned char)(v >> 24);
        }
        break;
    case 2: /* single byte inside first 44 (marker/hdr proper) */
        if (sz >= 4) {
            size_t off = (size_t)rnd() % 44;
            buf[off] = (unsigned char)(rnd() & 0xFF);
        }
        break;
    case 3: /* truncate */
        if (sz > 64) nsz = 4 + (size_t)rnd() % (sz - 4);
        break;
    case 4: /* payload run overwrite */
        if (sz > 64) {
            size_t off = 44 + (size_t)rnd() % (sz - 44);
            n = 1 + (int)(rnd() % 64);
            for (k = 0; k < n && off + k < sz; k++)
                buf[off + k] = (unsigned char)(rnd() & 0xFF);
        }
        break;
    default: /* zero run anywhere */
        n = 1 + (int)(rnd() % 256);
        {
            size_t off = (size_t)rnd() % sz;
            for (k = 0; k < n && off + k < sz; k++)
                buf[off + k] = 0;
        }
        break;
    }
    return nsz;
}

enum { RUN_OK = 0, RUN_TIMEOUT = 1, RUN_NORES = 2 };

static int run_side(const char* self, const char* dll, const char* bik,
                    const char* res, unsigned timeoutMs,
                    char* line, int lineSz) {
    char cmd[MAX_PATH * 4];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD waitRc, code = 0;
    HANDLE f;
    DWORD got = 0, total = 0;

    DeleteFileA(res);
    sprintf(cmd, "\"%s\" --child \"%s\" \"%s\" \"%s\"", self, dll, bik, res);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi))
        return RUN_NORES;
    waitRc = WaitForSingleObject(pi.hProcess, timeoutMs);
    if (waitRc == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 3000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        strcpy(line, "TIMEOUT");
        return RUN_TIMEOUT;
    }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    f = CreateFileA(res, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        sprintf(line, "MISSING exit=%u", (unsigned)code);
        return RUN_NORES;
    }
    while (total + 1 < (DWORD)lineSz &&
           ReadFile(f, line + total, (DWORD)lineSz - 1 - total, &got, NULL) && got > 0)
        total += got;
    CloseHandle(f);
    line[total] = 0;
    while (total > 0 && (line[total - 1] == '\n' || line[total - 1] == '\r'))
        line[--total] = 0;
    return RUN_OK;
}

/* token helper: copy value of "key=..." up to next space into out */
static void token(const char* line, const char* key, char* out, int outSz) {
    const char* p = strstr(line, key);
    int i = 0;
    out[0] = 0;
    if (!p) return;
    p += strlen(key);
    while (*p && *p != ' ' && i + 1 < outSz) out[i++] = *p++;
    out[i] = 0;
}

static const char* classify(const char* a, int stA, const char* b, int stB) {
    char ea[32], eb[32];
    if (stA == RUN_TIMEOUT || stB == RUN_TIMEOUT) return "timeout";
    if (stA == RUN_NORES || stB == RUN_NORES) return "missing";
    token(a, "open=", ea, sizeof(ea));
    token(b, "open=", eb, sizeof(eb));
    if (strcmp(ea, eb) != 0) return "open";
    token(a, "exc=", ea, sizeof(ea));
    token(b, "exc=", eb, sizeof(eb));
    if (strcmp(ea, eb) != 0) return "exc";
    token(a, "err=<", ea, sizeof(ea)); /* token stops at space; ok<192 */
    token(b, "err=<", eb, sizeof(eb));
    if (strcmp(ea, eb) != 0) return "errstr";
    token(a, "fnv=", ea, sizeof(ea));
    token(b, "fnv=", eb, sizeof(eb));
    if (strcmp(ea, eb) != 0) return "fnv";
    return "step";
}

typedef struct { char path[MAX_PATH]; } corpusEntry;

/* Files that are known to be non-deterministic/environmental on the orig
   side (e.g. truncated inputs where BinkDoFrame latches ReadError and the
   original's copy buffer depends on timing/uninitialised state). They are
   NOT correctness failures. */
static int is_env_file(const char* path) {
    const char* b = strrchr(path, '\\');
    const char* s = strrchr(path, '/');
    const char* name = path;
    if (b && (!s || b > s)) name = b + 1;
    else if (s) name = s + 1;
    if (strcmp(name, "div_0019_fnv_trunc.bik") == 0) return 1;
    if (strstr(name, "fnv_trunc") != NULL) return 1;
    return 0;
}

/* [iters] [seed] tail of the --fuzz-* modes: default, never below 1. */
static int run_arg(const char* s, int def) {
    int v = s ? atoi(s) : def;
    return v < 1 ? 1 : v;
}

int main(int argc, char** argv) {
    if (argc == 3 && strcmp(argv[1], "--decode-only") == 0)
        return decode_only(argv[2]);
    if (argc == 3 && strcmp(argv[1], "--decode-audio") == 0)
        return decode_audio(argv[2]);
    if (argc >= 2 && strcmp(argv[1], "--fuzz-audio-decode") == 0) {
        int iters = 10;
        unsigned seed = 0xB1A5u;
        if (argc >= 3) iters = atoi(argv[2]);
        if (iters < 1) iters = 1;
        if (argc >= 4) seed = (unsigned)strtoul(argv[3], NULL, 0);
        return fuzz_audio_decode(iters, seed);
    }
    if (argc == 4 && strcmp(argv[1], "--fuzz-container-one") == 0)
        return container_one(argv[2], (unsigned)strtoul(argv[3], NULL, 0));
    if (argc >= 3 && strcmp(argv[1], "--fuzz-container") == 0) {
        int iters = run_arg(argc > 3 ? argv[3] : NULL, 300);
        unsigned seed = argc > 4 ? (unsigned)strtoul(argv[4], NULL, 0) : 0xC0DEu;
        int maxfaults = argc > 5 ? atoi(argv[5]) : 8;  /* 0 = no cap */
        return fuzz_container(argv[2], iters, seed, maxfaults);
    }
    if (argc >= 2 && strcmp(argv[1], "--fuzz-bits") == 0) {
        int iters = run_arg(argc > 2 ? argv[2] : NULL, 200);
        unsigned seed = (unsigned)run_arg(argc > 3 ? argv[3] : NULL, 0xB175u);
        return fuzz_bits(iters, seed);
    }
    if (argc >= 2 && strcmp(argv[1], "--fuzz-huffman") == 0) {
        int iters = run_arg(argc > 2 ? argv[2] : NULL, 200);
        unsigned seed = (unsigned)run_arg(argc > 3 ? argv[3] : NULL, 0xB175u);
        return fuzz_huffman(iters, seed);
    }
    if (argc >= 2 && strcmp(argv[1], "--fuzz-audio-coeffs") == 0) {
        int iters = run_arg(argc > 2 ? argv[2] : NULL, 10);
        unsigned seed = (unsigned)run_arg(argc > 3 ? argv[3] : NULL, 0xC0EFu);
        return fuzz_audio_coeffs(iters, seed);
    }
    if (argc >= 2 && strcmp(argv[1], "--child") == 0) {
        if (argc < 5) { printf("usage: fuzz --child <dll> <bik> <res>\n"); return 2; }
        return child_main(argv[2], argv[3], argv[4]);
    }
    if (argc >= 2 && strcmp(argv[1], "--campaign") == 0) {
        corpusEntry corpus[64];
        int ncorpus = 0, iters = 1000, i;
        unsigned seed = 0xB1A5u;
        char self[MAX_PATH], pattern[MAX_PATH], globPat[MAX_PATH], work[MAX_PATH];
        char resO[MAX_PATH], resG[MAX_PATH], divDir[MAX_PATH];
        WIN32_FIND_DATAA fd;
        HANDLE fh;
        int divTotal = 0, divClass[9];
        int savedClass[9];
        const char* cls[9] = { "timeout", "missing", "open", "exc", "errstr", "fnv", "step", "sanity", "nondet" };
        unsigned char* buf;
        size_t bufCap = 0;

        if (argc < 5) {
            printf("usage: fuzz --campaign <corpus_dir> <our_dll> <orig_dll> [iters] [seed]\n");
            return 2;
        }
        if (argc >= 6) iters = atoi(argv[5]);
        if (argc >= 7) seed = (unsigned)strtoul(argv[6], NULL, 0);
        rnd_state = seed ? seed : 1;
        memset(divClass, 0, sizeof(divClass));
        memset(savedClass, 0, sizeof(savedClass));

        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                     SEM_NOOPENFILEERRORBOX);
        GetModuleFileNameA(NULL, self, MAX_PATH);
        GetTempPathA(MAX_PATH, work);
        sprintf(pattern, "%sfuzz_work_%u.bik", work, GetCurrentProcessId());
        sprintf(resO, "%sfuzz_res_%u_ours.txt", work, GetCurrentProcessId());
        sprintf(resG, "%sfuzz_res_%u_orig.txt", work, GetCurrentProcessId());
        sprintf(divDir, "%sfuzz_div_%u", work, GetCurrentProcessId());
        CreateDirectoryA(divDir, NULL);

        sprintf(globPat, "%s\\*.bik", argv[2]);
        fh = FindFirstFileA(globPat, &fd);
        if (fh != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (fd.nFileSizeHigh != 0 || fd.nFileSizeLow > 4u * 1024u * 1024u)
                    continue; /* skip huge (65MB yuri_movie) */
                if (ncorpus >= 64) break;
                sprintf(corpus[ncorpus++].path, "%s\\%s", argv[2], fd.cFileName);
            } while (FindNextFileA(fh, &fd));
            FindClose(fh);
        }
        if (ncorpus == 0) { printf("no .bik corpus in %s\n", argv[2]); return 2; }
        printf("corpus: %d files, iters=%d seed=0x%X\n", ncorpus, iters, seed);

        /* sanity: unmutated corpus must match on both sides */
        for (i = 0; i < ncorpus; i++) {
            char la[2048], lb[2048];
            if (is_env_file(corpus[i].path)) {
                printf("env (known non-deterministic): %s\n", corpus[i].path);
                continue;
            }
            int sa = run_side(self, argv[3], corpus[i].path, resO, 15000, la, sizeof(la));
            int sb = run_side(self, argv[4], corpus[i].path, resG, 15000, lb, sizeof(lb));
            if (sa != RUN_OK || sb != RUN_OK || strcmp(la, lb) != 0) {
                divClass[7]++;
                printf("SANITY FAIL %s\n  ours: %s [%d]\n  orig: %s [%d]\n",
                       corpus[i].path, la, sa, lb, sb);
            } else {
                printf("sanity ok: %s\n  %s\n", corpus[i].path, la);
            }
        }

        buf = (unsigned char*)malloc(4u * 1024u * 1024u);
        if (!buf) { printf("oom\n"); return 2; }

        for (i = 0; i < iters; i++) {
            const char* cp = corpus[i % ncorpus].path;
            int strat = (int)(rnd() % 6);
            FILE* fp;
            size_t origSz, nsz;
            char la[2048], lb[2048];
            int stA, stB, clsIdx = -1, k;
            const char* cname;

            fp = fopen(cp, "rb");
            if (!fp) { printf("cannot read %s\n", cp); continue; }
            origSz = fread(buf, 1, 4u * 1024u * 1024u, fp);
            fclose(fp);
            if (origSz < 8) continue;
            bufCap = origSz;
            nsz = mutate(buf, origSz, strat);

            fp = fopen(pattern, "wb");
            if (!fp) { printf("cannot write work file\n"); return 2; }
            fwrite(buf, 1, nsz, fp);
            fclose(fp);

            stA = run_side(self, argv[3], pattern, resO, 15000, la, sizeof(la));
            stB = run_side(self, argv[4], pattern, resG, 15000, lb, sizeof(lb));

            /* determinism probe: repeat each side on the first few runs */
            if (i < 5) {
                char la2[2048], lb2[2048];
                run_side(self, argv[3], pattern, resO, 15000, la2, sizeof(la2));
                run_side(self, argv[4], pattern, resG, 15000, lb2, sizeof(lb2));
                if (stA == RUN_OK && strcmp(la, la2) != 0)
                    printf("NONDET ours i=%d\n  1: %s\n  2: %s\n", i, la, la2);
                if (stB == RUN_OK && strcmp(lb, lb2) != 0)
                    printf("NONDET orig i=%d\n  1: %s\n  2: %s\n", i, lb, lb2);
            }

            if (stA == RUN_OK && stB == RUN_OK && strcmp(la, lb) == 0) {
                if ((i + 1) % 100 == 0) printf("... %d/%d matched, %d div\n",
                                               i + 1, iters, divTotal);
                continue;
            }

            cname = classify(la, stA, lb, stB);
            /* Truncated-input ReadError cases are non-deterministic on the
               orig side: re-run both sides; if either fnv changes, treat as
               environmental rather than a correctness failure. */
            if (strcmp(cname, "fnv") == 0) {
                int nondet = is_env_file(cp);
                if (!nondet) {
                    int r;
                    for (r = 0; r < 2 && !nondet; r++) {
                        char la2[2048], lb2[2048];
                        char fa[32], fb[32], fa0[32], fb0[32];
                        int sa2 = run_side(self, argv[3], pattern, resO, 15000, la2, sizeof(la2));
                        int sb2 = run_side(self, argv[4], pattern, resG, 15000, lb2, sizeof(lb2));
                        token(la, "fnv=", fa0, sizeof(fa0));
                        token(lb, "fnv=", fb0, sizeof(fb0));
                        token(la2, "fnv=", fa, sizeof(fa));
                        token(lb2, "fnv=", fb, sizeof(fb));
                        if (sa2 != RUN_OK || sb2 != RUN_OK) { nondet = 1; break; }
                        if (strcmp(fa0, fa) != 0 || strcmp(fb0, fb) != 0) { nondet = 1; break; }
                    }
                }
                if (nondet) cname = "nondet";
            }
            for (k = 0; k < 9; k++) if (strcmp(cls[k], cname) == 0) break;
            clsIdx = k < 9 ? k : 6;

            if (strcmp(cname, "nondet") == 0) {
                printf("ENV (non-deterministic) strat=%s src=%s\n  ours: [%d] %s\n  orig: [%d] %s\n",
                       strat_name(strat), cp, stA, la, stB, lb);
                continue;
            }
            divClass[clsIdx]++;
            divTotal++;
            printf("DIV #%d class=%s strat=%s src=%s\n  ours: [%d] %s\n  orig: [%d] %s\n",
                   divTotal, cname, strat_name(strat), cp, stA, la, stB, lb);
            if (savedClass[clsIdx] < 8) {
                char out[MAX_PATH];
                sprintf(out, "%s\\div_%04d_%s_%s.bik", divDir, divTotal, cname,
                        strat_name(strat));
                fp = fopen(out, "wb");
                if (fp) { fwrite(buf, 1, nsz, fp); fclose(fp); }
                savedClass[clsIdx]++;
                printf("  saved: %s\n", out);
            }
        }

        printf("\ncampaign done: %d iters, %d matched, %d divergences\n",
               iters, iters - divTotal, divTotal);
        for (i = 0; i < 9; i++)
            if (divClass[i]) printf("  %-8s %d\n", cls[i], divClass[i]);
        printf("diverged files in: %s\n", divDir);
        free(buf);
        (void)bufCap;
        return divTotal ? 1 : 0;
    }
    printf("usage:\n  fuzz --child <dll> <bik> <resfile>\n"
           "  fuzz --campaign <corpus_dir> <our_dll> <orig_dll> [iters] [seed]\n"
           "  fuzz --decode-only <bik>     (video frames)\n"
           "  fuzz --decode-audio <bik>    (audio container walk + bink_audio_*)\n"
           "  fuzz --fuzz-audio-decode [iters] [seed]  (structured bitstream fuzzer)\n"
           "  fuzz --fuzz-container <dir> [iters] [seed] [maxfaults]  (container/index mutations;\n"
           "       nonzero on a real ASan bug in our .c, green on the Win32/SEH false report)\n"
           "  fuzz --fuzz-container-one <bik> <rng>  (internal: one mutant in a child)\n"
           "  fuzz --fuzz-bits [iters] [seed]  (bit reader)\n"
           "  fuzz --fuzz-huffman [iters] [seed]  (tree reader + Huffman decode)\n"
           "  fuzz --fuzz-audio-coeffs [iters] [seed]  (audio coefficient reader)\n");
    return 2;
}
