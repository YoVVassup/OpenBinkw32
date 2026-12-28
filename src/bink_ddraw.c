// ============================================================================
// bink_ddraw.c — DirectDraw / BinkBuffer implementation
// ============================================================================

#include "binkw32.h"
#include "bink_log.h"
#include "bink_memory.h"
#include <windows.h>

extern const char* g_lastFunc;
extern int g_lastOrd;
#define LOG_ORD(n) do { g_lastFunc = #n; g_lastOrd = n; } while(0)

/* ============================================================================
 * BinkBufferDirectDraw phase — BINKBUFFER layout, DDRAW constants, globals.
 * Field offsets below match orig BinkBufferOpen (10006050) exactly.
 * ========================================================================== */

typedef struct BINKBUFFER {
    s32 width;              /* +0x00 */ s32 height;           /* +0x04 */
    s32 winWidth;           /* +0x08 */ s32 winHeight;        /* +0x0C */
    u32 scaleOpts;          /* +0x10 */
    u8* lockPtr;            /* +0x14 */ s32 lockPitch;        /* +0x18 */
    s32 borderX;            /* +0x1C */ s32 borderY;          /* +0x20 */
    s32 screenW;            /* +0x24 */ s32 screenH;          /* +0x28 */
    u32 displayBits;        /* +0x2C */
    s32 borderR;            /* +0x30 */ s32 borderB;          /* +0x34 */
    u32 scaleBits;          /* +0x38 */
    s32 scaledW;            /* +0x3C */ s32 scaledH;          /* +0x40 */
    u32 format;             /* +0x44 */
    void* surface;          /* +0x48 */
    void* clipper;          /* +0x4C */
    s32 screenX;            /* +0x50 */ s32 screenY;          /* +0x54 */
    s32 clientX;            /* +0x58 */ s32 clientY;          /* +0x5C */
    void* hwnd;             /* +0x60 */
    s32 isOverlay;          /* +0x64 */ s32 isBackbuffer;     /* +0x68 */
    s32 overlayVisible;     /* +0x6C */
    s32 swcursor;           /* +0x70 */ s32 hideCount;        /* +0x74 */
    void* rawSurface;       /* +0x78 */
    s32 mode;               /* +0x7C */
    s32 clamp;              /* +0x80 */
    s32 ddrawAcquired;      /* +0x84 */ s32 modeRefFlag;      /* +0x88 */
    void* hbitmap;          /* +0x8C */
    u8* pvBits;             /* +0x90 */ s32 dibPitch;         /* +0x94 */
    void* bmi;              /* +0x98 */
    void* memDC;            /* +0x9C */ void* oldBitmap;      /* +0xA0 */
} BINKBUFFER;   /* size 0xA4 */

#include <stddef.h>
_Static_assert(sizeof(BINKBUFFER) == 0xA4, "BINKBUFFER size != 0xA4");
_Static_assert(offsetof(BINKBUFFER, width) == 0x00, "width offset");
_Static_assert(offsetof(BINKBUFFER, height) == 0x04, "height offset");
_Static_assert(offsetof(BINKBUFFER, winWidth) == 0x08, "winWidth offset");
_Static_assert(offsetof(BINKBUFFER, winHeight) == 0x0C, "winHeight offset");
_Static_assert(offsetof(BINKBUFFER, scaleOpts) == 0x10, "scaleOpts offset");
_Static_assert(offsetof(BINKBUFFER, lockPtr) == 0x14, "lockPtr offset");
_Static_assert(offsetof(BINKBUFFER, lockPitch) == 0x18, "lockPitch offset");
_Static_assert(offsetof(BINKBUFFER, borderX) == 0x1C, "borderX offset");
_Static_assert(offsetof(BINKBUFFER, borderY) == 0x20, "borderY offset");
_Static_assert(offsetof(BINKBUFFER, screenW) == 0x24, "screenW offset");
_Static_assert(offsetof(BINKBUFFER, screenH) == 0x28, "screenH offset");
_Static_assert(offsetof(BINKBUFFER, displayBits) == 0x2C, "displayBits offset");
_Static_assert(offsetof(BINKBUFFER, borderR) == 0x30, "borderR offset");
_Static_assert(offsetof(BINKBUFFER, borderB) == 0x34, "borderB offset");
_Static_assert(offsetof(BINKBUFFER, scaleBits) == 0x38, "scaleBits offset");
_Static_assert(offsetof(BINKBUFFER, scaledW) == 0x3C, "scaledW offset");
_Static_assert(offsetof(BINKBUFFER, scaledH) == 0x40, "scaledH offset");
_Static_assert(offsetof(BINKBUFFER, format) == 0x44, "format offset");
_Static_assert(offsetof(BINKBUFFER, surface) == 0x48, "surface offset");
_Static_assert(offsetof(BINKBUFFER, clipper) == 0x4C, "clipper offset");
_Static_assert(offsetof(BINKBUFFER, screenX) == 0x50, "screenX offset");
_Static_assert(offsetof(BINKBUFFER, screenY) == 0x54, "screenY offset");
_Static_assert(offsetof(BINKBUFFER, clientX) == 0x58, "clientX offset");
_Static_assert(offsetof(BINKBUFFER, clientY) == 0x5C, "clientY offset");
_Static_assert(offsetof(BINKBUFFER, hwnd) == 0x60, "hwnd offset");
_Static_assert(offsetof(BINKBUFFER, isOverlay) == 0x64, "isOverlay offset");
_Static_assert(offsetof(BINKBUFFER, isBackbuffer) == 0x68, "isBackbuffer offset");
_Static_assert(offsetof(BINKBUFFER, overlayVisible) == 0x6C, "overlayVisible offset");
_Static_assert(offsetof(BINKBUFFER, swcursor) == 0x70, "swcursor offset");
_Static_assert(offsetof(BINKBUFFER, hideCount) == 0x74, "hideCount offset");
_Static_assert(offsetof(BINKBUFFER, rawSurface) == 0x78, "rawSurface offset");
_Static_assert(offsetof(BINKBUFFER, mode) == 0x7C, "mode offset");
_Static_assert(offsetof(BINKBUFFER, clamp) == 0x80, "clamp offset");
_Static_assert(offsetof(BINKBUFFER, ddrawAcquired) == 0x84, "ddrawAcquired offset");
_Static_assert(offsetof(BINKBUFFER, modeRefFlag) == 0x88, "modeRefFlag offset");
_Static_assert(offsetof(BINKBUFFER, hbitmap) == 0x8C, "hbitmap offset");
_Static_assert(offsetof(BINKBUFFER, pvBits) == 0x90, "pvBits offset");
_Static_assert(offsetof(BINKBUFFER, dibPitch) == 0x94, "dibPitch offset");
_Static_assert(offsetof(BINKBUFFER, bmi) == 0x98, "bmi offset");
_Static_assert(offsetof(BINKBUFFER, memDC) == 0x9C, "memDC offset");
_Static_assert(offsetof(BINKBUFFER, oldBitmap) == 0xA0, "oldBitmap offset");


/* DirectDraw vtable byte offsets (no ddraw.h — raw fn-ptr casts). */
#define DDVT_RELEASE            8
#define DDVT_CREATECLIPPER      0x10
#define DDVT_CREATESURFACE      0x18
#define DDVT_GETCAPS            0x2C
#define DDVT_SETCOOPLEVEL       0x50
#define DDVT_SETDISPLAYMODE     0x54
#define DDVT_BLT                0x14
#define DDVT_GETPIXELFORMAT     0x54
#define DDVT_LOCK               0x64
#define DDVT_RESTORE            0x6C
#define DDVT_SETCLIPPER         0x70
#define DDVT_UNLOCK             0x80
#define DDVT_UPDATEOVERLAY      0x84
#define DDVT_SETHWND            0x20

/* DDSURFACEDESC.dwFlags bits used by orig. */
#define DDSD_CAPS               0x1
#define DDSD_HEIGHT             0x2
#define DDSD_WIDTH              0x4
#define DDSD_PITCH              0x8
#define DDSD_BACKBUFFERCOUNT    0x20
#define DDSD_PIXELFORMAT        0x1000

/* ddsCaps.dwCaps bits. */
#define DDSCAPS_PRIMARYSURFACE  0x200
#define DDSCAPS_FLIP            0x10
#define DDSCAPS_BACKBUFFER      0x4
#define DDSCAPS_OVERLAY         0x80
#define DDSCAPS_OFFSCREENPLAIN  0x40
#define DDSCAPS_SYSTEMMEMORY    0x800
#define DDSCAPS_VIDEOMEMORY     0x4000

/* DirectDraw cooperative-level flags. */
#define DDSCL_FULLSCREEN        0x1
#define DDSCL_ALLOWREBOOT       0x2
#define DDSCL_NORMAL            0x8
#define DDSCL_EXCLUSIVE         0x10
#define DDSCL_ALLOWMODEX        0x40
#define DDSCL_FPUSETUP          0x1000

/* Blt flags / DDOVER bits. */
#define DDBLT_COLORFILL         0x400
#define DDBLT_WAIT              0x1000000
#define DDOVER_SHOW             0x800
#define DDOVER_HIDE             0x200
#define DDOVER_KEYDEST          0x400
#define DDOVER_KEYSRC           0x80
#define DDLOCK_WAIT             1
#define DDERR_SURFACELOST       0x887601C2

/* BinkBufferOpen flags (low 5 bits = mode, bit23 = exclusive, high byte = reqCaps). */
#define BINKBUFFER_MODEMASK     0x1F
#define BINKBUFFER_EXCL         0x800000
#define BINKBUFFER_REQMASK      0xFF000000

