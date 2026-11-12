/* probe: dump orig handle state around BinkOpen on truncated files.
   usage: probe <dll> <bik> [delayMs] [ndo]
   Dumps annotated 928-byte handle image after open+delay, runs DoFrame
   sequence printing returns, dumps again. Reveals which io/handle fields
   differ between two truncation sizes (eofFlag/read/filePos...). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int    (__stdcall *PFN_Close)(void*);
typedef int    (__stdcall *PFN_DoFrame)(void*);
typedef void   (__stdcall *PFN_NextFrame)(void*);
typedef void   (__stdcall *PFN_Goto)(void*, int, int);

static unsigned char* g_b;
static void dump(const char* tag) {
    unsigned char* b = g_b;
    int i;
    printf("---- %s ----\n", tag);
    printf("W=%u H=%u NumFrames=%u FrameNum=%u LastFrameNum=%u "
           "ReadError(+1C)=%d OpenFlags(+20)=%08X\n",
           *(unsigned*)(b+0), *(unsigned*)(b+4), *(unsigned*)(b+8),
           *(unsigned*)(b+0x0C), *(unsigned*)(b+0x10),
           *(int*)(b+0x1C), *(unsigned*)(b+0x20));
    printf("  gate u160(+280)=%d  +21C(+540)=%08X  prefetchFlag(+138)=%u "
           "serviceArg(+128)=%u\n",
           *(int*)(b+0x280), *(unsigned*)(b+0x21C),
           *(unsigned*)(b+0x138), *(unsigned*)(b+0x128));
    printf("  io: eof(+12C)=%u inRead(+130)=%u preBytes(+134)=%u "
           "readTime(+13C)=%u rBlkTime(+140)=%u\n",
           *(unsigned*)(b+0x12C), *(unsigned*)(b+0x130),
           *(unsigned*)(b+0x134), *(unsigned*)(b+0x13C),
           *(unsigned*)(b+0x140));
    printf("      preA(+144)=%u preB(+148)=%u bufSize(+14C)=%u "
           "peak(+150)=%u avail(+154)=%u unread(+158)=%u\n",
           *(unsigned*)(b+0x144), *(unsigned*)(b+0x148),
           *(unsigned*)(b+0x14C), *(unsigned*)(b+0x150),
           *(unsigned*)(b+0x154), *(unsigned*)(b+0x158));
    printf("      filePos(+160)=%u lastRead(+164)=%u bufRdPtr(+168)=%u "
           "bufRem(+16C)=%u\n",
           *(unsigned*)(b+0x160), *(unsigned*)(b+0x164),
           *(unsigned*)(b+0x168), *(unsigned*)(b+0x16C));
    printf("      bufStart(+178)=%08X bufEnd(+17C)=%08X bufPtr(+180)=%08X "
           "baseOff(+188)=%u readAhead(+18C)=%u speed(+190)=%u\n",
           *(unsigned*)(b+0x178), *(unsigned*)(b+0x17C),
           *(unsigned*)(b+0x180), *(unsigned*)(b+0x188),
           *(unsigned*)(b+0x18C), *(unsigned*)(b+0x190));
    printf("  staging(+104)=%08X preload(+108)=%08X offs(+10C)=%08X "
           "playing(+1EC)=%d u141(+234)=%u u217(+364)=%u\n",
           *(unsigned*)(b+0x104), *(unsigned*)(b+0x108),
           *(unsigned*)(b+0x10C), *(int*)(b+0x1EC),
           *(unsigned*)(b+0x234), *(unsigned*)(b+0x364));
    printf("  hex:");
    for (i = 0; i < 928; i++) {
        if ((i & 31) == 0) printf("\n   %03X:", i);
        printf(" %02X", b[i]);
    }
    printf("\n");
}

int main(int argc, char** argv) {
    HMODULE lib;
    PFN_Open pOpen; PFN_Close pClose; PFN_DoFrame pDo;
    PFN_NextFrame pNext; PFN_Goto pGoto;
    DWORD delay = 0; int ndo = 13, i;
    void* h;

    if (argc < 3) { printf("usage: probe <dll> <bik> [delayMs] [ndo]\n"); return 2; }
    if (argc >= 4) delay = (DWORD)atoi(argv[3]);
    if (argc >= 5) ndo = atoi(argv[4]);

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                 SEM_NOOPENFILEERRORBOX);
    lib = LoadLibraryA(argv[1]);
    if (!lib) { printf("loadfail %u\n", GetLastError()); return 2; }
    pOpen  = (PFN_Open)GetProcAddress(lib, "_BinkOpen@8");
    pClose = (PFN_Close)GetProcAddress(lib, "_BinkClose@4");
    pDo    = (PFN_DoFrame)GetProcAddress(lib, "_BinkDoFrame@4");
    pNext  = (PFN_NextFrame)GetProcAddress(lib, "_BinkNextFrame@4");
    pGoto  = (PFN_Goto)GetProcAddress(lib, "_BinkGoto@12");
    if (!pOpen || !pDo || !pNext || !pGoto) { printf("noexport\n"); return 2; }

    h = pOpen(argv[2], 0);
    if (!h) { printf("openfail\n"); return 2; }
    g_b = (unsigned char*)h;
    if (delay) Sleep(delay);
    dump("after open+delay");

    for (i = 0; i < ndo; i++) {
        int r = pDo(h);
        printf("do[%d] ret=%d (FrameNum=%u gate=%d eof=%u rerr=%d)\n",
               i, r, *(unsigned*)((unsigned char*)h + 0x0C),
               *(int*)((unsigned char*)h + 0x280),
               *(unsigned*)((unsigned char*)h + 0x12C),
               *(int*)((unsigned char*)h + 0x1C));
        pNext(h);
    }
    printf("goto(100): "); { pGoto(h, 100, 0); printf("FrameNum=%u gate=%d eof=%u rerr=%d\n",
           *(unsigned*)((unsigned char*)h + 0x0C),
           *(int*)((unsigned char*)h + 0x280),
           *(unsigned*)((unsigned char*)h + 0x12C),
           *(int*)((unsigned char*)h + 0x1C)); }
    printf("doC ret=%d\n", pDo(h));
    dump("after sequence");
    pClose(h);
    return 0;
}
