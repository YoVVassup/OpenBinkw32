#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);

static PFN_Open  o_open, m_open;
static PFN_Close o_close, m_close;
static PFN_DoFrame o_do, m_do;
static PFN_Copy  o_copy, m_copy;

int main(int argc, char** argv) {
    if (argc < 4) { printf("usage: dump_u <our dll> <orig dll> <file.bik>\n"); return 2; }
    HMODULE hm = LoadLibraryA(argv[1]);
    HMODULE ho = LoadLibraryA(argv[2]);
    if (!hm || !ho) { printf("LoadLibrary failed\n"); return 1; }
    m_open=(PFN_Open)GetProcAddress(hm,"_BinkOpen@8");
    m_close=(PFN_Close)GetProcAddress(hm,"_BinkClose@4");
    m_do=(PFN_DoFrame)GetProcAddress(hm,"_BinkDoFrame@4");
    m_copy=(PFN_Copy)GetProcAddress(hm,"_BinkCopyToBuffer@28");
    o_open=(PFN_Open)GetProcAddress(ho,"_BinkOpen@8");
    o_close=(PFN_Close)GetProcAddress(ho,"_BinkClose@4");
    o_do=(PFN_DoFrame)GetProcAddress(ho,"_BinkDoFrame@4");
    o_copy=(PFN_Copy)GetProcAddress(ho,"_BinkCopyToBuffer@28");

    /* probe dims via our dll */
    void* hb = m_open(argv[3], 0);
    if (!hb) { printf("open failed\n"); return 1; }
    unsigned W = *(unsigned*)hb, H = *((unsigned*)hb+1);
    m_close(hb);
    int pitch = (int)W; /* native pitch for YV12 */
    size_t ySz = (size_t)pitch * H;
    size_t uvSz = (size_t)(pitch/2) * (H/2);
    size_t total = ySz + 2*uvSz;
    unsigned char *bo = calloc(1, total);
    unsigned char *bm = calloc(1, total);

    void* ho_b = o_open(argv[3], 0);
    void* hm_b = m_open(argv[3], 0);
    o_do(ho_b); m_do(hm_b);
    /* surface 15 = YV12, flags = 15 | (0<<28) */
    o_copy(ho_b, bo, pitch, (int)H, 0, 0, 15);
    m_copy(hm_b, bm, pitch, (int)H, 0, 0, 15);

    /* U plane starts after Y + V */
    size_t uOff = ySz + uvSz;
    int uvW = (int)W/2, uvH = (int)H/2;
    printf("W=%u H=%u pitch=%d uvW=%d uvH=%d uOff=%u\n", W, H, pitch, uvW, uvH, (unsigned)uOff);
    printf("Differing U samples (orig vs ours):\n");
    int cnt = 0;
    for (int r = 0; r < uvH; r++) {
        for (int c = 0; c < uvW; c++) {
            size_t idx = uOff + r*(pitch/2) + c;
            if (bo[idx] != bm[idx]) {
                printf("  U row=%d col=%d off=%u orig=%02X ours=%02X\n", r, c, (unsigned)idx, bo[idx], bm[idx]);
                cnt++;
            }
        }
    }
    printf("total differing U samples: %d\n", cnt);

    o_close(ho_b); m_close(hm_b);
    free(bo); free(bm);
    return 0;
}