/* BINKBUFFER mode indices (1-based from flags, matched by the 68A8 JT). */
#define BINKMODE_PRIMARY        1
#define BINKMODE_DIB            2
#define BINKMODE_OVERLAY_YV12   3
#define BINKMODE_OVERLAY_YUY2   4
#define BINKMODE_OVERLAY_UYVY   5
#define BINKMODE_OFFSCREEN_YV12 6
#define BINKMODE_OFFSCREEN_YUY2 7
#define BINKMODE_OFFSCREEN_UYVY 8
#define BINKMODE_OFFSCREEN_RGB  9
#define BINKMODE_OFFSCREEN_SYS  10

/* Global state — addresses mirror orig .data/.bss layout. */
static s32 g_ddRefCount;            /* [10041634] ddraw refcount */
static void* g_ddraw;               /* [10041638] IDirectDraw7 */
static void* g_primary;             /* [1004163C] IDirectDrawSurface7 */
static s32 g_resX;                  /* [10041640] BinkBufferSetResolution x */
static s32 g_resY;                  /* [10041644] y */
static s32 g_resBpp;                /* [10041648] bpp */
static s32 g_bytespp;               /* [1004164C] primary bytes-per-pixel */
static u32 g_displayBits;           /* [10041650] bits per pixel (primary) */
static void* g_directDrawCreate;    /* [10041654] DirectDrawCreate proc */
static u32 g_ddrawModule;           /* [10041658] HMODULE (>=0x20 = valid, 1 = fail) */
static u32 g_overlayMask;           /* [1004165C] supported overlay modes bitmask */
static u32 g_offscreenMask;         /* [10041660] supported offscreen modes bitmask */
static s32 g_cdsFlag;               /* [10041664] ChangeDisplaySettings succeeded */
static s32 g_modeRefCount;          /* [10041668] ApplySavedMode refcount */
static s32 g_cursorCacheResult;     /* [10041420] isSoftwareCursor cache */
static void* g_cursorCacheHbr;      /* [1004166C] */
static void* g_cursorCacheSurface;  /* [10041670] */
static s32 g_cursorCacheBits;       /* [10041674] */
static s32 g_cxCursor;              /* [10041678] SM_CXCURSOR */
static s32 g_cyCursor;              /* [10041630] SM_CYCURSOR */
static s32 g_screenW;               /* [10041528] SM_CXSCREEN */
static s32 g_screenH;               /* [10041524] SM_CYSCREEN */
static u32 g_keyColor;              /* [1004152C] 8bpp key = 0xFD, else packed */
static char g_descBuffer[64];       /* [10041424] GetDescription return */
static char g_errorBuffer[256];     /* [10041530] GetError returns this */

/* String constants (orig rdata). */
static const char kMouseClassA[]     = "MouseTypeWind";           /* 10037AA8 */
static const char kMouseClassB[]     = "MouseTypeWind";           /* 10037AA4 */
static const char kNoDirectDraw[]    = "DirectDraw is not available"; /* 10037AB8 */
static const char kNoDIBSection[]    = "Unable to create DIBSection."; /* 10037AD4 */
static const char kNoBlitStyle[]     = "No capable blitting style available."; /* 10037AF4 */
static const char k256Color[]        = "256 color mode not supported."; /* 10037B1C */
static const char kModeNotSupported[] = "Video mode not supported."; /* 10037B3C */
static const char kDDrawCreate[]     = "DirectDrawCreate";        /* 10037B58 */
static const char kDDrawDll[]        = "DDRAW.DLL";               /* 10037B6C */
static const char kDescDIB[]         = "DIB Section";             /* 10037B78 */
static const char kDescPrimary[]     = "DirectDraw primary surface"; /* 10037B84 */
static const char kDescSysRGB[]      = "DirectDraw RGB off-screen system surface"; /* 10037BA0 */
static const char kDescVideoRGB[]    = "DirectDraw RGB off-screen video surface"; /* 10037BCC */
static const char kDescOffUYVY[]     = "DirectDraw UYVY off-screen surface"; /* 10037BF4 */
static const char kDescOffYUY2[]     = "DirectDraw YUY2 off-screen surface"; /* 10037C18 */
static const char kDescOffYV12[]     = "DirectDraw YV12 off-screen surface"; /* 10037C3C */
static const char kDescOvlUYVY[]     = "DirectDraw UYVY overlay"; /* 10037C60 */
static const char kDescOvlYUY2[]     = "DirectDraw YUY2 overlay"; /* 10037C78 */
static const char kDescOvlYV12[]     = "DirectDraw YV12 overlay"; /* 10037C90 */
static const char kOutOfMemory[]     = "Out of memory.";         /* 10037CA8 */

/* Minimal IAT thunks — the DLL imports these; we call them via the loader
 * relocations already present in our own binkw32.dll build. These macros
 * keep the call sites short and self-documenting. */
