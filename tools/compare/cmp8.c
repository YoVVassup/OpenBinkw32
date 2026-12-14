#include <windows.h>
#include "binkw32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned short u16;

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef int   (__stdcall *PFN_Goto)(void*, int, int);
typedef int   (__stdcall *PFN_Rects)(void*, int);

static PFN_Open  o_open,  m_open;
static PFN_Close o_close, m_close;
static PFN_DoFrame o_do, m_do;
static PFN_Copy  o_copy,  m_copy;
static PFN_Goto  o_goto,  m_goto;
static PFN_Rects o_rects, m_rects;

static const char* modename(int v) {
    static const char* n[8] = { "0", "VD", "IL", "VD|IL", "WD", "VD|WD", "IL|WD", "ALL" };
    return n[v & 7];
}

/* Compare the alpha plane (APlane) of two handles after a decode.
   Returns silently when either side has no alpha plane. */
static void check_alpha(HBINK ho, HBINK hm, int* fails, int* checked,
                        int frame, const char* tag) {
    size_t n, i;
    int diff = 0, bad = -1;
    if (!ho || !hm || !ho->APlane || !hm->APlane) return;
    n = (size_t)ho->yStride * (size_t)ho->Height;
    if (hm->yStride != ho->yStride || hm->Height != ho->Height) {
        printf("  ALPHA %s frame %d: plane geometry mismatch (ours %dx%d vs %dx%d)\n",
               tag, frame, hm->yStride, hm->Height, ho->yStride, ho->Height);
        (*fails)++; (*checked)++;
        return;
    }
    for (i = 0; i < n; i++)
        if (ho->APlane[i] != hm->APlane[i]) { diff++; if (bad < 0) bad = (int)i; }
    (*checked)++;
    if (diff) {
        (*fails)++;
        printf("  ALPHA %s frame %d: %d/%u bytes differ (first at %d)\n",
               tag, frame, diff, (unsigned)n, bad);
    }
}

/* Default orig DLL: the sibling Proxy_Bink32w checkout has lived on E: and now
   on I: - first candidate that exists wins. Falls back to the first entry when
   neither does, so the LoadLibrary failure below names a path, not NULL. */
static const char* default_orig_dll(void) {
    static const char* const cands[] = {
        "E:\\Git\\Proxy_Bink32w\\Real\\binkw32_1.0q.dll",
        "I:\\Git\\Proxy_Bink32w\\Real\\binkw32_1.0q.dll",
        NULL
    };
    const char* const* p;
    for (p = cands; *p; p++)
        if (GetFileAttributesA(*p) != INVALID_FILE_ATTRIBUTES) return *p;
    return cands[0];
}

