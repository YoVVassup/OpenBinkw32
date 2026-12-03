// ============================================================================
// frame_dump.c — dump our decoder's frames as raw YV12 for differential
// comparison against FFmpeg.
//
//   frame_dump <our dll> <file.bik> <out.raw>
//
// Prints "W H frames" to stdout; writes W*H + 2*(W/2)*(H/2) bytes per frame
// (Y plane, then V, then U) to out.raw. One frame after another.
// ============================================================================
#include <windows.h>
#include <stdio.h>
typedef unsigned char u8;
#include <stdlib.h>
#include <string.h>

typedef void* (__stdcall *PFN_Open)(const char*, unsigned);
typedef int   (__stdcall *PFN_Close)(void*);
typedef int   (__stdcall *PFN_DoFrame)(void*);
typedef int   (__stdcall *PFN_Goto)(void*, int, int);
typedef int   (__stdcall *PFN_Copy)(void*, void*, int, int, int, int, int);

int main(int argc, char** argv) {
    HMODULE hm;
    PFN_Open o_open; PFN_Close o_close; PFN_DoFrame o_do; PFN_Goto o_goto; PFN_Copy o_copy;
    void* bink;
    unsigned W, H, numFrames;
    int pitch;
    u8* buf;
    FILE* out;
    unsigned f;

    if (argc < 4) { printf("usage: frame_dump <dll> <file.bik> <out.raw>\n"); return 2; }
    hm = LoadLibraryA(argv[1]);
    if (!hm) { printf("LoadLibrary failed\n"); return 1; }
    o_open = (PFN_Open)GetProcAddress(hm, "_BinkOpen@8");
    o_close = (PFN_Close)GetProcAddress(hm, "_BinkClose@4");
    o_do = (PFN_DoFrame)GetProcAddress(hm, "_BinkDoFrame@4");
    o_goto = (PFN_Goto)GetProcAddress(hm, "_BinkGoto@12");
    o_copy = (PFN_Copy)GetProcAddress(hm, "_BinkCopyToBuffer@28");
    if (!o_open || !o_close || !o_do || !o_goto || !o_copy) { printf("missing export\n"); return 1; }

    bink = o_open(argv[2], 0);
    if (!bink) { printf("open failed\n"); return 1; }
    W = *(unsigned*)bink;
    H = *((unsigned*)bink + 1);
    numFrames = *((unsigned*)bink + 2);

    pitch = (int)W;
    buf = (u8*)malloc((size_t)pitch * H * 2);
    if (!buf) { printf("oom\n"); o_close(bink); return 1; }

    out = fopen(argv[3], "wb");
    if (!out) { printf("cannot open output\n"); free(buf); o_close(bink); return 1; }

    printf("%u %u %u\n", W, H, numFrames);
    fflush(stdout);

    for (f = 1; f <= numFrames; f++) {
        size_t frameBytes = (size_t)W * H + 2 * ((size_t)(W / 2) * (H / 2));
        o_goto(bink, (int)f, 0);
        o_do(bink);
        memset(buf, 0, (size_t)pitch * H * 2);
        o_copy(bink, buf, pitch, (int)H, 0, 0, 15);
        fwrite(buf, 1, frameBytes, out);
    }
    fclose(out);
    free(buf);
    o_close(bink);
    FreeLibrary(hm);
    return 0;
}