typedef HRESULT (__stdcall *PFN_DirectDrawCreate)(GUID*, void**, void*);
typedef HMODULE (WINAPI *PFN_LoadLibraryA)(const char*);
typedef FARPROC (WINAPI *PFN_GetProcAddress)(HMODULE, const char*);
typedef BOOL    (WINAPI *PFN_FreeLibrary)(HMODULE);
typedef UINT    (WINAPI *PFN_SetErrorMode)(UINT);
typedef int     (WINAPI *PFN_GetSystemMetrics)(int);
typedef HDC     (WINAPI *PFN_GetDC)(HWND);
typedef int     (WINAPI *PFN_ReleaseDC)(HWND, HDC);
typedef COLORREF (WINAPI *PFN_GetPixel)(HDC, int, int);
typedef COLORREF (WINAPI *PFN_SetPixel)(HDC, int, int, COLORREF);
typedef BOOL    (WINAPI *PFN_SetStretchBltMode)(HDC, int);
typedef HBRUSH  (WINAPI *PFN_GetClassLongA)(HWND, int);
typedef LRESULT (WINAPI *PFN_DefWindowProcA)(HWND, UINT, WPARAM, LPARAM);
typedef HICON   (WINAPI *PFN_SetCursor)(HICON);
typedef BOOL    (WINAPI *PFN_GetCursorPos)(LPPOINT);
typedef BOOL    (WINAPI *PFN_ScreenToClient)(HWND, LPPOINT);
typedef BOOL    (WINAPI *PFN_ClientToScreen)(HWND, LPPOINT);
typedef BOOL    (WINAPI *PFN_GetClientRect)(HWND, LPRECT);
typedef BOOL    (WINAPI *PFN_GetWindowRect)(HWND, LPRECT);
typedef BOOL    (WINAPI *PFN_PeekMessageA)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL    (WINAPI *PFN_DestroyWindow)(HWND);
typedef BOOL    (WINAPI *PFN_UnregisterClassA)(const char*, HINSTANCE);
typedef ATOM    (WINAPI *PFN_RegisterClassA)(const WNDCLASSA*);
typedef BOOL    (WINAPI *PFN_IsWindowVisible)(HWND);
typedef int     (WINAPI *PFN_ShowCursor)(BOOL);
typedef int     (WINAPI *PFN_GetDeviceCaps)(HDC, int);
typedef HDC     (WINAPI *PFN_CreateCompatibleDC)(HDC);
typedef BOOL    (WINAPI *PFN_DeleteDC)(HDC);
typedef HBITMAP (WINAPI *PFN_CreateDIBSection)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD);
typedef HGDIOBJ (WINAPI *PFN_SelectObject)(HDC, HGDIOBJ);
typedef BOOL    (WINAPI *PFN_DeleteObject)(HGDIOBJ);
typedef int     (WINAPI *PFN_GetDIBits)(HDC, HBITMAP, UINT, UINT, void*, BITMAPINFO*, UINT);
typedef BOOL    (WINAPI *PFN_StretchBlt)(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
typedef HBITMAP (WINAPI *PFN_CreateCompatibleBitmap)(HDC, int, int);
typedef LONG    (WINAPI *PFN_ChangeDisplaySettingsA)(DEVMODEA*, DWORD);
typedef HWND    (WINAPI *PFN_GetActiveWindow)(void);
typedef DWORD   (WINAPI *PFN_GetWindowThreadProcessId)(HWND, LPDWORD);
typedef LONG    (WINAPI *PFN_GetWindowLongA)(HWND, int);
typedef HWND    (WINAPI *PFN_GetWindow)(HWND, UINT);
typedef HWND    (WINAPI *PFN_GetTopWindow)(HWND);

/* Forward decls for internal helpers. */
static void dd_update_caps(void);
static u32  dd_bit_selector(u32 a, u32 b);
static LRESULT __stdcall dd_wnd_proc(HWND, UINT, WPARAM, LPARAM);
static BINK_NOINLINE s32  dd_is_software_cursor(void* surface, void* hbrBackground);
static s32  dd_check_cursor(void* hwnd, s32 x, s32 y, s32 w, s32 h);
static s32  dd_restore_cursor(s32 count);
static void dd_set_resolution(s32 w, s32 h, s32 bpp);
static BINK_NOINLINE void dd_check_winpos(void* buff, s32* x, s32* y);
static BINK_NOINLINE s32  dd_set_offset(void* buff, s32 x, s32 y);
static BINK_NOINLINE void dd_update_overlay(void* buff, s32 mode);
static BINK_NOINLINE s32  dd_init_ddraw(void* hwnd, s32 excl);
static BINK_NOINLINE void dd_load_ddraw(void);
static void dd_release_ddraw(void);
static BINK_NOINLINE s32  dd_apply_saved_mode(void* hwnd, s32 excl);
static void dd_release_mode_ref(void);
static BINK_NOINLINE void* dd_create_overlay(u32 fourCC, s32 w, s32 h, s32 fillMode);
static BINK_NOINLINE void dd_fill_buffer(void* ptr, s32 mode, s32 pitch, s32 w, s32 h);
static BINK_NOINLINE void* dd_create_offscreen(u32 fourCC, s32 w, s32 h, s32 fillMode);
static BINK_NOINLINE s32  dd_build_rgb_masks(void* hdc, void* masksOut);
static s32 dd_surface_type(void* surface);

s32 __stdcall BinkDDSurfaceType(void* param) {
    s32 r;
    LOG_ORD(19);
    r = dd_surface_type(param);
    BINK_LOG("DDSurfaceType surf=%p -> %d\n", param, (int)r);
    BINK_FFLUSH();
    return r;
}

static s32 dd_surface_type(void* surface) {
    unsigned char ddpf[32];
    unsigned long bits, rmask, gmask, bmask, amask, fourcc;
    void** vtbl;
    HRESULT (__stdcall *pGetPixelFormat)(void*, void*);
    if (!surface) return -1;
    memset(ddpf, 0, sizeof(ddpf));
    *(unsigned long*)ddpf = sizeof(ddpf);
    vtbl = *(void***)surface;
    if (!vtbl || !vtbl[21]) return -1;   /* GetPixelFormat = vtbl[21]; orig would crash */
    pGetPixelFormat = (HRESULT (__stdcall*)(void*, void*))vtbl[21];
    pGetPixelFormat(surface, ddpf);
    fourcc = *(unsigned long*)(ddpf + 8);
    bits   = *(unsigned long*)(ddpf + 12);
    rmask  = *(unsigned long*)(ddpf + 16);
    gmask  = *(unsigned long*)(ddpf + 20);
    bmask  = *(unsigned long*)(ddpf + 24);
    amask  = *(unsigned long*)(ddpf + 28);
    if (fourcc == BINKFOURCC_UYVY) return BINKSURFACEUYVY;
    if (fourcc == BINKFOURCC_YV12) return BINKSURFACEYV12;
    if (fourcc == BINKFOURCC_YUY2) return BINKSURFACEYUY2;
    if (bits == 8)  return BINKSURFACEP8;
    if (bits == 24) return (rmask == 0xFF0000) ? BINKSURFACE24 : BINKSURFACE24R;
    if (bits == 32) {
        if (amask == 0) return (rmask == 0xFF0000) ? BINKSURFACE32 : BINKSURFACE32R;
        return (rmask == 0xFF0000) ? BINKSURFACE32A : BINKSURFACE32RA;
    }
    if (bits == 16) {
        if (rmask == 0xF800 && gmask == 0x7E0 && bmask == 0x1F) return BINKSURFACE565;
        if (amask == 0x8000 && rmask == 0x7C00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE5551;
        if (rmask == 0x7C00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE555;
        if (rmask == 0xFC00 && gmask == 0x3E0 && bmask == 0x1F) return BINKSURFACE655;
        if (rmask == 0xFC00 && gmask == 0x3F0 && bmask == 0xF)  return BINKSURFACE664;
        if (amask == 0xF000 && rmask == 0xF00 && gmask == 0xF0 && bmask == 0xF) return BINKSURFACE4444;
    }
    return -1;
}

s32 __stdcall BinkDX8SurfaceType(void* param) { (void)param; return 0; }
s32 __stdcall BinkDX9SurfaceType(void* param) { (void)param; return 0; }

/* ============================================================================
 * Internal DDRAW helpers — addresses/offsets mirror orig 1.0q exactly.
 * ========================================================================== */

/* 10006AC0 — load DDRAW.DLL + DirectDrawCreate. */
static BINK_NOINLINE void dd_load_ddraw(void) {
    UINT prevMode = SetErrorMode(SEM_FAILCRITICALERRORS);
    HMODULE hmod = LoadLibraryA(kDDrawDll);
    SetErrorMode(prevMode);
    g_ddrawModule = (u32)hmod;
    if ((u32)hmod >= 0x20) {
        g_directDrawCreate = (void*)GetProcAddress(hmod, kDDrawCreate);
        if (g_directDrawCreate) return;
        FreeLibrary(hmod);
    }
    g_ddrawModule = 1;   /* mark failure */
}

/* 10006B20 — release shared IDirectDraw + primary when last holder leaves. */
static void dd_release_ddraw(void) {
    g_ddRefCount--;
    if (g_ddRefCount != 0) return;
    if (g_primary) {
        ((void (__stdcall*)(void*))(*(void***)g_primary)[2])(g_primary); g_primary = NULL;
    }
    if (g_ddraw)   { ((void (__stdcall*)(void*))(*(void***)g_ddraw)[2])(g_ddraw);     g_ddraw = NULL; }
}

/* 100056E0 — query DDCAPS + primary pixel format into globals. */
static void dd_update_caps(void) {
    unsigned char caps[0x13C];
    unsigned char ddpf[32];
    void** vtbl;
    HDC hdc;
    u32 capsFlags;
    u32 bits;
    memset(caps, 0, sizeof(caps));
    *(u32*)caps = 0x13C;
    vtbl = *(void***)g_ddraw;
    ((void (__stdcall*)(void*, void*, void*))vtbl[11])(g_ddraw, caps, NULL);
    capsFlags = *(u32*)(caps + 0x10);
    if (capsFlags & 0x00800000) g_overlayMask |= 0xC0000000;
    if (capsFlags & 0x01000000) g_overlayMask |= 0x80000000;
    if (capsFlags & 0x00080000) g_overlayMask |= 0x30000000;
    if (capsFlags & 0x00100000) g_overlayMask |= 0x20000000;
    if (capsFlags & 0x02000000) g_overlayMask |= 0x0C000000;
    if (capsFlags & 0x04000000) g_overlayMask |= 0x08000000;
    if (capsFlags & 0x00200000) g_overlayMask |= 0x03000000;
    if (capsFlags & 0x00400000) g_overlayMask |= 0x02000000;
    if (capsFlags & 0x00004000) g_offscreenMask |= 0xC0000000;
    if (capsFlags & 0x00008000) g_offscreenMask |= 0x80000000;
    if (capsFlags & 0x00000400) g_offscreenMask |= 0x30000000;
    if (capsFlags & 0x00000800) g_offscreenMask |= 0x20000000;
    if (capsFlags & 0x00010000) g_offscreenMask |= 0x0C000000;
    if (capsFlags & 0x00020000) g_offscreenMask |= 0x08000000;
    if (capsFlags & 0x00001000) g_offscreenMask |= 0x03000000;
    if (capsFlags & 0x00002000) g_offscreenMask |= 0x02000000;
    memset(ddpf, 0, sizeof(ddpf));
    *(u32*)ddpf = sizeof(ddpf);
    vtbl = *(void***)g_primary;
    ((void (__stdcall*)(void*, void*))vtbl[21])(g_primary, ddpf);
    bits = *(u32*)(ddpf + 12);
    g_bytespp = (s32)(bits >> 3);
    g_screenW = GetSystemMetrics(SM_CXSCREEN);
    g_screenH = GetSystemMetrics(SM_CYSCREEN);
    hdc = GetDC(NULL);
    g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
    ReleaseDC(NULL, hdc);
    if (g_displayBits == 8) {
        g_keyColor = 0xFD;
    } else {
        u32 bMask = *(u32*)(ddpf + 0x18);   /* dwBBitMask */
        u32 rMask = *(u32*)(ddpf + 0x10);   /* dwRBitMask */
        g_keyColor = dd_bit_selector(1, bMask) + dd_bit_selector(1, rMask);
    }
}

/* 100058D0 — pack a's bits into positions of b's set bits: for the k-th
 * set bit of b (ascending), the result bit there becomes a's bit k.
 * dd_bit_selector(1, m) therefore yields m's lowest set bit. */
static u32 dd_bit_selector(u32 a, u32 b) {
    u32 result = 0;
    u32 src = 1;
    u32 dst = 1;
    s32 i = 32;
    while (i--) {
        if (b & src) {
            if (a & dst) result |= src;
            dst <<= 1;
        }
        src <<= 1;
    }
    return result;
}

/* 10005900 — WndProc for "MouseTypeWind" (unused scratch window). */
static LRESULT __stdcall dd_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    (void)hwnd; (void)wp; (void)lp;
    if (msg == WM_DESTROY) return 0;           /* eax=0 path */
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_SETCURSOR) return 1;         /* eax=1 path */
    return DefWindowProcA(hwnd, msg, (WPARAM)(wp & 0xFFFF), lp);
}

/* 10005980 — probe whether a GDI software cursor is being used. */
static BINK_NOINLINE s32 dd_is_software_cursor(void* surface, void* hbrBackground) {
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    void* lpSurface;
    s32 lPitch, bitCount;
    POINT pt1, pt2;                 /* raw cursor pos / screen-space copy */
    HWND hwnd;
    HDC hdc;
    COLORREF pixA, pixB;
    s32 hideCount, i, result;
    HINSTANCE hInst;
    HCURSOR oldCursor;
    WNDCLASSA wc;
    MSG msg;

    if (!surface) return 0;   /* documented deviation: orig crashes */
    if (GetSystemMetrics(SM_CMOUSEBUTTONS) == 0) return 0;

    memset(desc, 0, sizeof(desc));
    *(u32*)desc = sizeof(desc);
    *(u32*)(desc + 4) = DDSD_CAPS;
    *(u32*)(desc + 0x68) = DDSCAPS_OVERLAY;
    vtbl = *(void***)surface;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    while (hr == (HRESULT)DDERR_SURFACELOST) {
        hr = ((HRESULT (__stdcall*)(void*))vtbl[27])(surface);   /* Restore */
        if (hr < 0) return 0;
        hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    }
    if (hr < 0) return 0;
    lpSurface = *(void**)(desc + 0x24);
    bitCount  = *(s32*)(desc + 0x54);
    ((void (__stdcall*)(void*, void*))vtbl[32])(surface, lpSurface);   /* Unlock */

    if (g_cursorCacheHbr == hbrBackground &&
        g_cursorCacheSurface == lpSurface &&
        g_cursorCacheBits == bitCount)
        return g_cursorCacheResult;

    hInst = GetModuleHandleA(NULL);
    memset(&wc, 0, sizeof(wc));
    wc.style = CS_PARENTDC;                 /* 0x200 */
    wc.lpfnWndProc = dd_wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = (HCURSOR)hbrBackground;    /* orig: class cursor = brush handle */
    wc.hbrBackground = NULL;                /* orig leaves bg NULL */
    wc.lpszClassName = kMouseClassA;
    RegisterClassA(&wc);
    pt1.x = 0;
    pt1.y = 0;
    GetCursorPos(&pt1);
    hwnd = CreateWindowExA(8, kMouseClassA, kMouseClassB, 0x90000000,
                           pt1.x - 16, pt1.y - 16, 32, 32,
                           NULL, NULL, hInst, NULL);
    PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE);
    pt2 = pt1;
    ScreenToClient(hwnd, &pt2);
    { Sleep(10); }

    hideCount = 0;
    do { hideCount++; } while (ShowCursor(FALSE) >= 0);
    hdc = GetDC(hwnd);
    pixA = GetPixel(hdc, pt2.x, pt2.y);
    ReleaseDC(hwnd, hdc);
    oldCursor = SetCursor((HCURSOR)hbrBackground);
    do { hideCount--; } while (ShowCursor(TRUE) < 0);
    SetCursor((HCURSOR)hbrBackground);

    /* re-lock (desc retained from first Lock) and poke a marker byte */
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surface, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) return 0;
    lpSurface = *(void**)(desc + 0x24);
    lPitch    = *(s32*)(desc + 0x10);
    bitCount  = *(s32*)(desc + 0x54);
    {
        u8* p = (u8*)lpSurface + (s32)pt1.y * lPitch + (s32)pt1.x * (bitCount / 8);
        *p = (u8)(pixA == 0 ? 0xFF : 0);       /* marker byte */
    }
    ((void (__stdcall*)(void*, void*))vtbl[32])(surface, lpSurface);   /* Unlock */

    do { hideCount++; } while (ShowCursor(FALSE) >= 0);
    hdc = GetDC(hwnd);
    pixB = GetPixel(hdc, pt2.x, pt2.y);
    if (pixA != pixB) {
        SetPixel(hdc, pt2.x, pt2.y, pixA);
        result = 0;
    } else {
        result = 1;
    }
    ReleaseDC(hwnd, hdc);

    DestroyWindow(hwnd);
    UnregisterClassA(kMouseClassA, hInst);

    /* restore ShowCursor balance */
    if (hideCount > 0) {
        while (hideCount > 0) { ShowCursor(TRUE); hideCount--; }
    } else if (hideCount < 0) {
        s32 n;
        hideCount++;
        n = 1 - hideCount;
        for (i = 0; i < n; i++) ShowCursor(FALSE);
    }
    SetCursor(oldCursor);

    g_cursorCacheBits     = bitCount;
    g_cursorCacheHbr      = hbrBackground;
    g_cursorCacheSurface  = lpSurface;
    g_cursorCacheResult   = result;
    return result;
}

