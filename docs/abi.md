# openbinkw32 — ABI / API reference

This document describes the public ABI of `binkw32.dll` as implemented by
openbinkw32. It mirrors the original RAD Game Tools Bink 1.0q DLL.

## Exports

All exports use the `__stdcall` calling convention and the `_Name@N` decorated
names listed in `src/exports.def`. There are 83 exports.

### Core lifecycle

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkOpen@8` | 34 | Open a .bik file or memory image. |
| `_BinkOpenWithOptions` | — | Declared in `include/binkw32.h`; options are passed in the `BinkOpen` flags argument. |
| `_BinkClose@4` | 16 | Close a handle and free resources. |
| `_BinkDoFrame@4` | 20 | Decode one frame into the internal planes. |
| `_BinkNextFrame@4` | 33 | Advance to the next frame. |
| `_BinkGoto@12` | 30 | Seek to a frame (with flags). |
| `_BinkGetKeyFrame@12` | 22 | Test whether a frame is a key frame. |
| `_BinkWait@4` | 53 | Wait until the next frame is due. |
| `_BinkPause@8` | 39 | Pause or resume playback. |

### Frame data access

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkCopyToBuffer@28` | 18 | Blit decoded planes to a caller buffer. |
| `_BinkGetRects@8` | 24 | Dirty-rect count and coordinates. |
| `_BinkGetSummary@8` | 25 | Fill a `BINKSUMMARY` struct. |
| `_BinkGetRealtime@12` | 23 | Timing and frame-rate info. |

