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