/* 10005CB0 — check whether the cursor overlaps the given client-area rect.
 * Returns the ShowCursor hide-count (>=0 = cursor is over the rect). */
static s32 dd_check_cursor(void* hwnd, s32 x, s32 y, s32 w, s32 h) {
    POINT pt;
    s32 hideCount = 0;
    if (g_cxCursor == 0) {
        g_cxCursor = GetSystemMetrics(SM_CXCURSOR);
        g_cyCursor = GetSystemMetrics(SM_CYCURSOR);
    }
    pt.x = x;
    pt.y = y;
    if (hwnd) ClientToScreen(hwnd, &pt);
    {
        POINT cur;
        GetCursorPos(&cur);
        if (g_cxCursor + cur.x > pt.x && cur.x < pt.x + w &&
            g_cyCursor + cur.y > pt.y && cur.y < pt.y + h) {
            do { hideCount++; } while (ShowCursor(FALSE) >= 0);
        }
    }
    return hideCount;
}

/* 10005D60 — restore ShowCursor balance. count==0 → return -1 (eax=count-1);
 * else run ShowCursor(TRUE) count times and return the last result. */
static s32 dd_restore_cursor(s32 count) {
    s32 i, last;
    if (count == 0) return -1;
    last = 0;
    for (i = 0; i < count; i++) last = ShowCursor(TRUE);
    return last;
}

/* 10005D90 — store resolution globals. */
static void dd_set_resolution(s32 w, s32 h, s32 bpp) {
    g_resX = w; g_resY = h; g_resBpp = bpp;
}

/* 10005DB0 — clamp window position to screen / byte-align per bytespp. */
static BINK_NOINLINE void dd_check_winpos(void* buff, s32* x, s32* y) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    if (!b) return;
    if (x) {
        s32 border = b->borderX;
        s32 pos = *x + border;
        if (b->clamp) {
            s32 w = b->width;
            if (pos + w > g_screenW) pos = g_screenW - w;
            if (pos < 0) pos = 0;
        }
        if (g_bytespp == 4) pos = (pos + 1) & ~1;
        else if (g_bytespp == 3) pos = (pos + 7) & ~7;
        else pos = (pos + 3) & ~3;
        *x = pos - border;
    }
    if (y) {
        s32 border = b->borderY;
        s32 pos = *y + border;
        if (b->clamp) {
            s32 h = b->height;
            if (pos + h > g_screenH) pos = g_screenH - h;
            if (pos < 0) pos = 0;
        }
        *y = pos - border;
    }
}

/* 10005E60 — set screen offset; kicks UpdateOverlay for overlays. */
static BINK_NOINLINE s32 dd_set_offset(void* buff, s32 x, s32 y) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    POINT pt;
    if (!b) return 0;
    pt.x = 0;
    pt.y = 0;
    ClientToScreen((HWND)b->hwnd, &pt);
    b->screenX = pt.x + x;
    b->clientX = x;
    b->screenY = pt.y + y;
    b->clientY = y;
    b->scaleOpts |= 0x80000000;
    dd_update_overlay(b, 0);
    return 1;
}

/* 10005EE0 — show/hide/position an overlay via IDirectDrawSurface7::UpdateOverlay. */
static BINK_NOINLINE void dd_update_overlay(void* buff, s32 mode) {
    BINKBUFFER* b = (BINKBUFFER*)buff;
    void** vtbl;
    u32 flags;
    s32 srcLeft, srcTop, srcRight, srcBottom;
    s32 dstLeft, dstTop, dstRight, dstBottom;
    s32 rRight, rBottom;             /* scaled right/bottom totals */
    RECT srcRect, dstRect;
    unsigned char fx[0x38];
    if (!b || !b->isOverlay || !b->surface) return;

    /* source rect (visible part of the video inside the dest rect) */
    srcLeft  = b->screenX < 0 ? -b->screenX : 0;
    srcTop   = b->screenY < 0 ? -b->screenY : 0;
    rRight   = b->scaledW + b->screenX;
    rBottom  = b->scaledH + b->screenY;
    srcRight = b->width;
    if (rRight > g_screenW)  srcRight += g_screenW - rRight;
    srcBottom = b->height;
    if (rBottom > g_screenH) srcBottom += g_screenH - rBottom;

    /* dest rect on screen */
    dstLeft   = b->screenX > 0 ? b->screenX : 0;
    dstTop    = b->screenY > 0 ? b->screenY : 0;
    dstRight  = rRight  < g_screenW  ? rRight  : g_screenW;
    dstBottom = rBottom < g_screenH  ? rBottom : g_screenH;

    if (!IsWindowVisible((HWND)b->hwnd)) goto hide;
    if (srcRight < srcLeft || srcBottom < srcTop) goto hide;
    if (dstRight < dstLeft || dstBottom < dstTop) goto hide;

    if (mode == 1) b->overlayVisible = 0;
    else if (mode == 2) b->overlayVisible = 1;

    flags = 0x200 | 0x800;                       /* DDOVER_HIDE | DDOVER_SHOW */
    if (b->overlayVisible) flags |= 0x3E00;
    memset(fx, 0, sizeof(fx));
    *(u32*)fx = 0x38;                            /* dwSize */
    *(u32*)(fx + 0x20) = g_keyColor;
    *(u32*)(fx + 0x24) = g_keyColor;

    srcRect.left = srcLeft;  srcRect.top = srcTop;
    srcRect.right = srcRight; srcRect.bottom = srcBottom;
    dstRect.left = dstLeft;  dstRect.top = dstTop;
    dstRect.right = dstRight; dstRect.bottom = dstBottom;

    vtbl = *(void***)b->surface;
    ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
        b->surface, &srcRect, g_primary, &dstRect, flags, fx);
    return;

hide:
    vtbl = *(void***)b->surface;
    ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
        b->surface, NULL, g_primary, NULL, 0x200, NULL);
}

/* 10006D80 — release the mode reference (restore display mode when last).
   NOINLINE: /O2 inlines it into BinkBufferClose, which leaves its own body
   dark in the coverage audit (the call line runs, these lines never do). */
static BINK_NOINLINE void dd_release_mode_ref(void) {
    g_modeRefCount--;
    if (g_modeRefCount != 0) return;
    if (g_cdsFlag) {
        g_cdsFlag = 0;
        ChangeDisplaySettingsA(NULL, CDS_FULLSCREEN);
    }
}

