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

### `BINKBUFFER` struct (Win32, 1.0q layout, size 0xA4)

Field names and offsets match `src/bink_ddraw.c` `BINKBUFFER` (verified by
`_Static_assert` in that file). The 1.5v SDK uses different names for some
fields; the mapping is noted in parentheses.

```
+0x00  width          (SDK: Width)
+0x04  height         (SDK: Height)
+0x08  winWidth       (SDK: WindowWidth)
+0x0C  winHeight      (SDK: WindowHeight)
+0x10  scaleOpts      (SDK: SurfaceType)   -- fill mode / surface type
+0x14  lockPtr        (SDK: Buffer)
+0x18  lockPitch      (SDK: BufferPitch)
+0x1C  borderX        (SDK: ClientOffsetX)
+0x20  borderY        (SDK: ClientOffsetY)
+0x24  screenW        (SDK: ScreenWidth)
+0x28  screenH        (SDK: ScreenHeight)
+0x2C  displayBits    (SDK: ScreenDepth)
+0x30  borderR        (SDK: ExtraWindowWidth)
+0x34  borderB        (SDK: ExtraWindowHeight)
+0x38  scaleBits      (SDK: ScaleFlags)
+0x3C  scaledW        (SDK: StretchWidth)
+0x40  scaledH        (SDK: StretchHeight)
+0x44  format         (SDK: surface)       -- NOT a DD surface; pixel format
+0x48  surface        (SDK: ddsurface)     -- IDirectDrawSurface
+0x4C  clipper        (SDK: ddclipper)
+0x50  screenX        (SDK: destx)
+0x54  screenY        (SDK: desty)
+0x58  clientX        (SDK: wndx)
+0x5C  clientY        (SDK: wndy)
+0x60  hwnd           (SDK: wnd)
+0x64  isOverlay      (SDK: ddoverlay)
+0x68  isBackbuffer   (SDK: ddoffscreen)
+0x6C  overlayVisible (SDK: lastovershow)
+0x70  swcursor       (SDK: issoftcur)
+0x74  hideCount      (SDK: cursorcount)
+0x78  rawSurface     (SDK: buffertop)
+0x7C  mode           (SDK: type)
+0x80  clamp          (SDK: noclipping)
+0x84  ddrawAcquired  (SDK: loadeddd)
+0x88  modeRefFlag    (SDK: loadedwin)
+0x8C  hbitmap        (SDK: dibh)
+0x90  pvBits         (SDK: dibbuffer)
+0x94  dibPitch       (SDK: dibpitch)
+0x98  bmi            (SDK: dibinfo)
+0x9C  memDC          (SDK: dibdc)
+0xA0  oldBitmap      (SDK: diboldbitmap)
```

Note: the 1.5v SDK places an extra `surface` field at +0x44 before `ddsurface`,
but the 1.0q binary uses +0x44 for the pixel-format code (`format`) and +0x48
for the DD surface. The code follows the 1.0q layout.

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
