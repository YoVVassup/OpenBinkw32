# openbinkw32 — ABI / API reference

This document describes the public ABI of `binkw32.dll` as implemented by
openbinkw32. It mirrors the original RAD Game Tools Bink 1.0q DLL.

## Exports

All exports use the `__stdcall` calling convention and the `_Name@N` decorated
names listed in `src/exports.def`. There are 83 exports in three groups.

### Core lifecycle

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkOpen@8` | 34 | Open a .bik file or memory image. |
| `_BinkOpenWithOptions` (via `_BinkOpen@8` flags) | — | Options passed in the flags argument. |
| `_BinkClose@4` | 16 | Close a handle and free resources. |
| `_BinkDoFrame@4` | 20 | Decode one frame into the internal planes. |
| `_BinkNextFrame@4` | 33 | Advance to the next frame. |
| `_BinkGoto@12` | 30 | Seek to a frame (with flags). |
| `_BinkGetKeyFrame@12` | 22 | Test whether a frame is a key frame. |
| `_BinkWait@4` | 53 | Wait until the next frame is due. |
| `_BinkPause@8` | 39 | Pause / resume playback. |

### Frame data access

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkCopyToBuffer@28` | 18 | Blit decoded planes to a caller buffer. |
| `_BinkGetRects@8` | 24 | Dirty-rect count and coordinates. |
| `_BinkGetSummary@8` | 25 | Fill a `BINKSUMMARY` struct. |
| `_BinkGetRealtime@12` | 23 | Timing / frame-rate info. |

### Audio tracks

| Export | Ordinal | Purpose |
|---|---|---|
| `_BinkOpenTrack@8` | 37 | Open an audio track. |
| `_BinkCloseTrack@4` | 17 | Close an audio track. |
| `_BinkGetTrackData@8` | 26 | Read decoded PCM for a track. |
| `_BinkGetTrackID@8` | 27 | Track ID. |
| `_BinkGetTrackMaxSize@8` | 28 | Maximum track frame size. |
| `_BinkGetTrackType@8` | 29 | Track type (PCM / compressed). |
| `_BinkSetSoundTrack@4` | 50 | Select the active audio track. |
| `_BinkSetVolume@8`, `_BinkSetPan@8` | 52, 46 | Volume / pan. |
| `_BinkSetSoundOnOff@8` | 48 | Mute / unmute. |

### Blit helpers (YUV → RGB)

| Export | Ordinal | Purpose |
|---|---|---|
| `_YUV_blit_*bpp` / `_mask` | 58-80 | Low-level YUV blitters for many pixel formats. |
| `_YUV_init@4` | 81 | Initialize blitter tables. |

### Buffer helpers (BinkBuffer*)

`_BinkBufferOpen@16`, `_BinkBufferLock@4`, `_BinkBufferUnlock@4`,
`_BinkBufferClose@4`, `_BinkBufferBlit@12`, `_BinkBufferClear@8`,
`_BinkBufferGetDescription@4`, `_BinkBufferSetHWND@8`, etc. (ordinals 1-14).

### Other

`_BinkCheckCursor@20`, `_BinkIsSoftwareCursor@8`, `_BinkRestoreCursor@4`,
`_BinkLogoAddress@0`, `_BinkService@4`, `_BinkSetError@4`, `_BinkSetFrameRate@8`,
`_BinkSetIO@4`, `_BinkSetIOSize@4`, `_BinkSetSimulate@4`,
`_BinkSetVideoOnOff@8`, `_BinkOpenDirectSound@4`, `_BinkOpenMiles@4`,
`_BinkOpenWaveOut@4`, `_ExpandBink@56`, `_ExpandBundleSizes@8`,
`_RADSetMemory@8`, `_RADTimerRead@0`, `_radmalloc@4`, `_radfree@4`,
`_BinkDDSurfaceType@4`, `_BinkGetError@0`.

## Open flags (BinkOpen flags argument)

The flags word passed to `_BinkOpen@8` controls container and decode options.

| Bit / value | Meaning |
|---|---|
| `0x00000001` | (internal) |
| `0x00020000` | Grayscale (`BINKGRAYSCALE`) |
| `0x00100000` | `BINKALPHA`: enable alpha decode. Must be set in the open flags AND in the file header `Flags`; otherwise alpha is disabled and alpha surfaces blit as transparent |
| `0x04000000` | `BINKFROMMEMORY`: the filename pointer is actually a pointer to an in-memory .bik image |
| `0x80000000` | `BINKNOTHREADEDIO`: disable background prefetch thread |

openbinkw32 stores the raw file header `Flags` field in `handle+0x20` (offset 32).
The open flags are ORed in by `BinkOpen` where applicable.

## Surface types (BinkCopyToBuffer flags low bits)

The low 4 bits of the flags argument to `_BinkCopyToBuffer@28` select the
destination pixel format.

| Value | Name | Bytes/pixel | Alpha |
|---|---|---|---|
| 0 | `BINKSURFACEP8` | 1 | no |
| 1 | `BINKSURFACE24` | 3 | no |
| 2 | `BINKSURFACE24R` | 3 | no |
| 3 | `BINKSURFACE32` | 4 | no |
| 4 | `BINKSURFACE32R` | 4 | no |
| 5 | `BINKSURFACE32A` | 4 | yes (alpha in top byte) |
| 6 | `BINKSURFACE32RA` | 4 | yes (alpha in top byte) |
| 7 | `BINKSURFACE4444` | 2 | yes (4-bit alpha in high nibble) |
| 8 | `BINKSURFACE5551` | 2 | yes (1-bit alpha) |
| 9 | `BINKSURFACE565` | 2 | no |
| 10 | `BINKSURFACEYUY2` / 565 variant | 2 | no |

High bits of the flags argument control additional behaviour:

| Bit | Meaning |
|---|---|
| `0x00800000` | `BINKCOPYALL`-style: return the plain bounding box (no split) |
| `0x04000000` | `BINKFROMMEMORY` (passed through) |
| `0x08000000` | (internal) |

## Plane layout (BINKSTRUCT)

The decoded frame lives in four planes. Strides are set during decode.

| Field | Offset | Type | Description |
|---|---|---|---|
| `Width` | 0x00 | u32 | Video width |
| `Height` | 0x04 | u32 | Video height |
| `YPlane` | (internal) | u8* | Luminance plane |
| `UPlane` | (internal) | u8* | Chroma U (subsampled) |
| `VPlane` | (internal) | u8* | Chroma V (subsampled) |
| `APlane` | 0x181 | u8* | Alpha plane (NULL if no alpha) |
| `yStride` | 0x193 | int | Y plane stride in bytes |
| `uvStride` | 0x197 | int | U/V plane stride in bytes |

Y and U/V strides may include padding. Alpha uses `yStride`.

## Dirty-rect storage

`BinkGetRects` writes up to 8 rectangles into handle bytes 52..179
(`u[13..44]`, each rect is 4 ints: x, y, width, height in pixels).
The count is returned and cached in `u[45]` (offset 0xB4); `-1` means
"recompute on next call".

## Audio

Each .bik file can contain up to 256 audio tracks. Tracks are opened with
`_BinkOpenTrack@8` and read with `_BinkGetTrackData@8`. The track type is
either PCM or a compressed (DCT/RDFT) format. openbinkw32 decodes both.

## References

- `include/binkw32.h` — public C declarations.
- `src/exports.def` — ordinal table.
- `docs/MODULE_MAP.md` — source module overview.
EOF
echo "written"