/* 10006DB0 — create an overlay surface with the given fourCC. */
static BINK_NOINLINE void* dd_create_overlay(u32 fourCC, s32 w, s32 h, s32 fillMode) {
    unsigned char desc[0x6C];
    void* surf = NULL;
    void** vtbl;
    HRESULT hr;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = 0x1007;                 /* DDSD_CAPS|HEIGHT|WIDTH|PIXELFORMAT */
    *(u32*)(desc + 8)  = (u32)h;                /* dwHeight */
    *(u32*)(desc + 12) = (u32)w;                /* dwWidth */
    *(u32*)(desc + 0x48) = 0x20;                /* ddpf.dwSize */
    *(u32*)(desc + 0x4C) = 4;                   /* ddpf.dwFlags = DDPF_FOURCC */
    *(u32*)(desc + 0x50) = fourCC;              /* ddpf.dwFourCC */
    *(u32*)(desc + 0x68) = DDSCAPS_VIDEOMEMORY | DDSCAPS_OVERLAY;
    vtbl = *(void***)g_ddraw;  // NOLINT(clang-analyzer-core.NullDereference) -- g_ddraw vtable is a COM invariant
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, (void*)&surf, NULL);
    if (hr < 0) return NULL;
    /* Lock to validate, fill via 6EA0, Unlock */
    vtbl = *(void***)surf;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surf, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) {
        ((void (__stdcall*)(void*))vtbl[2])(surf);
        return NULL;
    }
    {
        void* lpSurface = *(void**)(desc + 0x24);
        s32 pitch = *(s32*)(desc + 0x10);
        dd_fill_buffer(lpSurface, fillMode, pitch, w, h);
        ((void (__stdcall*)(void*, void*))vtbl[32])(surf, lpSurface);
    }
    return surf;
}

/* 10006EA0 — fill a locked buffer. mode (low 4 bits) selects the fill pattern. */
static BINK_NOINLINE void dd_fill_buffer(void* ptr, s32 mode, s32 pitch, s32 w, s32 h) {
    static const u8 modeTable[16] = {0,1,5,1,5,5,5,5,5,1,1,1,1,2,3,4};
    u8 kind;
    u8* p = (u8*)ptr;
    s32 row, i;
    kind = modeTable[(u32)mode & 0xF];
    switch (kind) {
    case 0: /* zero rows (w * bytespp) */
    case 1: /* zero rows (dup) */
        for (row = 0; row < h; row++) {
            memset(p, 0, (size_t)w * (size_t)g_bytespp);
            p += pitch;
        }
        break;
    case 2: /* 16bpp words 0x8000 */
        for (row = 0; row < h; row++) {
            u16* wp = (u16*)p;
            for (i = 0; i < w; i++) wp[i] = 0x8000;
            p += pitch;
        }
        break;
    case 3: /* 16bpp words 0x0080 */
        for (row = 0; row < h; row++) {
            u16* wp = (u16*)p;
            for (i = 0; i < w; i++) wp[i] = 0x0080;
            p += pitch;
        }
        break;
    case 4: /* YV12: luma rows of 0x10, then two half-size 0x80 chroma planes */
        for (row = 0; row < h; row++) {
            memset(p, 0x10, (size_t)w);
            p += pitch;
        }
        w >>= 1;
        h >>= 1;
        pitch >>= 1;
        for (row = 0; row < h; row++) {
            memset(p, 0x80, (size_t)w);
            p += pitch;
        }
        for (row = 0; row < h; row++) {
            memset(p, 0x80, (size_t)w);
            p += pitch;
        }
        break;
    case 5: /* no-op */
    default:
        break;
    }
}

/* 10007090 — create an off-screen surface. fourCC: 0=video RGB, 1=system RGB,
 * >0x10=fourCC code; fillMode selects the 6EA0 fill pattern. */
static BINK_NOINLINE void* dd_create_offscreen(u32 fourCC, s32 w, s32 h, s32 fillMode) {
    unsigned char desc[0x6C];
    void* surf = NULL;
    void** vtbl;
    HRESULT hr;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;   /* 7 */
    *(u32*)(desc + 8)  = (u32)h;
    *(u32*)(desc + 12) = (u32)w;
    if (fourCC == 1)
        *(u32*)(desc + 0x68) = DDSCAPS_SYSTEMMEMORY | DDSCAPS_OFFSCREENPLAIN;   /* 0x840 */
    else
        *(u32*)(desc + 0x68) = DDSCAPS_VIDEOMEMORY | DDSCAPS_OFFSCREENPLAIN;    /* 0x4040 */
    if (fourCC > 0x10) {
        *(u32*)(desc + 4) = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
        *(u32*)(desc + 0x48) = 0x20;            /* ddpf.dwSize */
        *(u32*)(desc + 0x4C) = 4;               /* ddpf.dwFlags = DDPF_FOURCC */
        *(u32*)(desc + 0x50) = fourCC;          /* ddpf.dwFourCC */
    }
    vtbl = *(void***)g_ddraw;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, (void*)&surf, NULL);
    if (hr < 0) return NULL;
    vtbl = *(void***)surf;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(surf, NULL, desc, DDLOCK_WAIT, NULL);
    if (hr < 0) {
        ((void (__stdcall*)(void*))vtbl[2])(surf);
        return NULL;
    }
    {
        void* lpSurface = *(void**)(desc + 0x24);
        s32 pitch = *(s32*)(desc + 0x10);
        dd_fill_buffer(lpSurface, fillMode, pitch, w, h);
        ((void (__stdcall*)(void*, void*))vtbl[32])(surf, lpSurface);
    }
    return surf;
}

/* 10007190 — build RGB masks from the current display; returns fill-mode
 * class: 1/3 for >16bpp (3=24bpp), 10=565, 9=555 (incl. probe failure). */
static BINK_NOINLINE s32 dd_build_rgb_masks(void* hdcArg, void* masksOut) {
    HDC hdc = (HDC)hdcArg;
    u32* m = (u32*)masksOut;
    if (g_bytespp > 2) {
        m[0] = 0x00FF0000;
        m[1] = 0x0000FF00;
        m[2] = 0x000000FF;
        return (g_bytespp == 3) ? 1 : 3;
    }
    /* 16bpp path: probe via GetDIBits to find 565 vs 555 */
    {
        HBITMAP hbmp;
        BITMAPINFO bi;
        s32 ok;
        hbmp = CreateCompatibleBitmap(hdc, 1, 1);
        if (!hbmp) {
            m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F;
            return 9;
        }
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        GetDIBits(hdc, hbmp, 0, 1, NULL, &bi, DIB_RGB_COLORS);
        GetDIBits(hdc, hbmp, 0, 1, NULL, &bi, DIB_RGB_COLORS);
        DeleteObject(hbmp);
        ok = 0;
        if (bi.bmiHeader.biCompression == BI_BITFIELDS) {
            u32 redMask = *(u32*)((u8*)&bi + sizeof(BITMAPINFOHEADER));
            if (redMask == 0xF800) ok = 1;
        }
        if (ok) {
            m[0] = 0xF800; m[1] = 0x07E0; m[2] = 0x001F;
            return 10;
        }
        m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F;
        return 9;
    }
}

/* 100068D0 — create IDirectDraw + primary surface. Callers branch on
 * g_ddraw, not on the return. Failure paths Release g_ddraw WITHOUT
 * nulling it (orig dangling-pointer behaviour, mirrored on purpose). */
static BINK_NOINLINE s32 dd_init_ddraw(void* hwnd, s32 excl) {
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    if (g_ddRefCount != 0) {
        s32 old = g_ddRefCount;
        g_ddRefCount = old + 1;
        return old;
    }
    if (g_ddrawModule == 0) dd_load_ddraw();
    if (g_ddrawModule < 0x20) return (s32)g_ddrawModule;
    hr = ((PFN_DirectDrawCreate)g_directDrawCreate)(NULL, &g_ddraw, NULL);
    if (hr != 0) return (s32)hr;

    /* if excl and resolution not fully set, clear excl */
    if (excl) {
        if (g_resX == 0 || g_resY == 0 || g_resBpp == 0) excl = 0;
    }
    vtbl = *(void***)g_ddraw;
    hr = ((HRESULT (__stdcall*)(void*, void*, s32))vtbl[20])(g_ddraw, hwnd, excl ? 17 : 8);
    if (hr != 0) {
        u32 r = ((u32 (__stdcall*)(void*))vtbl[2])(g_ddraw);   /* dangling on purpose */
        return (s32)r;
    }
    if (excl) {
        /* bpp negotiation: g_resBpp doubles as family code 1/2/3 */
        s32 family = g_resBpp;
        s32 bpp = g_resBpp;
        for (;;) {
            if (family == 1) {
                if (bpp == 16) bpp = 32;
                else if (bpp == 32) bpp = 24;
                else bpp = 16;
            } else if (family == 2) {
                if (bpp == 32) bpp = 24;
                else if (bpp == 24) bpp = 16;
                else bpp = 32;
            } else if (family == 3) {
                if (bpp == 32) bpp = 24;
                else bpp = 32;
            } else {
                family = 0;
            }
            g_resBpp = bpp;
            hr = ((HRESULT (__stdcall*)(void*, s32, s32, s32))vtbl[21])(g_ddraw, g_resX, g_resY, bpp);
            if (hr == 0) {
                HDC hdc = GetDC(hwnd);
                g_displayBits = (u32)(GetDeviceCaps(hdc, 14) * GetDeviceCaps(hdc, 12));
                ReleaseDC(hwnd, hdc);
                if (g_displayBits == g_resBpp) break;
                if (family == 0) break;
            } else {
                if (family == 0) break;
            }
        }
    }
    /* 6A43: clear resolution globals, create primary surface */
    g_resX = 0; g_resY = 0; g_resBpp = 0;
    memset(desc, 0, sizeof(desc));
    *(u32*)desc = 0x6C;
    *(u32*)(desc + 4) = DDSD_CAPS;
    *(u32*)(desc + 0x68) = DDSCAPS_PRIMARYSURFACE;
    hr = ((HRESULT (__stdcall*)(void*, void*, void*, void*))vtbl[6])(g_ddraw, desc, (void*)&g_primary, NULL);
    if (hr != 0) {
        u32 r = ((u32 (__stdcall*)(void*))vtbl[2])(g_ddraw);   /* dangling on purpose */
        return (s32)r;
    }
    dd_update_caps();
    g_ddRefCount++;
    return 1;
}

