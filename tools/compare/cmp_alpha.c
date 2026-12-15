#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "binkw32.h"

/* BINKALPHA open flag: original enables alpha only when BOTH the open flag
   and the file header flag carry 0x100000. */
#define ALPHA_OPEN 0x00100000u

typedef HBINK (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(HBINK);
typedef int   (__stdcall *PFN_Do)(HBINK);

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: cmp_alpha <our.dll> <file.bik> [orig.dll]\n"); return 2; }
    HMODULE hm = LoadLibraryA(argv[1]);
    PFN_Open m_open = (PFN_Open)GetProcAddress(hm, "_BinkOpen@8");
    PFN_Close m_close = (PFN_Close)GetProcAddress(hm, "_BinkClose@4");
    PFN_Do m_do = (PFN_Do)GetProcAddress(hm, "_BinkDoFrame@4");
    if (!m_open || !m_close || !m_do) { printf("missing exports (ours)\n"); return 2; }

    int haveOrig = (argc >= 4);
    HMODULE ho = NULL; PFN_Open o_open = NULL; PFN_Close o_close = NULL; PFN_Do o_do = NULL;
    if (haveOrig) {
        ho = LoadLibraryA(argv[3]);
        o_open = (PFN_Open)GetProcAddress(ho, "_BinkOpen@8");
        o_close = (PFN_Close)GetProcAddress(ho, "_BinkClose@4");
        o_do = (PFN_Do)GetProcAddress(ho, "_BinkDoFrame@4");
        if (!o_open || !o_close || !o_do) { printf("missing exports (orig)\n"); return 2; }
    }

    HBINK mb = m_open(argv[2], ALPHA_OPEN);
    if (!mb) { printf("open failed (ours)\n"); return 2; }
    m_do(mb);
    unsigned char* mbase = (unsigned char*)mb;
    unsigned W = *(unsigned*)mbase;
    unsigned H = *(unsigned*)(mbase + 4);
    unsigned char* maplane = mb->APlane;

    void* oaplane = NULL;
    unsigned oW = W;
    if (haveOrig) {
        HBINK ob = o_open(argv[2], ALPHA_OPEN);
        if (!ob) { printf("open failed (orig)\n"); m_close(mb); return 2; }
        o_do(ob);
        unsigned char* obase = (unsigned char*)ob;
        oW = *(unsigned*)obase;
        /* Original alpha plane pointer lives at +196 (+0xC4). +220 (+0xDC)
           is the dirty-rect map, not alpha. */
        oaplane = *(void**)(obase + 196);
        o_close(ob);
    }

    int bad = 0, first = -1;
    if (haveOrig && oaplane) {
        for (unsigned i = 0; i < W * H; i++) {
            unsigned char a = maplane ? maplane[i] : 0;
            unsigned char b = ((unsigned char*)oaplane)[i];
            if (a != b) { bad++; if (first < 0) first = (int)i; }
        }
    }
    printf("alpha plane %ux%u: %d bad", W, H, bad);
    if (first >= 0) {
        int r = first / W, c = first % W;
        printf("  first bad px %d (r%d c%d): ours=%d orig=%d",
               first, r, c, maplane[first], ((unsigned char*)oaplane)[first]);
    }
    printf("\n");
    if (!haveOrig) printf("(no orig dll given; ours APlane %s, %u non-zero)\n",
        maplane ? "present" : "NULL",
        maplane ? (unsigned)0 : 0u);
    m_close(mb);
    return (bad == 0) ? 0 : 1;
}