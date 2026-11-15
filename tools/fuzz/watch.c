/* watch: stepcrash + hardware watchpoints on the sub_10002867 fn-ptr slot
   (F+0xACH) and the loop flag (F+0x68H). Patches INT3 over the two prologue
   stores, arms DR0/DR1 when the prologue store retires, and reports the
   instruction that next writes those dwords.
   usage: watch <dll> <bik> */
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

#define VA_BP1   0x100028C7u   /* mov [esp+0ACh], 10004740h */
#define VA_BP2   0x100028FAu   /* mov [esp+0ACh], 10004A30h */
#define DR7_MASK 0x0011030Fu   /* L0/G0, L1/G1, LE/GE, R/W0=write, R/W1=write */
#define MAXHIT   8

static const char* g_step = "init";
static void*  g_mod;
static unsigned g_rva1, g_rva2;
static BYTE*  g_p1, *g_p2;
static BYTE   g_o1, g_o2;
static int    g_pending;          /* 1 or 2: INT3 restored, awaiting TF */
static unsigned g_F;
static int    g_armed;
static int    g_hit1, g_hit2;

static void mark(const char* s) {
    g_step = s;
    printf("%s\n", s);
    fflush(stdout);
}

static void pset(BYTE* p, BYTE b) {
    DWORD o;
    VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &o);
    *p = b;
    VirtualProtect(p, 1, o, &o);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
}

static unsigned pe_base(void* m) {
    BYTE* b = (BYTE*)m;
    DWORD e = *(DWORD*)(b + 0x3C);
    BYTE* opt = b + e + 24;
    return *(DWORD*)(opt + 0x1C);
}

static void dumpwin(unsigned f) {
    static const int off[] = { 0x18,0x1C,0x20,0x24,0x28,0x44,0x50,
                               0x64,0x68,0x6C,0xA8,0xAC,0xB0,0xB4,0xB8,0xBC };
    int i;
    printf("  frame F=%08X", f);
    for (i = 0; i < (int)(sizeof(off)/sizeof(off[0])); i++)
        printf(" [%+03X]=%08X", off[i], *(unsigned*)(f + off[i]));
    printf("\n");
    fflush(stdout);
}

static void arm(CONTEXT* x) {
    if (g_armed) { x->Dr7 &= ~DR7_MASK; g_armed = 0; g_hit1 = g_hit2 = 0; }
    g_F = x->Esp;
    printf("ARM F=%08X slot=F+AC=%08X flag=F+68=%08X eip=%08X\n",
           g_F, g_F + 0xAC, g_F + 0x68, x->Eip);
    fflush(stdout);
    dumpwin(g_F);
    x->Dr0 = g_F + 0xAC;
    x->Dr1 = g_F + 0x68;
    x->Dr6 = 0;
    x->Dr7 = (x->Dr7 & ~DR7_MASK) | DR7_MASK;
    g_armed = 1;
}

static void onwatch(CONTEXT* x) {
    unsigned d = x->Dr6 & 0xF;
    if ((d & 1) && g_hit1 < MAXHIT) {
        printf("WRITE slot F+AC by eip=%08X now=%08X (F=%08X)\n",
               x->Eip, *(unsigned*)(g_F + 0xAC), g_F);
        g_hit1++;
        if (g_hit1 >= MAXHIT) x->Dr7 &= ~0x3u;
    }
    if ((d & 2) && g_hit2 < MAXHIT) {
        printf("WRITE flag F+68 by eip=%08X now=%08X (F=%08X)\n",
               x->Eip, *(unsigned*)(g_F + 0x68), g_F);
        g_hit2++;
        if (g_hit2 >= MAXHIT) x->Dr7 &= ~0xCu;
    }
    fflush(stdout);
    x->Dr6 = 0;
}

static LONG WINAPI veh(EXCEPTION_POINTERS* ep) {
    DWORD c = ep->ExceptionRecord->ExceptionCode;
    CONTEXT* x = ep->ContextRecord;
    if (c == EXCEPTION_BREAKPOINT || c == EXCEPTION_SINGLE_STEP) {
        printf("VEH c=%08lX eip=%08X dr6=%08X pending=%d\n",
               c, x->Eip, x->Dr6, g_pending);
        fflush(stdout);
    }
    if (c == EXCEPTION_BREAKPOINT) {
        BYTE* e = (BYTE*)x->Eip;
        if (g_p1 && *g_p1 == 0xCC && (e == g_p1 || e == g_p1 + 1)) {
            pset(g_p1, g_o1);
            x->Eip = (DWORD)g_p1;
            g_pending = 1;
            x->EFlags |= 0x100;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        if (g_p2 && *g_p2 == 0xCC && (e == g_p2 || e == g_p2 + 1)) {
            pset(g_p2, g_o2);
            x->Eip = (DWORD)g_p2;
            g_pending = 2;
            x->EFlags |= 0x100;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (c == EXCEPTION_SINGLE_STEP) {
        if (x->Dr6 & 0xF) { onwatch(x); return EXCEPTION_CONTINUE_EXECUTION; }
        if (g_pending == 1) { pset(g_p1, 0xCC); g_pending = 0; arm(x); }
        else if (g_pending == 2) { pset(g_p2, 0xCC); g_pending = 0; arm(x); }
        x->Dr6 = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI on_x(EXCEPTION_POINTERS* ep) {
    unsigned* s;
    int i;
    printf("CRASH %s code=0x%08lX addr=%p eip=%08X esp=%p\n", g_step,
           ep->ExceptionRecord->ExceptionCode,
           ep->ExceptionRecord->ExceptionAddress,
           ep->ContextRecord->Eip,
           ep->ContextRecord->Esp);
    printf("last F=%08X slot=%08X flag=%08X\n",
           g_F, g_F ? *(unsigned*)(g_F + 0xAC) : 0,
           g_F ? *(unsigned*)(g_F + 0x68) : 0);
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
    unsigned w, h, ib;

    if (argc < 3) { printf("usage: watch <dll> <bik>\n"); return 2; }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(on_x);
    if (!AddVectoredExceptionHandler(1, veh)) { printf("vehfail\n"); return 2; }

    lib = LoadLibraryA(argv[1]);
    if (!lib) { printf("loadfail %u\n", GetLastError()); return 2; }
    ib = pe_base(lib);
    g_mod = lib;
    g_rva1 = VA_BP1 - ib;
    g_rva2 = VA_BP2 - ib;
    g_p1 = (BYTE*)lib + g_rva1;
    g_p2 = (BYTE*)lib + g_rva2;
    { DWORD o; if (!VirtualProtect(g_p1, 1, PAGE_EXECUTE_READWRITE, &o)) {
        printf("vp1fail %u\n", GetLastError()); return 2; } }
    { DWORD o; VirtualProtect(g_p2, 1, PAGE_EXECUTE_READWRITE, &o); }
    g_o1 = *g_p1; g_o2 = *g_p2;
    pset(g_p1, 0xCC);
    pset(g_p2, 0xCC);
    printf("patched mod=%p bp1=%p(%02X) bp2=%p(%02X)\n",
           g_mod, g_p1, g_o1, g_p2, g_o2);
    fflush(stdout);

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