/* 10006B50 — apply a saved display mode (from BinkBufferSetResolution).
 * callee-cleaned (caller add esp,8). g_resBpp doubles as family code 1/2/3
 * for exclusive-mode bpp rotation (same tables as 68D0). */
static BINK_NOINLINE s32 dd_apply_saved_mode(void* hwnd, s32 excl) {
    DEVMODEA dm;
    HDC hdc;
    s32 family, bpp;
    LONG cr;
    if (g_ddRefCount != 0) return 0;
    if (excl && g_resX != 0 && g_resY != 0 && g_resBpp != 0) {
        family = g_resBpp;
        bpp = g_resBpp;
        for (;;) {
            if (family == 1) {
                if (bpp == 16) bpp = 32;
                else if (bpp == 32) bpp = 24;
                else bpp = 16;
            } else if (family == 2) {
                if (bpp == 32) bpp = 24;
                else if (bpp == 24) bpp = 16;
                else bpp = 32;
            } else if (family == 3) {
                if (bpp == 32) bpp = 24;
                else bpp = 32;
            } else {
                family = 0;
            }
            g_resBpp = bpp;
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = 0x94;
            dm.dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT;   /* 0x1C0000 */
            dm.dmPelsWidth  = (DWORD)g_resX;
            dm.dmPelsHeight = (DWORD)g_resY;
            dm.dmBitsPerPel = (DWORD)bpp;
            cr = ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN);
            if (cr == DISP_CHANGE_SUCCESSFUL) {
                g_cdsFlag = 1;
                hdc = GetDC(hwnd);
                g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
                ReleaseDC(hwnd, hdc);
                if (g_displayBits == (u32)g_resBpp) break;
                ChangeDisplaySettingsA(NULL, CDS_FULLSCREEN);   /* 6CAF path restores first */
                if (family != 0) continue;
            } else {
                if (family != 0) continue;
            }
            /* family==0 fall-through (8244): retry w/h only */
            dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;          /* 0x180000 */
            cr = ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN);
            if (cr == DISP_CHANGE_SUCCESSFUL) g_cdsFlag = 1;
            break;
        }
        /* 6CFE: clear saved resolution */
        g_resX = 0; g_resY = 0; g_resBpp = 0;
    }
    /* 6D0F: refresh screen metrics + display bits */
    g_screenW = GetSystemMetrics(SM_CXSCREEN);
    g_screenH = GetSystemMetrics(SM_CYSCREEN);
    hdc = GetDC(hwnd);
    g_displayBits = (u32)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
    ReleaseDC(hwnd, hdc);
    g_bytespp = (s32)((g_displayBits + 7) >> 3);
    g_modeRefCount++;
    return 1;
}

s32 __stdcall BinkBufferSetHWND(void* param, void* window) {
    LOG_ORD(10);
    (void)param;
    (void)window;
    return 0;
}

s32 __stdcall BinkBufferSetResolution(s32 x, s32 y, s32 bpp) {
    LOG_ORD(12);
    dd_set_resolution(x, y, bpp);
    return x;
}

void __stdcall BinkBufferCheckWinPos(void* param, s32* x, s32* y) {
    LOG_ORD(2);
    dd_check_winpos(param, x, y);
}

s32 __stdcall BinkBufferSetOffset(void* param, s32 x, s32 y) {
    LOG_ORD(11);
    return dd_set_offset(param, x, y);
}

s32 __stdcall BinkBufferSetDirectDraw(void* param, void* dd) {
    LOG_ORD(9);
    if (!param || !dd) {
        g_ddraw = 0;
        g_primary = 0;
        g_ddRefCount = 0;
        return 1;
    }
    g_ddraw = param;
    g_primary = dd;
    g_ddRefCount = 0x08000000;
    dd_update_caps();
    return 1;
}

s32 __stdcall BinkBufferGetError(void) {
    LOG_ORD(6);
    return (s32)(size_t)g_errorBuffer;
}

s32 __stdcall BinkIsSoftwareCursor(void* surface, void* hbrBackground) {
    LOG_ORD(31);
    return dd_is_software_cursor(surface, hbrBackground);
}

s32 __stdcall BinkCheckCursor(void* buff, s32 x, s32 y, s32 w, s32 h) {
    LOG_ORD(15);
    return dd_check_cursor(buff, x, y, w, h);
}

s32 __stdcall BinkRestoreCursor(s32 count) {
    s32 n;
    s32 r;
    LOG_ORD(40);
    if (count == 0) {
        return -1;
    }
    n = count;
    r = 0;
    while (n != 0) {
        r = ShowCursor(TRUE);
        --n;
    }
    return r;
}

s32 __stdcall BinkBufferGetDescription(void* param) {
    BINKBUFFER* b;
    s32 idx;
    LOG_ORD(5);
    if (!param) {
        return 0;
    }
    b = (BINKBUFFER*)param;
    idx = b->mode - 1;
    if (idx >= 0 && idx <= 9) {
        switch (idx) {
        case 0:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescPrimary);
            break;
        case 1:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescDIB);
            break;
        case 2:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOvlYV12);
            break;
        case 3:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOvlYUY2);
            break;
        case 4:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOvlUYVY);
            break;
        case 5:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOffYV12);
            break;
        case 6:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOffYUY2);
            break;
        case 7:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescOffUYVY);
            break;
        case 8:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescVideoRGB);
            break;
        case 9:
            strcpy_s(g_descBuffer, sizeof(g_descBuffer), kDescSysRGB);
            break;
        default:
            break;
        }
    }
    return (s32)(size_t)g_descBuffer;
}

s32 __stdcall BinkBufferSetScale(void* param, s32 w, s32 h) {
    BINKBUFFER* b;
    s32 ret;
    s32 rw;
    s32 rh;
    u32 flags;
    u32 sb;
    LOG_ORD(13);
    b = (BINKBUFFER*)param;
    ret = 1;
    if (!b) {
        return 0;
    }
    rw = w ? w : g_screenW;
    rh = h ? h : g_screenH;
    if (rw == b->width) {
        flags = 0;
    } else if ((rw % b->width) == 0) {
        flags = 0x80000000u;
    } else if ((b->width % rw) == 0) {
        flags = 0x20000000u;
    } else if ((u32)rw > (u32)b->width) {
        flags = 0x40000000u;
    } else {
        flags = 0x10000000u;
    }
    sb = b->scaleBits;
    if ((sb & flags) == flags) {
        b->scaledW = rw;
    } else {
        ret = 0;
    }
    if (rh == b->height) {
        flags = 0;
    } else if ((rw % b->height) == 0) {
        flags = 0x08000000u;
    } else if ((b->height % rh) == 0) {
        flags = 0x02000000u;
    } else if ((u32)rh > (u32)b->height) {
        flags = 0x04000000u;
    } else {
        flags = 0x01000000u;
    }
    if ((sb & flags) == flags) {
        b->scaledH = rh;
    } else {
        ret = 0;
    }
    b->winWidth = b->borderR + b->scaledW;
    b->winHeight = b->borderB + b->scaledH;
    return ret;
}

s32 __stdcall BinkBufferClear(void* param, s32 color) {
    BINKBUFFER* b;
    LOG_ORD(3);
    b = (BINKBUFFER*)param;
    (void)color;
    if (!BinkBufferLock(param)) {
        return 0;
    }
    dd_fill_buffer(b->lockPtr, (s32)b->scaleOpts, b->lockPitch, b->width, b->height);
    BinkBufferUnlock(param);
    return 1;
}

s32 __stdcall BinkBufferClose(void* param) {
    BINKBUFFER* b;
    void** vtbl;
    LOG_ORD(4);
    b = (BINKBUFFER*)param;
    if (!b || !b->width) {
        return 0;
    }
    if (b->isOverlay) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[33])(
            b->surface, NULL, g_primary, NULL, 0x200, NULL);
        ((void (__stdcall*)(void*))vtbl[2])(b->surface);
    } else if (b->isBackbuffer) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*))vtbl[2])(b->surface);
    }
    if (b->memDC) {
        SelectObject((HDC)b->memDC, (HGDIOBJ)b->oldBitmap);
        DeleteObject((HBITMAP)b->hbitmap);
        DeleteDC((HDC)b->memDC);
        bink_free(b->bmi);
    }
    if (b->ddrawAcquired) {
        dd_release_ddraw();
    }
    if (b->modeRefFlag) {
        dd_release_mode_ref();
    }
    memset(b, 0, 0xA4);
    bink_free(b);
    return 1;
}

s32 __stdcall BinkBufferLock(void* param) {
    BINKBUFFER* b;
    unsigned char desc[0x6C];
    void** vtbl;
    HRESULT hr;
    void* lpSurface;
    s32 lPitch;
    LOG_ORD(7);
    b = (BINKBUFFER*)param;
    if (!b) {
        return 0;
    }
    if (b->surface) {
        memset(desc, 0, sizeof(desc));
        *(u32*)desc = 0x6C;
        vtbl = *(void***)b->surface;
        if (b->swcursor) {
            b->hideCount = dd_check_cursor(0, b->screenX, b->screenY, b->width, b->height);
        }
        hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(
            b->surface, NULL, desc, DDLOCK_WAIT, NULL);
        while (hr != 0) {
            b->scaleOpts |= 0x80000000u;
            hr = ((HRESULT (__stdcall*)(void*))vtbl[27])(b->surface);
            if (hr != 0) {
                if (b->swcursor) {
                    dd_restore_cursor(b->hideCount);
                }
                return 0;
            }
            hr = ((HRESULT (__stdcall*)(void*, void*, void*, u32, void*))vtbl[25])(
                b->surface, NULL, desc, DDLOCK_WAIT, NULL);
        }
        lpSurface = *(void**)(desc + 0x24);
        lPitch = *(s32*)(desc + 0x10);
        b->rawSurface = lpSurface;
        if (b->isOverlay || b->isBackbuffer) {
            b->lockPtr = (u8*)lpSurface;
        } else {
            b->lockPtr = (u8*)lpSurface + b->screenY * lPitch + b->screenX * g_bytespp;
        }
        b->lockPitch = lPitch;
        return 1;
    }
    if (b->hbitmap) {
        b->lockPtr = b->pvBits;
        b->lockPitch = b->dibPitch;
    }
    return 1;
}

