/* dump: open a .bik with a given binkw32.dll and hexdump the handle fields
 * around the highest-1-second / staging-preload decision.
 *   dump <dll> <bik> [mode]   mode 0 = right after open, 1 = + fuzz sequence
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef void (__stdcall *PFN_Close)(void*);
typedef int  (__stdcall *PFN_DoFrame)(void*);
typedef void (__stdcall *PFN_NextFrame)(void*);
typedef int  (__stdcall *PFN_Goto)(void*, int, int);
typedef int  (__stdcall *PFN_Rects)(void*, int);
typedef void (__stdcall *PFN_GetSummary)(void*, void*);

typedef int  (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);

static unsigned long long fnv1a(const unsigned char* p, size_t n) {
    unsigned long long h = 14695981039346656037ULL;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

/* Same buffer geometry + hash as fuzz.c child_main, so the printed values
 * line up with the classify fnv token. */
static unsigned long long step_fnv(PFN_Copy pCopy, void* b, unsigned w,
                                   unsigned h) {
    int pitch = (int)(w * 2 + 64);
    size_t sz = (size_t)pitch * (size_t)h;
    unsigned char* buf = (unsigned char*)malloc(sz);
    unsigned long long v;
    if (!buf) return 0;
    memset(buf, 0xAB, sz);
    pCopy(b, buf, pitch, (int)h, 0, 0, 10);
    v = fnv1a(buf, sz);
    free(buf);
    return v;
}

static void dump_range(const char* tag, const unsigned char* h, unsigned a, unsigned b) {
    unsigned i, j;
    printf("%s\n", tag);
    for (i = a; i < b; i += 16) {
        printf("  +0x%03X:", i);
        for (j = 0; j < 16 && i + j < b; j += 4)
            printf(" %08X", *(const unsigned*)(h + i + j));
        printf("\n");
    }
}

int main(int argc, char** argv) {
    HMODULE lib;
    PFN_Open pOpen; PFN_Close pClose; PFN_DoFrame pDo;
    PFN_NextFrame pNext;     PFN_Goto pGoto; PFN_Rects pRects; PFN_GetSummary pSum; PFN_Copy pCopy;
    void* b; unsigned char* h;
    int mode;
    unsigned summary[32];
    int i;

    if (argc < 3) { printf("usage: dump <dll> <bik> [mode]\n"); return 2; }
    mode = argc > 3 ? atoi(argv[3]) : 0;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);

    lib = LoadLibraryA(argv[1]);
    if (!lib) { printf("dllfail %u\n", GetLastError()); return 2; }

    pOpen    = (PFN_Open)       GetProcAddress(lib, "_BinkOpen@8");
    pClose   = (PFN_Close)      GetProcAddress(lib, "_BinkClose@4");
    pDo      = (PFN_DoFrame)    GetProcAddress(lib, "_BinkDoFrame@4");
    pNext    = (PFN_NextFrame)  GetProcAddress(lib, "_BinkNextFrame@4");
    pGoto    = (PFN_Goto)       GetProcAddress(lib, "_BinkGoto@12");
    pRects   = (PFN_Rects)      GetProcAddress(lib, "_BinkGetRects@8");
    pSum     = (PFN_GetSummary) GetProcAddress(lib, "_BinkGetSummary@8");
    pCopy    = (PFN_Copy)       GetProcAddress(lib, "_BinkCopyToBuffer@28");
    if (!pOpen || !pClose || !pDo || !pGoto || !pSum) {
        printf("noexport\n");
        return 2;
    }

    b = NULL;
    __try {
        b = pOpen(argv[2], 0);
        if (!b) { printf("open=err\n"); return 1; }
        h = (unsigned char*)b;

        printf("open=ok w=%u h=%u\n", *(unsigned*)(h), *(unsigned*)(h + 4));
        dump_range("== after open ==", h, 0x000, 0x020);
        dump_range("-- io/decision --", h, 0x0E0, 0x160);
        dump_range("-- u120/ring/fps --", h, 0x1D0, 0x260);

        memset(summary, 0, sizeof(summary));
        pSum(b, summary);
        printf("summary");
        for (i = 24; i <= 30; i++) printf(" s[%d]=%d", i, (int)summary[i]);
        printf("\n");

        if (mode) {
            int do1, doA, doB, doC, rects;
            unsigned vw = *(unsigned*)(h + 0);
            unsigned vh = *(unsigned*)(h + 4);
            do1 = pDo(b);
            printf("step f0  do=%d fnv=%016llX\n", do1,
                   pCopy ? step_fnv(pCopy, b, vw, vh) : 0ULL);
            pNext(b);
            pGoto(b, 1, 0); doA = pDo(b);
            printf("step g1  do=%d fnv=%016llX\n", doA,
                   pCopy ? step_fnv(pCopy, b, vw, vh) : 0ULL);
            pGoto(b, 3, 0); doB = pDo(b);
            printf("step g3  do=%d fnv=%016llX\n", doB,
                   pCopy ? step_fnv(pCopy, b, vw, vh) : 0ULL);
            pGoto(b, 100, 0); doC = pDo(b);
            printf("step g100 do=%d fnv=%016llX\n", doC,
                   pCopy ? step_fnv(pCopy, b, vw, vh) : 0ULL);
            rects = pRects(b, 0);
            printf(" do1=%d doA=%d doB=%d doC=%d rects=%d\n", do1, doA, doB, doC, rects);
            dump_range("== after sequence ==", h, 0x0E0, 0x160);
            memset(summary, 0, sizeof(summary));
            pSum(b, summary);
            printf("summary2");
            for (i = 24; i <= 30; i++) printf(" s[%d]=%d", i, (int)summary[i]);
            printf("\n");
        }

        pClose(b);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        EXCEPTION_POINTERS* ep = GetExceptionInformation();
        unsigned eip = ep->ContextRecord ? (unsigned)ep->ContextRecord->Eip : 0u;
        HMODULE mod = NULL;
        char mname[256] = "";
        DWORD base = 0;
        if (eip) {
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (const char*)(uintptr_t)eip, &mod);
            if (mod) {
                GetModuleFileNameA(mod, mname, sizeof(mname));
                base = (DWORD)(uintptr_t)mod;
            }
        }
        printf("EXC code=%08X eip=%08X rva=%08X mod=%s addr=%08X\n",
               (unsigned)ep->ExceptionRecord->ExceptionCode, eip,
               eip - base, mname,
               ep->ExceptionRecord->NumberParameters >= 2
                   ? (unsigned)(uintptr_t)ep->ExceptionRecord->ExceptionInformation[1]
                   : 0u);
        return 3;
    }
    return 0;
}
