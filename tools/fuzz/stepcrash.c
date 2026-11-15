/* stepcrash: replay the fuzz child API sequence one step at a time, printing
   and flushing the step name BEFORE each call so a crash inside the DLL
   identifies itself. usage: stepcrash <dll> <bik> */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int    (__stdcall *PFN_Close)(void*);
typedef int    (__stdcall *PFN_DoFrame)(void*);
typedef void   (__stdcall *PFN_NextFrame)(void*);
typedef void   (__stdcall *PFN_Goto)(void*, int, int);
typedef int    (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, unsigned);
typedef int    (__stdcall *PFN_Rects)(void*, int);

static const char* g_step = "init";

static void mark(const char* s) {
    g_step = s;
    printf("%s\n", s);
    fflush(stdout);
}

static LONG WINAPI on_x(EXCEPTION_POINTERS* ep) {
    unsigned* s;
    int i;
    printf("CRASH %s code=0x%08lX addr=%p esp=%p\n", g_step,
           ep->ExceptionRecord->ExceptionCode,
           ep->ExceptionRecord->ExceptionAddress,
           ep->ContextRecord->Esp);
    s = (unsigned*)ep->ContextRecord->Esp;
    for (i = 0; i < 80; i++) printf("  [esp+%02X] %08X\n", i * 4, s[i]);
    fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char** argv) {
    HMODULE lib;
    PFN_Open pOpen; PFN_Close pClose; PFN_DoFrame pDo;
    PFN_NextFrame pNext; PFN_Goto pGoto; PFN_Copy pCopy; PFN_Rects pRects;
    void* b;
    unsigned w, h;

    if (argc < 3) { printf("usage: stepcrash <dll> <bik>\n"); return 2; }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(on_x);

    lib = LoadLibraryA(argv[1]);
    if (!lib) { printf("loadfail %u\n", GetLastError()); return 2; }
    pOpen  = (PFN_Open)  GetProcAddress(lib, "_BinkOpen@8");
    pClose = (PFN_Close) GetProcAddress(lib, "_BinkClose@4");
    pDo    = (PFN_DoFrame)GetProcAddress(lib, "_BinkDoFrame@4");
    pNext  = (PFN_NextFrame)GetProcAddress(lib, "_BinkNextFrame@4");
    pGoto  = (PFN_Goto)  GetProcAddress(lib, "_BinkGoto@12");
    pCopy  = (PFN_Copy)  GetProcAddress(lib, "_BinkCopyToBuffer@28");
    pRects = (PFN_Rects) GetProcAddress(lib, "_BinkGetRects@8");
    if (!pOpen || !pClose || !pDo || !pNext || !pGoto || !pCopy || !pRects) {
        printf("noexport\n"); return 2;
    }

    mark("open");
    b = pOpen(argv[2], 0);
    if (!b) { printf("openfail\n"); return 0; }
    w = *(unsigned*)((unsigned char*)b);
    h = *(unsigned*)((unsigned char*)b + 4);
    printf("open=ok w=%u h=%u\n", w, h); fflush(stdout);

    mark("do1");  pDo(b);
    mark("next"); pNext(b);
    mark("goto1"); pGoto(b, 1, 0);
    mark("doA");  pDo(b);
    mark("goto3"); pGoto(b, 3, 0);
    mark("doB");  pDo(b);

    if (w >= 1 && h >= 1 && w <= 4096 && h <= 4096) {
        int pitch = (int)(w * 2 + 64);
        size_t sz = (size_t)pitch * (size_t)h;
        unsigned char* buf = (unsigned char*)malloc(sz);
        if (buf) {
            memset(buf, 0xAB, sz);
            mark("copy"); pCopy(b, buf, pitch, (int)h, 0, 0, 10);
            free(buf);
        }
    }

    mark("goto100"); pGoto(b, 100, 0);
    mark("doC");     pDo(b);
    mark("rects");   pRects(b, 0);
    mark("close");   pClose(b);
    mark("done");
    return 0;
}
