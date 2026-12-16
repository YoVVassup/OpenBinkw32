# openbinkw32 architecture

Short overview of the code layout. For the full module list see
`docs/MODULE_MAP.md`; for the public ABI see `docs/abi.md`.

## What it is

`openbinkw32` is a drop-in replacement for the original `binkw32.dll`
(MIT, clean room). It decodes Bink 1 (`.bik`) files and exposes the same
exports, structs and calling convention as the original DLL.

## Main flow

1. The DLL entry point only stores the module handle. All real setup is lazy
   (`bink_dll_init`, called from `BinkOpen`).
2. `BinkOpen` (`src/bink_lifecycle.c`) allocates a `BINKSTRUCT`, then
   `bink_container_open` (`src/bink_container.c`) parses the header, tracks
   and frame index.
3. `BinkDoFrame` (`src/bink_pacing.c`) drives one frame: audio decode,
   video decode, pacing and skip logic.
4. Video decode goes through `src/bink_video.c` and
   `src/bink_video_decoder.c`; blitting through `src/bink_blit.c`.
5. Audio decode goes through `src/bink_audio.c` and the device layer
   `src/bink_audio_device.c`.
6. `BinkClose` frees planes, tracks and IO state.

## Module groups

- Core: `binkw32.c`, `bink_lifecycle.c`, `bink_container.c`,
  `bink_bitstream.c`, `bink_vlc.c`, `bink_huffman.c`.
- Video: `bink_video.c`, `bink_video_decoder.c`, `bink_blit.c`,
  `bink_deblock.c`, `bink_pacing.c`.
- Audio: `bink_audio.c`, `src/bink_audio_state.c`, `bink_audio_pending.c`,
  `bink_audio_device.c`, `bink_rdft.c`.
- Platform: `bink_ddraw.c`, `bink_thread.c`, `bink_cs.c`, `bink_timer.c`,
  `bink_config.c`, `bink_memory.c`, `bink_error.c`, `bink_info.c`,
  `bink_stubs.c`.

## Configuration

`binkw32.ini` is read next to the DLL by `bink_config_load`
(`src/bink_config.c`). It controls deblocking (`deblocking`,
`deblock_passes`, `deblock_thresh`), blit mode (`blit_mode`), logging
(`log`), SIMD selection (`simd`) and stores the `format` key. Missing keys
keep defaults.

## Threading and IO

Container IO can run on a background thread (`src/bink_thread.c`) unless
`BINKNOTHREADEDIO` is set. Critical sections for audio live in
`src/bink_cs.c`.

## Global state

Most runtime state is process-wide, mirroring the original DLL: one error
buffer (`src/bink_error.c`), one DirectDraw handle, one audio device and the
config struct. `BinkGetError`/`BinkSetError` are not thread-safe and the
returned pointer is invalidated by the next `BinkSetError`. Per-handle state
lives in `BINKSTRUCT`; process-wide state is documented here and in
`docs/abi.md`.

## Testing

CTest runs 39 tests (3 of them need `BINK_ORIG_DLL`) and the GTest suite
runs 474 test cases. Differential tests (`audio_diff`, `cmp8`) compare
against the original DLL when `BINK_ORIG_DLL` points to it. Fuzzing of the
container parser lives in `tools/fuzz/`.
