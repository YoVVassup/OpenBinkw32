// yuv_diff.c — dump frame N's decoded YUV from BOTH our and the original DLL,
// then diff them and report the first differing 8x8 block on the Y plane.
//
//   yuv_diff <our dll> <file.bik> [orig dll] [frame] [outdir]
//
// Defaults: orig = BINK_ORIG_DLL or first existing candidate; frame = 9;
// outdir = current dir. Writes <outdir>/ours.yuv and <outdir>/orig.yuv
// (W*H + 2*(W/2)*(H/2) bytes each, Y then V then U), prints "W H" and
// the first differing block (bx,by) plus its 8x8 contents on both sides.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);
typedef int   (__stdcall *PFN_Goto)(void*, int, int);

static PFN_Open  o_open, m_open;
static PFN_Close o_close, m_close;
static PFN_DoFrame o_do, m_do;
static PFN_Copy  o_copy, m_copy;
static PFN_Goto  o_goto, m_goto;

static const char* default_orig_dll(void) {
    static const char* const cands[] = {
        "E:\\Git\\Proxy_Bink32w\\Real\\binkw32_1.0q.dll",
        "I:\\Git\\Proxy_Bink32w\\Real\\binkw32_1.0q.dll", NULL };
    const char* const* p;
    for (p = cands; *p; p++)
        if (GetFileAttributesA(*p) != INVALID_FILE_ATTRIBUTES) return *p;
    return cands[0];
}

static int dump_frame(const char* dll, const char* file, int frame, const char* outpath,
                      unsigned* Wp, unsigned* Hp) {
    HMODULE h = LoadLibraryA(dll);
    PFN_Open po; PFN_Close pc; PFN_DoFrame pd; PFN_Copy pcp; PFN_Goto pg;
    void* bink; unsigned W, H; int pitch; u8* buf; FILE* out; size_t frameBytes;
    if (!h) { printf("LoadLibrary failed: %s\n", dll); return 1; }
    po = (PFN_Open)GetProcAddress(h, "_BinkOpen@8");
    pc = (PFN_Close)GetProcAddress(h, "_BinkClose@4");
    pd = (PFN_DoFrame)GetProcAddress(h, "_BinkDoFrame@4");
    pcp = (PFN_Copy)GetProcAddress(h, "_BinkCopyToBuffer@28");
    pg = (PFN_Goto)GetProcAddress(h, "_BinkGoto@12");
    if (!po || !pc || !pd || !pcp || !pg) { printf("missing export in %s\n", dll); FreeLibrary(h); return 1; }
    bink = po(file, 0);
    if (!bink) { printf("open failed: %s\n", file); FreeLibrary(h); return 1; }
    W = *(unsigned*)bink; H = *((unsigned*)bink + 1);
    pitch = (int)W;
    buf = (u8*)malloc((size_t)pitch * H * 2);
    if (!buf) { printf("oom\n"); pc(bink); FreeLibrary(h); return 1; }
    out = fopen(outpath, "wb");
    if (!out) { printf("cannot open %s\n", outpath); free(buf); pc(bink); FreeLibrary(h); return 1; }
    pg(bink, frame, 0);
    pd(bink);
    memset(buf, 0, (size_t)pitch * H * 2);
    pcp(bink, buf, pitch, (int)H, 0, 0, 15);
    frameBytes = (size_t)W * H + 2 * ((size_t)(W / 2) * (H / 2));
    fwrite(buf, 1, frameBytes, out);
    fclose(out);
    free(buf);
    pc(bink);
    FreeLibrary(h);
    *Wp = W; *Hp = H;
    return 0;
}