s32 __stdcall BinkBufferUnlock(void* param) {
    BINKBUFFER* b;
    void** vtbl;
    LOG_ORD(14);
    b = (BINKBUFFER*)param;
    if (!b) {
        return 0;
    }
    if (b->surface) {
        vtbl = *(void***)b->surface;
        ((void (__stdcall*)(void*, void*))vtbl[32])(b->surface, b->rawSurface);
        if (b->swcursor) {
            dd_restore_cursor(b->hideCount);
        }
        b->lockPtr = 0;
        b->lockPitch = 0;
        dd_update_overlay(b, 2);
    } else if (b->hbitmap) {
        b->lockPtr = 0;
        b->lockPitch = 0;
    }
    b->scaleOpts &= 0x7FFFFFFFu;
    return 1;
}

void __stdcall BinkBufferBlit(void* param, void* rect, s32 count) {
    BINKBUFFER* b;
    unsigned char fx[0x64];
    void** vtbl;
    void* rects;
    s32 dest[4];
    s32 src[4];
    s32* r;
    s32 i;
    HDC hdc;
    LOG_ORD(1);
    b = (BINKBUFFER*)param;
    rects = rect;
    if (!b || count == 0) {
        return;
    }
    *(u32*)fx = 0x64;
    *(u32*)(fx + 0x50) = g_keyColor;
    if (!rects) {
        count = 0;
    }
    if (b->isOverlay) {
        vtbl = *(void***)g_primary;
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, b->clipper);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->screenX;
                dest[1] = b->screenY;
                dest[2] = b->screenX + b->scaledW;
                dest[3] = b->screenY + b->scaledH;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->screenX + r[0];
                dest[1] = b->screenY + r[1];
                dest[2] = dest[0] + r[2];
                dest[3] = dest[1] + r[3];
            }
            ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[5])(
                g_primary, dest, NULL, dest, 0x1000400u, fx);
            ++i;
        } while ((u32)i < (u32)count);
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, NULL);
    } else if (b->isBackbuffer) {
        vtbl = *(void***)g_primary;
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, b->clipper);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->screenX;
                dest[1] = b->screenY;
                dest[2] = b->screenX + b->scaledW;
                dest[3] = b->screenY + b->scaledH;
                src[0] = 0;
                src[1] = 0;
                src[2] = b->width;
                src[3] = b->height;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->screenX + r[0] * b->scaledW / b->width;
                dest[1] = b->screenY + r[1] * b->scaledH / b->height;
                dest[2] = dest[0] + r[2] * b->scaledW / b->width;
                dest[3] = dest[1] + r[3] * b->scaledH / b->height;
                src[0] = r[0];
                src[1] = r[1];
                src[2] = r[0] + r[2];
                src[3] = r[1] + r[3];
            }
            ((void (__stdcall*)(void*, void*, void*, void*, u32, void*))vtbl[5])(
                g_primary, dest, b->surface, src, 0x1000000u, NULL);
            ++i;
        } while ((u32)i < (u32)count);
        ((void (__stdcall*)(void*, void*))vtbl[28])(g_primary, NULL);
    } else {
        if (!b->hbitmap) {
            return;
        }
        hdc = GetDC((HWND)b->hwnd);
        SetStretchBltMode(hdc, 3);
        i = 0;
        do {
            if (!rects) {
                dest[0] = b->clientX;
                dest[1] = b->clientY;
                dest[2] = b->scaledW;
                dest[3] = b->scaledH;
                src[0] = 0;
                src[1] = 0;
                src[2] = b->width;
                src[3] = b->height;
            } else {
                r = (s32*)rects + i * 4;
                dest[0] = b->clientX + r[0] * b->scaledW / b->width;
                dest[1] = b->clientY + r[1] * b->scaledH / b->height;
                dest[2] = r[2] * b->scaledW / b->width;
                dest[3] = r[3] * b->scaledH / b->height;
                src[0] = r[0];
                src[1] = r[1];
                src[2] = r[2];
                src[3] = r[3];
            }
            StretchBlt(hdc, dest[0], dest[1], dest[2], dest[3],
                       (HDC)b->memDC, src[0], src[1], src[2], src[3], 0x00CC0020u);
            ++i;
        } while ((u32)i < (u32)count);
        ReleaseDC((HWND)b->hwnd, hdc);
    }
}

// State shared between the BinkBufferOpen helpers.
typedef struct {
    s32 retryIdx;
    s32 chain;
    s32 stage;
    u32 reqCaps;
    u32 scaleOpts;
    u32 scaleBitsSrc;
    void* surface;
    void* memDC;
    void* bmi;
    void* hbitmap;
    u8* pvBits;
    void* oldBitmap;
    s32 modeRefFlag;
    s32 isOverlay;
    s32 isBackbuffer;
    s32 swcursor;
    s32 clamp;
    s32 dibPitch;
} BINKBUF_OPEN;

// Create the memory DC and the DIB section used by the GDI blit fallback.
// On failure it cleans up its own partly created objects. Returns 1 on success.
static int binkbuf_create_dib(void* window, s32 w, s32 h, u32 reqCaps, BINKBUF_OPEN* o) {
    void* screenHdc = GetDC((HWND)window);
    void* memDC = CreateCompatibleDC((HDC)screenHdc);
    ReleaseDC((HWND)window, (HDC)screenHdc);
    if (!memDC) return 0;
    void* bmi = bink_malloc(0x428);
    if (!bmi) return 0;
    memset(bmi, 0, 0x428);
    s32 biWidth = (s32)(((((u32)g_bytespp * (u32)w) + 31u) & 0xFFFFFFE0u) / (u32)g_bytespp);
    ((u32*)bmi)[0] = 0x28;
    ((u32*)bmi)[1] = (u32)biWidth;
    ((u32*)bmi)[2] = 0u - (u32)h;
    ((u16*)bmi)[6] = 1;
    ((u16*)bmi)[7] = (u16)(g_bytespp * 8);
    ((u32*)bmi)[4] = (g_bytespp == 3) ? 0u : 3u;
    void* masks = (u8*)bmi + 0x28;
    u32 scaleOpts = (u32)dd_build_rgb_masks(screenHdc, masks);
    u8* pvBits = NULL;
    void* hbitmap = CreateDIBSection((HDC)memDC, (BITMAPINFO*)bmi, 0, (void**)&pvBits, NULL, 0);
    if (!hbitmap) {
        DeleteDC((HDC)memDC);
        bink_free(bmi);
        return 0;
    }
    void* oldBitmap = SelectObject((HDC)memDC, (HBITMAP)hbitmap);
    s32 dibPitch = (s32)(((u32)g_bytespp * (u32)biWidth + 3u) & 0xFFFFFFFCu);
    u32 reqBits = reqCaps ? 0x08000000u : 0;
    o->memDC = memDC;
    o->bmi = bmi;
    o->hbitmap = hbitmap;
    o->pvBits = pvBits;
    o->oldBitmap = oldBitmap;
    o->dibPitch = dibPitch;
    o->scaleOpts = scaleOpts | reqBits;
    return 1;
}

// YUV fourcc / fill mode for the overlay and offscreen surface retries.
static void binkbuf_yuv_format(s32 retryIdx, u32* fourcc, s32* fillMode) {
    if (retryIdx == 2 || retryIdx == 5) {
        *fourcc = 0x32315659u;
        *fillMode = 0x0F;
    } else if (retryIdx == 3 || retryIdx == 6) {
        *fourcc = 0x32595559u;
        *fillMode = 0x0D;
    } else {
        *fourcc = 0x59565955u;
        *fillMode = 0x0E;
    }
}

// Try one surface type selected by o->retryIdx. Returns 1 when a surface was
// found (o->stage is set), 0 to try the next type, -1 for the original
// err_mode path (unsupported mode message).
static int binkbuf_try_surface(BINKBUF_OPEN* o, void* window, s32 w, s32 h) {
    u32 fourcc;
    s32 fillMode;
    u32 reqBits;
    switch (o->retryIdx) {
    case 0:
        if (o->reqCaps != 0) return 0;
        o->scaleOpts = (u32)dd_surface_type(g_primary);
        if (o->scaleOpts == 0) return 0;
        if (o->scaleOpts == 0xFFFFFFFFu) return -1;
        o->scaleOpts |= 0x04000000u;
        o->stage = o->chain;
        o->clamp = 1;
        o->surface = g_primary;
        o->swcursor = dd_is_software_cursor(o->surface, (void*)(size_t)GetClassLongA((HWND)window, -12));
        return 1;
    case 2:
    case 3:
    case 4:
        if ((g_overlayMask & o->reqCaps) != o->reqCaps) return 0;
        binkbuf_yuv_format(o->retryIdx, &fourcc, &fillMode);
        o->surface = dd_create_overlay(fourcc, w, h, fillMode);
        if (!o->surface) return 0;
        o->isOverlay = 1;
        o->scaleOpts = (u32)dd_surface_type(o->surface) | 0x04000000u;
        o->stage = o->chain;
        o->scaleBitsSrc = g_overlayMask;
        return 1;
    case 5:
    case 6:
    case 7:
        if ((g_offscreenMask & o->reqCaps) != o->reqCaps) return 0;
        binkbuf_yuv_format(o->retryIdx, &fourcc, &fillMode);
        o->surface = dd_create_offscreen(fourcc, w, h, fillMode);
        if (!o->surface) return 0;
        reqBits = o->reqCaps ? 0x08000000u : 0;
        o->scaleOpts = (u32)dd_surface_type(o->surface) | reqBits;
        o->stage = o->chain;
        o->scaleBitsSrc = g_offscreenMask;
        o->isBackbuffer = 1;
        return 1;
    case 8:
    case 9:
        if ((g_offscreenMask & o->reqCaps) != o->reqCaps) return 0;
        fourcc = (o->retryIdx == 8) ? 0u : 1u;
        fillMode = 0;
        o->surface = dd_create_offscreen(fourcc, w, h, fillMode);
        if (!o->surface) return 0;
        o->scaleOpts = (u32)dd_surface_type(o->surface);
        if (o->scaleOpts == 0) {
            ((void (__stdcall*)(void*))(*(void***)o->surface)[2])(o->surface);
            o->surface = 0;
            return 0;
        }
        if (o->scaleOpts == 0xFFFFFFFFu) {
            ((void (__stdcall*)(void*))(*(void***)o->surface)[2])(o->surface);  // NOLINT(clang-analyzer-core.NullDereference) -- o->surface validated non-null above; vtable is COM invariant
            o->surface = 0;
            return -1;
        }
        reqBits = o->reqCaps ? 0x08000000u : 0;
        o->scaleOpts |= reqBits;
        o->stage = o->chain;
        o->scaleBitsSrc = g_offscreenMask;
        o->isBackbuffer = 1;
        return 1;
    default:
        return 0;
    }
}