### Audio tracks

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkOpenTrack@8` | 37 | Open an audio track. |
| `_BinkCloseTrack@4` | 17 | Close an audio track. |
| `_BinkGetTrackData@8` | 26 | Read decoded PCM for a track. |
| `_BinkGetTrackID@8` | 27 | Track ID. |
| `_BinkGetTrackMaxSize@8` | 28 | Maximum track frame size. |
| `_BinkGetTrackType@8` | 29 | Track type (PCM or compressed). |
| `_BinkSetSoundTrack@4` | 50 | Select the active audio track. |
| `_BinkSetVolume@8`, `_BinkSetPan@8` | 52, 46 | Volume and pan. |
| `_BinkSetSoundOnOff@8` | 48 | Mute or unmute. |

### Blit helpers (YUV to RGB)

| Export | Ordinal | Purpose |
|---|---|---|
| `_YUV_blit_*bpp` and `_mask` variants | 58-80 | Low-level YUV blitters for many pixel formats. |
| `_YUV_init@4` | 81 | Initialize blitter tables. |

### Buffer helpers (BinkBuffer*)

`_BinkBufferOpen@16`, `_BinkBufferLock@4`, `_BinkBufferUnlock@4`,
`_BinkBufferClose@4`, `_BinkBufferBlit@12`, `_BinkBufferClear@8`,
`_BinkBufferGetDescription@4`, `_BinkBufferSetHWND@8` and related helpers
(ordinals 1-14).

### Other

`_BinkCheckCursor@20`, `_BinkIsSoftwareCursor@8`, `_BinkRestoreCursor@4`,
`_BinkLogoAddress@0`, `_BinkService@4`, `_BinkSetError@4`,
`_BinkSetFrameRate@8`, `_BinkSetIO@4`, `_BinkSetIOSize@4`,
`_BinkSetSimulate@4`, `_BinkSetVideoOnOff@8`, `_BinkOpenDirectSound@4`,
`_BinkOpenMiles@4`, `_BinkOpenWaveOut@4`, `_ExpandBink@56`,
`_ExpandBundleSizes@8`, `_RADSetMemory@8`, `_RADTimerRead@0`,
`_radmalloc@4`, `_radfree@4`, `_BinkDDSurfaceType@4`, `_BinkGetError@0`.

## Open flags (BinkOpen flags argument)

The flags word passed to `_BinkOpen@8` controls container and decode options.

| Value | Name | Meaning |
|---|---|---|
| `0x00001000` | `BINKIOSIZE` / `BINKFRAMERATE` | IO size; consumes a `BinkSetFrameRate` override when set. |
| `0x00002000` | `BINKPRELOADALL` | Preload the whole file. |
| `0x00008000` | `BINKOLDFRAMEFORMAT` | BIKf/g/h frame format without per-plane size prefixes. |
| `0x00010000` | `BINKRBINVERT` | Swap chroma tables for the blit. |
| `0x00020000` | `BINKGRAYSCALE` | Grayscale file. |
| `0x00080000` | `BINKNOSKIP` | Disable frame skipping. |
| `0x00100000` | `BINKALPHA` | Enable alpha decode. Must be set in the open flags and in the file header `Flags`; otherwise alpha is disabled. |
| `0x00400000` | `BINKNOFRAMEBUFFERS` | Do not allocate frame buffers. |
| `0x00800000` | `BINKFILEHANDLE` | The filename pointer is a file handle. |
| `0x04000000` | `BINKFROMMEMORY` | The filename pointer is an in-memory .bik image. |
| `0x08000000` | `BINKNOTHREADEDIO` | Disable the background prefetch thread. |
| `0x10000000` | `BINKVIDEODOUBLING` | Double the video size. |
| `0x20000000` | `BINKVIDEOINTERLACE` | Interlaced video. |
| `0x40000000` | `BINKWIDTHDOUBLING` | Double the video width. |

`BINKSTRUCT.OpenFlags` stores the open flags at offset `0x20`.
`BINKSTRUCT.BinkType` stores the raw file header `Flags` at offset `0x24`.

## Surface types (BinkCopyToBuffer flags low bits)

The low 4 bits of the flags argument to `_BinkCopyToBuffer@28` select the
destination pixel format.

| Value | Name | Bytes/pixel | Alpha |
|---|---|---:|---|
| 0 | `BINKSURFACEP8` | 1 | no |
| 1 | `BINKSURFACE24` | 3 | no |
| 2 | `BINKSURFACE24R` | 3 | no |
| 3 | `BINKSURFACE32` | 4 | no |
| 4 | `BINKSURFACE32R` | 4 | no |
| 5 | `BINKSURFACE32A` | 4 | yes |
| 6 | `BINKSURFACE32RA` | 4 | yes |
| 7 | `BINKSURFACE4444` | 2 | yes |
| 8 | `BINKSURFACE5551` | 2 | yes |
| 9 | `BINKSURFACE555` | 2 | no |
| 10 | `BINKSURFACE565` | 2 | no |
| 11 | `BINKSURFACE655` | 2 | no |
| 12 | `BINKSURFACE664` | 2 | no |
| 13 | `BINKSURFACEYUY2` | 2 | no |
| 14 | `BINKSURFACEUYVY` | 2 | no |
| 15 | `BINKSURFACEYV12` | 1.5 (planar) | no |

`BINKNOSKIP` (`0x00080000`) can also be passed in the flags word. Other
high bits are normally left zero.

## Plane layout (BINKSTRUCT)

The original DLL handle image is 928 bytes (`0x3A0`). openbinkw32 keeps that
layout unchanged and stores private state after it. The total structure size
is `0x41C`.

| Field | Location | Type | Description |
|---|---|---|---|
| `Width` | `0x00` | u32 | Video width. |
| `Height` | `0x04` | u32 | Video height. |
| `YPlane`, `UPlane`, `VPlane`, `APlane` | private tail | u8* | Decoded planes; `APlane` is NULL when alpha is disabled. |
| `yStride` | private tail | int | Y plane stride in bytes. |
| `uvStride` | private tail | int | U/V plane stride in bytes. |

Y and U/V strides may include padding. Alpha uses `yStride`.

## Dirty-rect storage

`BinkGetRects` writes up to 8 rectangles into handle bytes `0x34` to `0xB3`
(`u[13..44]`). Each rectangle has 4 ints: x, y, width and height in pixels.
The count is returned and cached in `RectCountCache` at offset `0xB4`;
`-1` means "recompute on next call".

## Audio

Each .bik file can contain up to 256 audio tracks. Tracks are opened with
`_BinkOpenTrack@8` and read with `_BinkGetTrackData@8`. The track type is
either PCM or a compressed (DCT/RDFT) format. openbinkw32 decodes both.

## References

- `include/binkw32.h` — public C declarations.
- `src/exports.def` — ordinal table.
- `docs/MODULE_MAP.md` — source module overview.