int main(int argc, char** argv) {
    const char* ourDll, *file, *origDll, *outdir;
    int frame;
    unsigned W = 0, H = 0, Wo = 0, Ho = 0;
    char oursPath[512], origPath[512];
    u8 *a, *b;
    size_t yBytes, uvBytes, i, bx, by, firstBx = 0, firstBy = 0;
    int found = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("usage: yuv_diff <our dll> <file.bik> [orig dll] [frame] [outdir]\n"); return 2; }
    ourDll = argv[1]; file = argv[2];
    origDll = (argc > 3 && argv[3] && argv[3][0]) ? argv[3] : default_orig_dll();
    frame = (argc > 4) ? atoi(argv[4]) : 9;
    outdir = (argc > 5) ? argv[5] : ".";
    snprintf(oursPath, sizeof(oursPath), "%s/ours.yuv", outdir);
    snprintf(origPath, sizeof(origPath), "%s/orig.yuv", outdir);

    if (dump_frame(ourDll, file, frame, oursPath, &W, &H)) return 1;
    if (dump_frame(origDll, file, frame, origPath, &Wo, &Ho)) return 1;
    if (W != Wo || H != Ho) { printf("size mismatch %ux%u vs %ux%u\n", W, H, Wo, Ho); return 1; }

    yBytes = (size_t)W * H;
    uvBytes = 2 * ((size_t)(W / 2) * (H / 2));
    a = (u8*)malloc(yBytes + uvBytes);
    b = (u8*)malloc(yBytes + uvBytes);
    {
        FILE* f1 = fopen(oursPath, "rb"); FILE* f2 = fopen(origPath, "rb");
        fread(a, 1, yBytes + uvBytes, f1); fread(b, 1, yBytes + uvBytes, f2);
        fclose(f1); fclose(f2);
    }
    printf("W=%u H=%u frame=%d\n", W, H, frame);

    // Check each plane: Y (offset 0), V (offset yBytes), U (offset yBytes+uvPlaneBytes)
    {
        size_t uvPlaneBytes = (size_t)(W / 2) * (H / 2);
        const char* names[3] = { "Y", "V", "U" };
        size_t offs[3] = { 0, yBytes, yBytes + uvPlaneBytes };
        size_t strides[3] = { W, W / 2, W / 2 };
        size_t heights[3] = { H, H / 2, H / 2 };
        size_t widths[3] = { W, W / 2, W / 2 };
        int p;
        for (p = 0; p < 3; p++) {
            int pdiff = 0; size_t pbx = 0, pby = 0, pi;
            for (by = 0; by < heights[p] / 8 && !pdiff; by++)
                for (bx = 0; bx < widths[p] / 8 && !pdiff; bx++) {
                    int diff = 0;
                    for (i = 0; i < 8 && !diff; i++)
                        for (size_t j = 0; j < 8; j++)
                            if (a[offs[p] + (by * 8 + i) * strides[p] + bx * 8 + j] !=
                                b[offs[p] + (by * 8 + i) * strides[p] + bx * 8 + j]) { diff = 1; break; }
                    if (diff) { pbx = bx; pby = by; pdiff = 1; }
                }
            if (!pdiff) printf("plane %s: identical\n", names[p]);
            else printf("plane %s: first diff block bx=%zu by=%zu (px=%zu py=%zu)\n",
                        names[p], pbx, pby, pbx * 8, pby * 8);
        }
    }
    for (by = 0; by < H / 8 && !found; by++)
        for (bx = 0; bx < W / 8 && !found; bx++) {
            int diff = 0;
            for (i = 0; i < 8 && !diff; i++)
                for (size_t j = 0; j < 8; j++)
                    if (a[(by * 8 + i) * W + bx * 8 + j] != b[(by * 8 + i) * W + bx * 8 + j]) { diff = 1; break; }
            if (diff) { firstBx = bx; firstBy = by; found = 1; }
        }
    if (!found) { printf("Y planes identical\n"); }
    else {
        printf("first diff block: bx=%zu by=%zu (pixel x=%zu y=%zu)\n",
               firstBx, firstBy, firstBx * 8, firstBy * 8);
        printf("--- ours ---\n");
        for (i = 0; i < 8; i++) {
            for (size_t j = 0; j < 8; j++) printf("%02x ", a[(firstBy * 8 + i) * W + firstBx * 8 + j]);
            printf("\n");
        }
        printf("--- orig ---\n");
        for (i = 0; i < 8; i++) {
            for (size_t j = 0; j < 8; j++) printf("%02x ", b[(firstBy * 8 + i) * W + firstBx * 8 + j]);
            printf("\n");
        }
    }
    free(a); free(b);
    return 0;
}