int main(int argc, char** argv) {
    HMODULE ho, hm;
    unsigned W, H;
    int dw, dh;
    u16 *bo, *bm;
    int om, cm, fails = 0, checked = 0, firstBad = 1;
    const char* origPath;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("usage: cmp8 <our dll> <file> [orig dll]\n"); return 2; }
    origPath = (argc > 3) ? argv[3] : getenv("BINK_ORIG_DLL");
    if (!origPath || !*origPath) origPath = default_orig_dll();
    ho = LoadLibraryA(origPath);
    hm = LoadLibraryA(argv[1]);
    if (!ho || !hm) { printf("LoadLibrary failed orig=%p (%s) ours=%p\n", (void*)ho, origPath, (void*)hm); return 1; }

    o_open = (PFN_Open)GetProcAddress(ho, "_BinkOpen@8");
    o_close = (PFN_Close)GetProcAddress(ho, "_BinkClose@4");
    o_do = (PFN_DoFrame)GetProcAddress(ho, "_BinkDoFrame@4");
    o_copy = (PFN_Copy)GetProcAddress(ho, "_BinkCopyToBuffer@28");
    o_goto = (PFN_Goto)GetProcAddress(ho, "_BinkGoto@12");
    o_rects = (PFN_Rects)GetProcAddress(ho, "_BinkGetRects@8");
    m_open = (PFN_Open)GetProcAddress(hm, "_BinkOpen@8");
    m_close = (PFN_Close)GetProcAddress(hm, "_BinkClose@4");
    m_do = (PFN_DoFrame)GetProcAddress(hm, "_BinkDoFrame@4");
    m_copy = (PFN_Copy)GetProcAddress(hm, "_BinkCopyToBuffer@28");
    m_goto = (PFN_Goto)GetProcAddress(hm, "_BinkGoto@12");
    m_rects = (PFN_Rects)GetProcAddress(hm, "_BinkGetRects@8");
    if (!o_open || !m_open || !o_copy || !m_copy || !o_do || !m_do || !o_goto || !m_goto) {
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
        if (om == 0) check_alpha(ho_b, hm_b, &fails, &checked, 0, "MAIN");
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
    /* Multi-frame pass: BinkDoFrame alone never advances the frame (the
       LastDecoded gate at binkw32.c:2862 returns immediately once the
       current frame is decoded), so walk frames 1..300 through BinkGoto —
       that is what actually exercises RESIDUE / MOTION / INTER decode and
       the copy path on inter frames. Buffers are memset ONCE: orig's blit
       only writes the frame's dirty rects, so a per-frame memset fabricates
       differences against our full-frame blit; on a persistent buffer the
       byte streams match (unchanged regions carry the previous frame's
       pixels either way — persdiff ground truth). */
    {
        void* ho_b = o_open(argv[2], 0);
        void* hm_b = m_open(argv[2], 0);
        int f, mfails = 0;
        size_t n2 = (size_t)dw * dh;
        if (!ho_b || !hm_b) {
            printf("multiframe open failed orig=%p ours=%p\n", (void*)ho_b, (void*)hm_b);
            fails++;
            if (ho_b) o_close(ho_b);
            if (hm_b) m_close(hm_b);
        } else {
            memset(bo, 0xAB, n2 * 2);
            memset(bm, 0xAB, n2 * 2);
            for (f = 1; f <= 300; f++) {
                int diff;
                size_t i;
                o_goto(ho_b, f, 0); m_goto(hm_b, f, 0);
                o_do(ho_b); m_do(hm_b);
                check_alpha(ho_b, hm_b, &fails, &checked, f, "MULTIFRAME");
                {
                    int ro = o_rects ? o_rects(ho_b, 0) : -1;
                    int rm = m_rects ? m_rects(hm_b, 0) : -1;
                    checked++;
                    if (ro != rm) {
                        fails++; mfails++;
                        if (mfails <= 3)
                            printf("  MULTIFRAME frame %d: rects orig=%d ours=%d\n", f, ro, rm);
                    }
                }
                o_copy(ho_b, bo, dw * 2, dh, 0, 0, 10);
                m_copy(hm_b, bm, dw * 2, dh, 0, 0, 10);
                diff = 0;
                for (i = 0; i < n2 * 2; i++)
                    if (((unsigned char*)bo)[i] != ((unsigned char*)bm)[i]) diff++;
                checked++;
                if (diff) {
                    fails++; mfails++;
                    if (mfails <= 3)
                        printf("  MULTIFRAME frame %d: %d/%u bytes differ\n", f, diff, (unsigned)(n2 * 2));
                }
            }
            o_close(ho_b); m_close(hm_b);
            printf("multiframe: 300 goto frames checked, %d bad\n", mfails);
        }
    }
    /* BINKFROMMEMORY pass: both DLLs open the same in-memory image and
       walk 300 frames on persistent buffers; compare pixels, the raw
       accounting slots (+32/+244/+248/+264/+332/+336/+480/+568/+600), and
       that the caller buffer survived open/decode/close untouched (orig
       :16023 skips radfree(+264) when +32 carries BINKFROMMEMORY). */
    {
        FILE* fp = fopen(argv[2], "rb");
        unsigned char* img = NULL, *img0 = NULL;
        long imgSz = 0;
        void* ho_b = NULL, *hm_b = NULL;
        int f, ffails = 0;
        size_t n2 = (size_t)dw * dh;
        if (!fp) {
            printf("frommem: cannot re-read %s\n", argv[2]);
            fails++;
        } else {
            fseek(fp, 0, SEEK_END); imgSz = ftell(fp); fseek(fp, 0, SEEK_SET);
            img = (unsigned char*)malloc((size_t)imgSz);
            img0 = (unsigned char*)malloc((size_t)imgSz);
            if (!img || !img0 || fread(img, 1, (size_t)imgSz, fp) != (size_t)imgSz) {
                printf("frommem: image alloc/read failed\n");
                fails++;
            } else {
                memcpy(img0, img, (size_t)imgSz);
                fclose(fp); fp = NULL;
                ho_b = o_open((const char*)img, 0x04000000u);
                hm_b = m_open((const char*)img, 0x04000000u);
                if (!ho_b || !hm_b) {
                    printf("frommem open failed orig=%p ours=%p\n", (void*)ho_b, (void*)hm_b);
                    fails++;
                } else {
                    memset(bo, 0xAB, n2 * 2);
                    memset(bm, 0xAB, n2 * 2);
                    for (f = 1; f <= 300; f++) {
                        int diff;
                        size_t i;
                        o_goto(ho_b, f, 0); m_goto(hm_b, f, 0);
        o_do(ho_b); m_do(hm_b);
        check_alpha(ho_b, hm_b, &fails, &checked, f, "FROMMEM");
                        {
                            int ro = o_rects ? o_rects(ho_b, 0) : -1;
                            int rm = m_rects ? m_rects(hm_b, 0) : -1;
                            checked++;
                            if (ro != rm) {
                                fails++; ffails++;
                                if (ffails <= 3)
                                    printf("  FROMMEM frame %d: rects orig=%d ours=%d\n", f, ro, rm);
                            }
                        }
                        o_copy(ho_b, bo, dw * 2, dh, 0, 0, 10);
                        m_copy(hm_b, bm, dw * 2, dh, 0, 0, 10);
                        diff = 0;
                        for (i = 0; i < n2 * 2; i++)
                            if (((unsigned char*)bo)[i] != ((unsigned char*)bm)[i]) diff++;
                        checked++;
                        if (diff) {
                            fails++; ffails++;
                            if (ffails <= 3)
                                printf("  FROMMEM frame %d: %d/%u bytes differ\n", f, diff, (unsigned)(n2 * 2));
                        }
                    }
                    {
                        static const int slots[] = { 32, 244, 248, 264, 332, 336, 480, 568, 600 };
                        unsigned* uo = (unsigned*)ho_b;
                        unsigned* um = (unsigned*)hm_b;
                        int s;
                        for (s = 0; s < (int)(sizeof(slots) / sizeof(slots[0])); s++) {
                            checked++;
                            if (uo[slots[s] / 4] != um[slots[s] / 4]) {
                                printf("frommem STAT +%d: orig %u ours %u\n",
                                       slots[s], uo[slots[s] / 4], um[slots[s] / 4]);
                                fails++; ffails++;
                            }
                        }
                    }
                    o_close(ho_b); m_close(hm_b);
                    if (memcmp(img, img0, (size_t)imgSz) != 0) {
                        printf("frommem: caller buffer MUTATED by open/decode/close\n");
                        fails++; ffails++;
                    }
                    printf("frommem: 300 goto frames + 9 stat slots checked, %d bad\n", ffails);
                }
            }
            if (fp) fclose(fp);
            free(img); free(img0);
        }
    }
    printf("\nchecked %d combos, %d failed\n", checked, fails);
    free(bo); free(bm);
    return fails ? 1 : 0;
}
