# openbinkw32 module map

This file lists the main source modules and their responsibilities.

## Core

- `src/binkw32.c`: core API entry points, blit dispatch and shared state.
- `src/bink_lifecycle.c`: DLL entry point, `BinkOpen`, `BinkOpenWithOptions`, `BinkClose`.
- `src/bink_container.c`: Bink container parsing and frame offsets.
- `src/bink_bitstream.c`: bitstream reading helpers.
- `src/bink_vlc.c`, `src/bink_huffman.c`: variable-length and Huffman decoding.
- `src/bink_error.c`: error API.
- `src/bink_info.c`: summary and info API.
- `src/bink_memory.c`: allocator and logging setup.
- `src/bink_config.c`: configuration loading.
- `src/bink_stubs.c`: stub and low-level functions.
- `src/bink_timer.c`: `RADTimerRead`.
- `src/bink_thread.c`: background thread.
- `src/bink_cs.c`: audio critical section.

## Video

- `src/bink_video.c`: video decode entry points and plane allocation.
- `src/bink_video_decoder.c`: decoder structures and plane decode.
- `src/bink_blit.c`: YUV to destination buffer blitting.
- `src/bink_deblock.c`: deblocking filter.
- `src/bink_pacing.c`: playtime, pacing, frame skip and timer logic.

## Audio

- `src/bink_audio.c`: audio decoder.
- `src/bink_audio_state.c`: per-handle audio track state.
- `src/bink_audio_pending.c`: pending audio ring buffer.
- `src/bink_audio_device.c`: waveOut, DirectSound and Miles device code.
- `src/bink_rdft.c`, `src/bink_rdft_orig.c`: RDFT helpers.

## Platform

- `src/bink_ddraw.c`: DirectDraw and BinkBuffer.

## Headers

- `include/binkw32.h`: public DLL API.
- `include/bink_globals.h`: shared global variables between modules.
- Other `include/bink_*.h` files: module-specific declarations.
