// ============================================================================
// binkbuffer_check.c
// ============================================================================

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BINKBUFFERDIBSECTION 2

typedef struct BINKBUFFER {
    int width, height, winWidth, winHeight;
    unsigned int scaleOpts;
    void* lockPtr; int lockPitch;
    int borderX, borderY;
    int screenW, screenH; unsigned int displayBits;
    int borderR, borderB;
    unsigned int scaleBits;
    int scaledW, scaledH;
    unsigned int format;
    void* surface, *clipper;
    int screenX, screenY, clientX, clientY;
    void* hwnd;
    int isOverlay, isBackbuffer, overlayVisible;
    int swcursor, hideCount;
    void* rawSurface;
    int mode, clamp, ddrawAcquired, modeRefFlag;
    void* hbitmap; void* pvBits; int dibPitch; void* bmi; void* memDC; void* oldBitmap;
} BINKBUFFER;

typedef void* HBINK;
typedef void* HBINKBUFFER;

static void* (WINAPI *pBinkOpen)(const char*, unsigned int);
static void  (WINAPI *pBinkClose)(void*);
static int   (WINAPI *pBinkDoFrame)(void*);
static int   (WINAPI *pBinkNextFrame)(void*);
static int   (WINAPI *pBinkCopyToBuffer)(void*, void*, int, int, int, int, unsigned int);
static int   (WINAPI *pBinkGetError)(void);
static HBINKBUFFER (WINAPI *pBinkBufferOpen)(void*, int, int, int);
static int   (WINAPI *pBinkBufferLock)(void*);
static int   (WINAPI *pBinkBufferUnlock)(void*);
static int   (WINAPI *pBinkBufferClose)(void*);

static void* getproc(HMODULE dll, const char* name) {
    return (void*)GetProcAddress(dll, name);
}

static HWND g_hwnd = NULL;

int main(int argc, char** argv) {
    const char* dllPath;
    HMODULE dll;
    const char* bikPath;
    int frame;
    HBINK bink;
    HBINKBUFFER buf;
    BINKBUFFER* bb;
    int i;
    WNDCLASSA wc;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <file.bik> [frame]\n", argv[0]);
        return 1;
    }
    bikPath = argv[1];
    frame = (argc > 2) ? atoi(argv[2]) : 0;

    dllPath = getenv("BINK_ORIG_DLL");
    if ((!dllPath || !*dllPath) && argc > 2) dllPath = argv[2];
    if (!dllPath || !*dllPath) dllPath = "binkw32.dll";

    dll = LoadLibraryA(dllPath);
    if (!dll) {
        fprintf(stderr, "LoadLibrary failed: %s (err %lu)\n", dllPath, GetLastError());
        return 1;
    }

    pBinkOpen         = getproc(dll, "_BinkOpen@8");
    pBinkClose        = getproc(dll, "_BinkClose@4");
    pBinkDoFrame      = getproc(dll, "_BinkDoFrame@4");
    pBinkNextFrame    = getproc(dll, "_BinkNextFrame@4");
    pBinkCopyToBuffer = getproc(dll, "_BinkCopyToBuffer@28");
    pBinkGetError     = getproc(dll, "_BinkGetError@0");
    pBinkBufferOpen   = getproc(dll, "_BinkBufferOpen@16");
    pBinkBufferLock   = getproc(dll, "_BinkBufferLock@4");
    pBinkBufferUnlock = getproc(dll, "_BinkBufferUnlock@4");
    pBinkBufferClose  = getproc(dll, "_BinkBufferClose@4");

    if (!pBinkOpen || !pBinkBufferOpen) {
        fprintf(stderr, "missing exports in %s\n", dllPath);
        FreeLibrary(dll);
        return 1;
    }

    bink = pBinkOpen(bikPath, 0);
    if (!bink) {
        fprintf(stderr, "BinkOpen failed (err=%d)\n", pBinkGetError ? pBinkGetError() : -1);
        FreeLibrary(dll);
        return 1;
    }

    for (i = 0; i < frame; i++) {
        pBinkDoFrame(bink);
        pBinkNextFrame(bink);
    }

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "BinkBufCheck";
    RegisterClassA(&wc);
    g_hwnd = CreateWindowExA(0, "BinkBufCheck", "BinkBufCheck", WS_OVERLAPPEDWINDOW,
                          0, 0, 320, 240, NULL, NULL, wc.hInstance, NULL);

    buf = pBinkBufferOpen(g_hwnd, 320, 240, BINKBUFFERDIBSECTION);
    if (!buf) {
        fprintf(stderr, "BinkBufferOpen failed (err=%d)\n", pBinkGetError ? pBinkGetError() : -1);
        pBinkClose(bink);
        FreeLibrary(dll);
        return 1;
    }
    bb = (BINKBUFFER*)buf;
    if (bb) bb->hwnd = g_hwnd;

    printf("DLL: %s\n", dllPath);
    printf("BINKBUFFER before lock: width=%d height=%d winW=%d winH=%d scaleOpts=%u\n",
           bb->width, bb->height, bb->winWidth, bb->winHeight, bb->scaleOpts);

    if (!pBinkBufferLock(buf)) {
        fprintf(stderr, "BinkBufferLock failed\n");
        pBinkBufferClose(buf);
        pBinkClose(bink);
        FreeLibrary(dll);
        return 1;
    }

    pBinkDoFrame(bink);
    pBinkCopyToBuffer(bink, bb->lockPtr, bb->lockPitch, bb->height, 0, 0, bb->scaleOpts);

    printf("BINKBUFFER locked: lockPtr=%p lockPitch=%d borderX=%d borderY=%d\n",
           bb->lockPtr, bb->lockPitch, bb->borderX, bb->borderY);
    printf("  screenW=%d screenH=%d displayBits=%u format=%u surface=%p\n",
           bb->screenW, bb->screenH, bb->displayBits, bb->format, bb->surface);
    printf("  mode=%d clamp=%d hwnd=%p isOverlay=%d isBackbuffer=%d\n",
           bb->mode, bb->clamp, bb->hwnd, bb->isOverlay, bb->isBackbuffer);
    printf("  hbitmap=%p pvBits=%p dibPitch=%d memDC=%p oldBitmap=%p\n",
           bb->hbitmap, bb->pvBits, bb->dibPitch, bb->memDC, bb->oldBitmap);

    pBinkBufferUnlock(buf);
    pBinkBufferClose(buf);
    pBinkClose(bink);

    if (g_hwnd) DestroyWindow(g_hwnd);
    FreeLibrary(dll);
    return 0;
}
