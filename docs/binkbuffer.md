# BinkBuffer / DirectDraw / GDI fallback coverage

`BinkCopyToBuffer` for the 16-bit surfaces (555/565/655) with non-zero
`dx`/`dy`, pitch and dirty rect is covered by
`BinkBlit.SixteenBitSurfacesNonZeroOffsetAndPitch` and
`BinkBlit.SixteenBitSurfacesPartialDirtyRect` (tests/test_bink_blit.cpp).

## What is not cross-checked

`BinkBuffer*` and the DirectDraw/GDI fallback paths (src/bink_ddraw.c) are
not exercised here. They require a live display/window and the DirectDraw
runtime, which are not available in headless CI. The referenced comparison
libraries (`SheatNoisette/BlinxWrap`, `fuckyourfactor/Libs-binkw32.dll`) are
also not available in this environment, so no binary-level cross-check is
performed.

Coverage for these paths is limited to compile-time checks and the exported
ordinal table in tests/test_exports.cpp.

## BINKBUFFER struct layout and open flags (reference spec)

Source: Bink 1.5v SDK (Far Cry 1 SDK htmlhelp), `openblack/bw1-decomp`
(`src/bink/bink.h`). Use this as the target layout when implementing or
checking `BinkBuffer*`.

### Open flags (`BINKBUFFER_OPEN_FLAGS`)

- `BINKBUFFERAUTO` (0) — let Bink choose.
- `BINKBUFFERPRIMARY` — primary surface.
- `BINKBUFFERDIBSECTION` — DIBSection (the only style that does not require
  DirectDraw; the DIB is created in the desktop format).
- `BINKBUFFERYV12OVERLAY`, `BINKBUFFERYUY2OVERLAY`, `BINKBUFFERUYVYOVERLAY` —
  YUV overlay surfaces.
- `BINKBUFFERYV12OFFSCREEN`, `BINKBUFFERYUY2OFFSCREEN`,
  `BINKBUFFERUYVYOFFSCREEN` — YUV off-screen surfaces.
- `BINKBUFFERRESOLUTION` — may be combined with the blit type to switch modes.

### `BINKBUFFER` struct (Win32)

```
Width, Height, WindowWidth, WindowHeight
SurfaceType
Buffer (void*)
BufferPitch (s32)
ClientOffsetX, ClientOffsetY (s32)
ScreenWidth, ScreenHeight, ScreenDepth
ExtraWindowWidth, ExtraWindowHeight
ScaleFlags, StretchWidth, StretchHeight
surface (s32)
ddsurface (void*), ddclipper (void*)
destx, desty (s32)
wndx, wndy (s32)
wnd (u32)
ddoverlay, ddoffscreen, lastovershow (s32)
issoftcur (s32)
cursorcount (u32)
buffertop (void*)
type (u32)
noclipping (s32)
loadeddd, loadedwin (s32)
dibh, dibbuffer (void*)
dibpitch (s32)
dibinfo (void*)
dibdc, diboldbitmap (u32)
```

### Key functions

- `BinkBufferOpen(window, width, height, open_flags)` — opens a buffer.
- `BinkBufferClose` — closes a buffer.
- `BinkBufferLock` / `BinkBufferUnlock` — access the pixel buffer.
- `BinkBufferBlit` — copies the buffer to the screen.
- `BinkBufferSetDirectDraw(lpDD, lpddsPrimary)` — sets the DirectDraw object
  and primary surface pointers.
- `BinkGDSurfaceType`, `BinkIsSoftwareCursor`, `BinkCheckCursor` — helpers.

### Notes for implementation

- `BINKBUFFERDIBSECTION` is the only style that works without DirectDraw; the
  DIB is created in the desktop format for the fastest blit.
- Overlay styles (`YV12OVERLAY`, `YUY2OVERLAY`, `UYVYOVERLAY`) may or may not
  support scaling and clipping; `BinkBufferBlit` only color-keys the screen
  pixels so the overlay shows through.
- Cross-checking these paths requires a live display and the original DLL; the
  layout above is the spec to implement against in `src/bink_ddraw.c`.
