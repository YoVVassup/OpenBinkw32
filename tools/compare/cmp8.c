#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned short u16;

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);

static PFN_Open  o_open,  m_open;
static PFN_Close o_close, m_close;
static PFN_DoFrame o_do, m_do;
static PFN_Copy  o_copy,  m_copy;

static const char* modename(int v) {
    static const char* n[8] = { "0", "VD", "IL", "VD|IL", "WD", "VD|WD", "IL|WD", "ALL" };
    return n[v & 7];
}

int main(int argc, char** argv) {
    HMODULE ho, hm;
    unsigned W, H;
    int dw, dh;
    u16 *bo, *bm;
    int om, cm, fails = 0, checked = 0, firstBad = 1;
    const char* origPath;

    if (argc < 3) { printf("usage: cmp8 <our dll> <file> [orig dll]\n"); return 2; }
    origPath = (argc > 3) ? argv[3] : getenv("BINK_ORIG_DLL");
    if (!origPath) origPath = "E:\\Git\\Proxy_Bink32w\\Real\\binkw32_1.0q.dll";
    ho = LoadLibraryA(origPath);
    hm = LoadLibraryA(argv[1]);
    if (!ho || !hm) { printf("LoadLibrary failed orig=%p (%s) ours=%p\n", (void*)ho, origPath, (void*)hm); return 1; }

    o_open = (PFN_Open)GetProcAddress(ho, "_BinkOpen@8");
    o_close = (PFN_Close)GetProcAddress(ho, "_BinkClose@4");
    o_do = (PFN_DoFrame)GetProcAddress(ho, "_BinkDoFrame@4");
    o_copy = (PFN_Copy)GetProcAddress(ho, "_BinkCopyToBuffer@28");
    m_open = (PFN_Open)GetProcAddress(hm, "_BinkOpen@8");
    m_close = (PFN_Close)GetProcAddress(hm, "_BinkClose@4");
    m_do = (PFN_DoFrame)GetProcAddress(hm, "_BinkDoFrame@4");
    m_copy = (PFN_Copy)GetProcAddress(hm, "_BinkCopyToBuffer@28");
    if (!o_open || !m_open || !o_copy || !m_copy || !o_do || !m_do) {
        printf("missing export\n"); return 1;
    }

    {
        void* bh = m_open(argv[2], 0);
        unsigned char* p;
        if (!bh) { printf("probe open failed\n"); return 1; }
        p = (unsigned char*)bh;
        W = *(unsigned*)p; H = *(unsigned*)(p + 4);
        m_close(bh);
    }
    dw = (int)W * 2 + 64;
    dh = (int)H * 4 + 64;
    printf("video %ux%u  buf %dx%d\n", W, H, dw, dh);

    bo = (u16*)malloc((size_t)dw * dh * 4);
    bm = (u16*)malloc((size_t)dw * dh * 4);
    if (!bo || !bm) { printf("oom\n"); return 1; }

    for (om = 0; om < 8; om++) {
        void* ho_b = o_open(argv[2], (unsigned)om << 28);
        void* hm_b = m_open(argv[2], (unsigned)om << 28);
        unsigned char *po, *pm;
        if (!ho_b || !hm_b) {
            printf("open failed om=%d orig=%p ours=%p\n", om, (void*)ho_b, (void*)hm_b);
            if (ho_b) o_close(ho_b);
            if (hm_b) m_close(hm_b);
            fails++; continue;
        }
        po = (unsigned char*)ho_b; pm = (unsigned char*)hm_b;
        if (*(unsigned*)po != *(unsigned*)pm || *(unsigned*)(po + 4) != *(unsigned*)(pm + 4)) {
            printf("SIZE MISMATCH om=%d: orig %ux%u ours %ux%u\n", om,
                   *(unsigned*)po, *(unsigned*)(po + 4), *(unsigned*)pm, *(unsigned*)(pm + 4));
            fails++;
        }
        o_do(ho_b); m_do(hm_b);
        /* Surface formats under test: 565(2B), 32(4B), 32R(4B), 24(3B). */
        {
            static const int surfs[4] = { 10, 3, 4, 1 };
            static const int sbpp[4]  = { 2, 4, 4, 3 };
            int si;
            for (si = 0; si < 4; si++) {
                int sf = surfs[si], bpp = sbpp[si];
                for (cm = 0; cm < 8; cm++) {
                    unsigned fl = ((unsigned)sf) | ((unsigned)cm << 28);
                    size_t nbytes = (size_t)dw * dh * (size_t)bpp;
                    int diff, i, n = dw * dh, bad = -1;
                    unsigned char *bo8, *bm8;
                    memset(bo, 0xAB, nbytes);
                    memset(bm, 0xAB, nbytes);
                    o_copy(ho_b, bo, dw * bpp, dh, 0, 0, (int)fl);
                    m_copy(hm_b, bm, dw * bpp, dh, 0, 0, (int)fl);
                    bo8 = (unsigned char*)bo; bm8 = (unsigned char*)bm;
                    diff = 0;
                    for (i = 0; i < n * bpp; i++) if (bo8[i] != bm8[i]) { diff++; if (bad < 0) bad = i / bpp; }
                    checked++;
                    if (diff) {
                        fails++;
                        if (firstBad) {
                            firstBad = 0;
                            printf("FIRST BAD om=%d(%s) sf=%d cm=%d(%s): %d/%d bytes differ, at px %d (row %d col %d)\n",
                                   om, modename(om), sf, cm, modename(cm), diff, n * bpp, bad, bad / dw, bad % dw);
                            printf("  orig=%02X ours=%02X\n", bo8[bad * bpp], bm8[bad * bpp]);
                        }
                        printf("  om=%d sf=%d cm=%d -> %d bytes differ\n", om, sf, cm, diff);
                    }
                }
            }
        }
        /* YV12 (sf=15): planar Y(pitch*height) + V + U; pitch=dw (even).
           Full-buffer compare (dw*dh*4) so stray writes past the 1.5x
           YV12 contract size are caught too. */
        {
            size_t nbytes = (size_t)dw * dh * 4;
            int diff;
            size_t i;
            for (cm = 0; cm < 8; cm++) {
                unsigned fl = 15u | ((unsigned)cm << 28);
                size_t bad = (size_t)-1;
                unsigned char *bo8, *bm8;
                memset(bo, 0xAB, nbytes);
                memset(bm, 0xAB, nbytes);
                o_copy(ho_b, bo, dw, dh, 0, 0, (int)fl);
                m_copy(hm_b, bm, dw, dh, 0, 0, (int)fl);
                bo8 = (unsigned char*)bo; bm8 = (unsigned char*)bm;
                diff = 0;
                for (i = 0; i < nbytes; i++) if (bo8[i] != bm8[i]) { diff++; if (bad == (size_t)-1) bad = i; }
                checked++;
                if (diff) {
                    fails++;
                    if (firstBad) {
                        firstBad = 0;
                        printf("FIRST BAD om=%d(%s) sf=YV12 cm=%d(%s): %d/%u bytes differ, at off %u (row %u col %u)\n",
                               om, modename(om), cm, modename(cm), diff, (unsigned)nbytes, (unsigned)bad,
                               (unsigned)(bad / dw), (unsigned)(bad % dw));
                        printf("  orig=%02X ours=%02X\n", bo8[bad], bm8[bad]);
                    }
                    printf("  om=%d sf=YV12 cm=%d -> %d bytes differ\n", om, cm, diff);
                }
            }
        }
        o_close(ho_b); m_close(hm_b);
    }
    printf("\nchecked %d combos, %d failed\n", checked, fails);
    free(bo); free(bm);
    return fails ? 1 : 0;
}