// Set the failure message when no blit style worked.
static void binkbuf_pick_error(void) {
    const char* msg = (g_displayBits != 0 && (s32)g_displayBits <= 8)
        ? k256Color : kNoBlitStyle;
    strcpy_s(g_errorBuffer, sizeof(g_errorBuffer), msg);
}

// Allocate the BINKBUFFER and fill it from the chosen surface/DIB state.
static s32 binkbuf_fill(void* window, s32 w, s32 h, const BINKBUF_OPEN* o,
                        void* clipper, s32 ddrawAcquired) {
    s32 rect[4];
    BINKBUFFER* b = (BINKBUFFER*)bink_malloc(0xA4);
    memset(b, 0, 0xA4);
    b->width = w;
    b->height = h;
    b->scaleBits = o->scaleBitsSrc;
    b->scaleOpts = o->scaleOpts;
    b->surface = o->surface;
    b->clipper = clipper;
    b->swcursor = o->swcursor;
    b->isOverlay = o->isOverlay;
    b->isBackbuffer = o->isBackbuffer;
    b->mode = o->stage;
    b->clamp = o->clamp;
    b->screenW = g_screenW;
    b->screenH = g_screenH;
    b->displayBits = g_displayBits;
    b->hbitmap = o->hbitmap;
    b->dibPitch = o->dibPitch;
    b->bmi = o->bmi;
    b->memDC = o->memDC;
    b->hwnd = window;
    b->pvBits = o->pvBits;
    b->oldBitmap = o->oldBitmap;
    b->ddrawAcquired = ddrawAcquired;
    b->modeRefFlag = o->modeRefFlag;
    GetWindowRect((HWND)window, (RECT*)rect);
    b->winWidth = rect[2] - rect[0];
    b->winHeight = rect[3] - rect[1];
    b->borderX = rect[0];
    b->borderY = rect[1];
    rect[0] = 0;
    rect[1] = 0;
    ClientToScreen((HWND)window, (LPPOINT)rect);
    b->borderX = rect[0] - b->borderX;
    b->borderY = rect[1] - b->borderY;
    GetClientRect((HWND)window, (RECT*)rect);
    b->borderR = b->winWidth - rect[2];
    b->borderB = b->winHeight - rect[3];
    b->winWidth = b->borderR + w;
    b->winHeight = b->borderB + h;
    dd_set_offset(b, 0, 0);
    BinkBufferSetScale(b, w, h);
    if (b->clipper) {
        ((void (__stdcall*)(void*, s32, void*))(*(void***)b->clipper)[8])(
            b->clipper, 0, window);
    }
    return (s32)(size_t)b;
}

s32 __stdcall BinkBufferOpen(void* window, s32 w, s32 h, s32 flags) {
    BINKBUF_OPEN o;
    s32 mode;
    void* clipper = 0;
    s32 ddrawAcquired = 0;
    LOG_ORD(8);
    memset(&o, 0, sizeof(o));
    mode = flags & BINKBUFFER_MODEMASK;
    o.stage = mode;
    o.reqCaps = (u32)flags & BINKBUFFER_REQMASK;
    o.dibPitch = flags;
    if (w == 0) goto ret0;
    if (h == 0) goto ret0;
    if (mode == BINKMODE_DIB) {
        if (dd_apply_saved_mode(window, (s32)(((u32)flags >> 23) & 1)) != 0) {
            o.modeRefFlag = 1;
            o.chain = 0;
            goto after_init;
        }
        ddrawAcquired = 1;
        dd_init_ddraw(window, (s32)(((u32)flags >> 23) & 1));
        o.chain = 0;
        goto after_init;
    }
    ddrawAcquired = 1;
    dd_init_ddraw(window, (s32)(((u32)flags >> 23) & 1));
    if (!g_ddraw) {
        if (mode != 0) goto err_ddraw;
        o.chain = 0;
        goto after_init;
    }
    if (mode == 0) {
        o.chain = 1;
        goto dispatch;
    }
    o.chain = mode;
    goto dispatch;

dib_entry:
    o.chain = 0;
after_init:
    if (o.modeRefFlag) goto check_bytespp;
    if (g_ddraw && g_bytespp) goto check_bytespp;
    if (dd_apply_saved_mode(window, (s32)(((u32)flags >> 23) & 1)) != 0) {
        o.modeRefFlag = 1;
    }
check_bytespp:
    if (g_bytespp < 2) goto bytespp_lt2;
    if (!binkbuf_create_dib(window, w, h, o.reqCaps, &o)) goto dib_fail;
    o.stage = 2;
    o.scaleBitsSrc = 0xFF000000u;
    goto fill;

dib_fail:
    o.chain = 0;
bytespp_lt2:
    if (o.stage != 0) goto err_dib;
    o.chain = 3;
dispatch:
    o.retryIdx = o.chain - 1;
do_dispatch:
    if ((u32)o.retryIdx > 9) goto after_disp;
    if (binkbuf_try_surface(&o, window, w, h) < 0)
        strcpy_s(g_errorBuffer, sizeof(g_errorBuffer), kModeNotSupported);
    goto after_disp;

after_disp:
    if (o.stage != 0) goto try_clips;
    ++o.chain;
    ++o.retryIdx;
    g_errorBuffer[0] = 0;
    if (o.retryIdx == 1) goto dib_entry;
    if (o.retryIdx > 9) goto pick_error;
    goto do_dispatch;
try_clips:
    if (o.surface) goto make_clipper;
    if (g_errorBuffer[0] != 0) goto release_and_fail;
    goto pick_error;

make_clipper:
    ((HRESULT (__stdcall*)(void*, u32, void**, void*))(*(void***)g_ddraw)[4])(
        g_ddraw, 0, &clipper, 0);
    goto fill;

pick_error:
    binkbuf_pick_error();
    goto release_and_fail;

err_dib:
    if (g_bytespp < 2) {
        strcpy_s(g_errorBuffer, sizeof(g_errorBuffer), k256Color);
    } else {
        strcpy_s(g_errorBuffer, sizeof(g_errorBuffer), kNoDIBSection);
    }
release_and_fail:
    if (ddrawAcquired) dd_release_ddraw();
    if (o.modeRefFlag) dd_release_mode_ref();
    goto ret0;

err_ddraw:
    strcpy_s(g_errorBuffer, sizeof(g_errorBuffer), kNoDirectDraw);
    dd_release_ddraw();
    goto ret0;

fill:
    return binkbuf_fill(window, w, h, &o, clipper, ddrawAcquired);

ret0:
    return 0;
}

s32 __stdcall BinkStartAsyncThread(HBINK bink, s32 thread) { (void)bink; (void)thread; return 0; }
void __stdcall BinkDoFrameAsync(HBINK bink, void* callback, void* user) { (void)bink; (void)callback; (void)user; }
s32 __stdcall BinkDoFrameAsyncWait(HBINK bink, s32 wait) { (void)bink; (void)wait; return 0; }
void __stdcall BinkRequestStopAsyncThread(HBINK bink) { (void)bink; }
s32 __stdcall BinkWaitStopAsyncThread(HBINK bink) { (void)bink; return 0; }
s32 __stdcall BinkDoFrameAsyncMulti(HBINK* binks, s32 count, void* callback, void* user) { (void)binks; (void)count; (void)callback; (void)user; return 0; }

void __stdcall BinkSetMixBins(HBINK bink, s32 track, s32* bins, s32 numBins) { (void)bink; (void)track; (void)bins; (void)numBins; }
void __stdcall BinkSetMixBinVolumes(HBINK bink, s32 track, s32* bins, s32* volumes, s32 numBins) { (void)bink; (void)track; (void)bins; (void)volumes; (void)numBins; }

void __stdcall ExpandBink(u8* data, u32 size, u32* offsets, s32 numFrames,
    u32 largestFrame, u32* frameSizes, u32* compressedSizes,
    u32 totalCompressed, u32 numAudioTracks, u32* trackSizes,
    u32 flags, void* unused1, void* unused2, void* unused3) {
    (void)data; (void)size; (void)offsets; (void)numFrames;
    (void)largestFrame; (void)frameSizes; (void)compressedSizes;
    (void)totalCompressed; (void)numAudioTracks; (void)trackSizes;
    (void)flags; (void)unused1; (void)unused2; (void)unused3;
}

