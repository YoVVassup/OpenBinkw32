# openbinkw32

**English** | [Русский](README.ru.md) | [中文](README.zh.md)

[![C11](https://img.shields.io/badge/C-11-blue.svg)]() [![MASM](https://img.shields.io/badge/Assembly-MASM-lightgrey.svg)]() [![CMake](https://img.shields.io/badge/CMake-3.28%2B-blue.svg)]() [![Windows](https://img.shields.io/badge/Windows-Win32%20x86-lightgrey.svg)]() [![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[![CI](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml)
[![Oracle differential tests](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml)
[![Fuzz campaign](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml)
[![Performance](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml)

Clean-room reimplementation of `binkw32.dll` 1.0q (RAD Game Tools Bink Video)
in C11 and MASM for Windows x86. It is a drop-in replacement: it reads and
decodes Bink 1.x `.bik` files, matches the original DLL ABI (83 exports), and
links no third-party runtime libraries. The shipped DLL uses only Windows
system DLLs and the static MSVC CRT (`/MT`).

This is an independent implementation. It is not affiliated with or endorsed by
RAD Game Tools or Epic Games.

## Features

- Bink 1.x video decoding: DCT/IDCT, motion vectors, Huffman/VLC bitstreams,
  dirty rectangles, scaling, grayscale and alpha planes, deblocking filter.
- Bit-exact YUV→RGB blitting for supported pixel formats and surfaces, plus
  `BinkBuffer*` and DirectDraw/GDI fallbacks.
- RDFT and DCT audio decoding with bit-exact PCM output, multiple audio tracks,
  pending audio writes, and waveOut, DirectSound and Miles (`MSS32.DLL`) output.
- Original 1.0q behaviour preserved for frame pacing, frame skipping, seeking
  (`BinkGoto` to keyframes), error strings and summary/stat slots.
- No external dependencies in the DLL itself. FFmpeg and GoogleTest are only
  needed for test cross-checks; the DLL contains no FFmpeg decoder.

See `docs/abi.md` for the export list, `docs/architecture.md` for the module
layout and `docs/MODULE_MAP.md` for a one-line map of every module.

## Requirements

- Windows with Visual Studio 2022 (MSVC 17) or newer, x86 (Win32) toolset and
  MASM (`ml.exe`).
- CMake 3.28 or newer and a `Win32` generator configuration.
- Python 3 is optional: it is used by the generated multi-track CTest fixture.
- Optional: `MSS32.DLL` for the Miles audio path; FFmpeg only for test
  cross-checks of audio and frames; the original `binkw32_1.0q.dll` for
  differential tests (proprietary, not included).

## Build

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Outputs:

- `build\bin\Release\binkw32.dll` — the drop-in DLL.
- `build\bin\Release\binkw32.pdb` — debug symbols matching that DLL.

Release keeps `/O2 /GL` and `/LTCG`, but also emits symbols (`/Zi` + `/DEBUG`,
`/OPT:REF /OPT:ICF`) so OpenCppCoverage and debuggers can resolve functions and
source lines. Only the file name `binkw32.pdb` is stored in the DLL
(`/PDBALTPATH`). The version resource is generated from
`src/version_info.rc.in` by CMake; the default version is `1.0.0.0` and can be
changed with `-DBINK_VERSION=a.b.c.d` (each part must be ≤ 65535).

Key CMake options:

| Option | Default | Purpose |
|---|---|---|
| `BUILD_TESTS` | `ON` | Build GTest suites and register CTest tests |
| `ENABLE_ASAN` | `OFF` | Build with MSVC AddressSanitizer |
| `BINK_VERSION` | `1.0.0.0` | DLL file/product version in `a.b.c.d` form |
| `BINK_ORIG_DLL` | empty | Path to the original `binkw32_1.0q.dll` |
| `BINK_REQUIRE_ORIG_DLL` | `OFF` | Fail configure if the original DLL is missing |
| `BINK_FFMPEG_EXE` / `BINK_FFMPEG_DIR` | auto-detect | FFmpeg executable for cross-checks |
| `BINK_REQUIRE_FFMPEG` | `OFF` | Fail configure if FFmpeg is missing |
| `BUILD_LIBFUZZER` | `OFF` | Build the clang-cl libFuzzer container harness |

## Install

Replace the original `binkw32.dll` in the game folder with this
`binkw32.dll`. The DLL uses the static CRT and does not need VCRUNTIME140 or
`api-ms-win-crt-*`. Copy `binkw32.pdb` too if you want readable crash dumps or
coverage attribution (see `docs/crash-dumps.md` for WER LocalDumps). Optional configuration and logging work is done through
`binkw32.ini` beside the DLL (see below).

## Tests

CTest drives all tests. With `BUILD_TESTS=ON` (default) from `build\`:

```powershell
ctest -C Release --output-on-failure
```

There are six GTest executables, each in its own process because waveOut,
DirectSound, DirectDraw and the Bink sound system latch process-wide state:

| Binary | What it covers |
|---|---|
| `openbinkw32_tests` | 472 GTest cases (415 `TEST`, 57 `TEST_F`) compiled from the sources directly. Container, bitstream, Huffman, VLC, video decoder, blit, RDFT, audio, golden frames/PCM, config and scale-switch tests. |
| `openbinkw32_apitests` | Public API through `LoadLibraryA` + `GetProcAddress`, exports, waveOut output, Miles loader with the fake `MSS32.DLL`. |
| `openbinkw32_realtests` | Live DirectSound and DirectDraw devices; skips on machines without usable devices. |
| `openbinkw32_nolat` | Miles loader against `MSS32.DLL` without `_AIL_digital_latency@4`: 64 ms fallback and scripted `memAlloc` failures. |
| `openbinkw32_csrace` | First-touch race on the audio critical section (`BinkSetSoundOnOff` from several threads). |
| `openbinkw32_miles` | Real `.bik` through the fake `MSS32.DLL`: decoded PCM reaches `_AIL_load_sample_buffer`, including an 8-bit track. |

Two harness tools are also registered with CTest when the fixtures exist:

- `test_dll_api` loads `binkw32.dll`, resolves exports by name and ordinal, and
  opens a `.bik` file.
- `test_bink_player` decodes a short frame window from a real `.bik` through
  the DLL.

CTest also registers `audio_correctness` checks (API and internal PCM digests),
including both tracks of the real `red_alert_movie.bik` fixture,
`audio_crosscheck_*` against committed golden PCM, `make_audio_fixtures_*`
generator checks, the generated `multitrack_fixture` check, and FFmpeg
`audio_vs_ffmpeg_*` checks when FFmpeg is available. With FFmpeg, Python 3,
the committed test movies and `BINK_ORIG_DLL`, CTest registers 37 tests;
`audio_diff_yuri_movie` and `cmp8_goto_keyframe` are the 2 tests that need
the original DLL. The audio checks verify both the
public track path and the internal decoder path, including bit-exact golden
PCM and FNV-1a digests for the large real files.

### AddressSanitizer

MSVC ASan (`/fsanitize=address`) is supported for a separate build. It catches
out-of-bounds accesses, use-after-free and overlapping `memcpy`; `/GL` and
`/LTCG` are disabled in that build and the ASan runtime is copied next to the
test executables automatically:

```powershell
cmake -B build-asan -G "Visual Studio 17 2022" -A Win32 -DENABLE_ASAN=ON
cmake --build build-asan --config Release
ctest --test-dir build-asan -C Release --output-on-failure `
  -R "^(openbinkw32_tests|openbinkw32_apitests|openbinkw32_realtests|openbinkw32_nolat|openbinkw32_csrace)$"
```

Under ASan the two `HugeHeight*` tests are skipped because a 32-bit process
cannot reserve their multi-gigabyte shadow-memory requests. LeakSanitizer
(`detect_leaks`) is not supported by MSVC ASan on Win32; leaks are checked by
allocation counters in the tests (`g_alloc_live`, `g_wave_alloc_live`) and by
the Dr. Memory `leak-check` CI job (see `docs/leak-check.md`).

`tools\ci.ps1` runs the Release phase and the ASan gate locally:

```powershell
.\tools\ci.ps1 -SkipAsan                 # Release build + full CTest
.\tools\ci.ps1                          # Release + ASan phases
.\tools\ci.ps1 -Asan                     # ASan gate only
.\tools\ci.ps1 -Generator "Visual Studio 17 2022"
```

### Audio and golden checks

`tools/compare/audio_correctness.c` checks the decoder three ways:

- `--api` follows the public API (`BinkOpenTrack` + `BinkGetTrackData`) and
  hashes the PCM an application receives. It only sees tracks that pass the
  `0x8000` open gate, so DCT tracks are rejected there.
- `--internal` walks the container's audio packets and calls the internal
  decoder directly, hashing every decoded sample. This is the only path for
  DCT tracks.
- `--dump OUT.pcm` writes interleaved s16le PCM (only with `--internal` and
  `--track N`).

Committed `tests/golden/*.pcm` files are byte-for-byte reference output from
the original DLL (or derived from coefficients for synthetic fixtures).
`AudioGolden.*` verifies the synthetic fixtures; `AudioGoldenRealContent.*`
pins FNV-1a digests, sample counts, rates, channel counts and transform kinds
for `yuri_movie.bik`.

### Differential checks against the original DLL

`cmp8` compares frames, dirty rects and stat slots byte-for-byte against the
original 1.0q DLL. On passing fixtures it must print `checked 1657 combos,
0 failed` (448 static combos, 600 multiframe, 609 from-memory). `audio_diff`
compares decoded PCM track-by-track and must report bit-exact output.
`tools/compare/frame_dump.c` and `frame_oracle.py` compare frames against
FFmpeg.

Usage:

```powershell
cmake --build build --config Release --target cmp8 audio_diff
.\build\Release\audio_diff.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
.\build\Release\cmp8.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
```

Known `cmp8` exceptions (`bik_gray_flag.bik`, `bik_rdft_dc.bik`,
`bik_dct_dc.bik`) are documented in `docs/audit_tasks.md`; they come from the
original DLL reading uninitialized memory or crashing during probing, not from
our decoder. `tools/compare/run_corpus.sh` runs `cmp8` across a directory of
files. `tools/compare/make_multitrack_fixture.py` builds a 2-track fixture from
`third-party/yuri_movie.bik`: the real stereo 48000 Hz track plus a distinct mono
44100 Hz RDFT track. `tests/multitrack_fixture.cmake` runs it in CTest and
checks that both tracks decode with different metadata and PCM.
`tests/fixtures/red_alert_movie.bik` is a real 2-track `BIKi` recording
(2843 frames, 48000 Hz stereo and 24000 Hz mono tracks). `audio_internal_multitrack` and
`audio_api_multitrack` pin both tracks, `MultiTrackRealFixture` checks the
container metadata, and `MultiTrackSeekMatchesSequential` checks forward and
backward `BinkGoto` seeks against sequential video and both PCM tracks.

## Workflows

| Workflow | Trigger | What it does |
|---|---|---|
| `.github/workflows/ci.yml` | Push to `master`, pull request | Build Release with pinned FFmpeg 7.1 and run full CTest (`build-test`); Release ASan build and tests (`asan`); clang-cl libFuzzer container run (`libfuzzer`); Debug fuzz smoke on committed fixtures (`fuzz-smoke`); Dr. Memory leak check of open/close (`leak-check`). |
| `.github/workflows/oracle.yml` | Push, PR, weekly Monday 03:00 UTC, manual | With `BINK_ORIG_DLL_URL`: builds `cmp8`/`audio_diff` and runs the three oracle CTest tests on push/PR. On schedule and manual runs it also runs `cmp8` and `audio_diff` over `third-party/*.bik`, `tests/fixtures/bik_alpha_real.bik`, `tests/fixtures/red_alert_movie.bik`, the generated 2-track fixture, and `.bik` files from an optional zip at `BINK_CORPUS_URL`. Logs are uploaded as `parity-results`. Without the secret it skips green. |
| `.github/workflows/perf.yml` | Weekly Monday 03:00 UTC, manual | Benchmarks `bench_decode` on `third-party/yuri_movie.bik` (252 frames, surface 10) and fails below 50 fps. |
| `.github/workflows/fuzz-campaign.yml` | Weekly Sunday 04:00 UTC, manual | Builds Release with ASan and runs 2000 container iterations, 200000 bitstream iterations, 200000 Huffman iterations, 50 audio-coefficient iterations and 100 audio-decode iterations. The log is uploaded as `fuzz-campaign` (`fuzz-logs/campaign.log`). |
| `.github/workflows/release.yml` | Manual `workflow_dispatch` | Takes a required `tag` and optional `version` in `a.b.c.d` form (default derived from tag digits, e.g. `v1.2.3` → `1.2.3.0`). Builds the Win32 Release DLL, checks the version resource, writes SHA-256 for DLL and PDB, uploads the `binkw32-<tag>` artifact and publishes a GitHub Release with `binkw32.dll`, `binkw32.pdb` and `checksums.txt`. |

Secrets and variables for optional workflows:

- `BINK_ORIG_DLL_URL` — URL of the original DLL (for private release assets use
  the API asset URL). Optional: `BINK_ORIG_DLL_SHA256`, `BINK_ORIG_DLL_TOKEN`
  (defaults to `GITHUB_TOKEN`).
- `BINK_CORPUS_URL` — optional URL of a zip archive with extra `.bik` files for
  the weekly oracle corpus. Optional: `BINK_CORPUS_SHA256`, `BINK_CORPUS_TOKEN`.
- `FUZZ_ASAN` repository variable — set to `1` to make the CI fuzz-smoke job
  build with ASan.

The repository is public. GitHub Actions usage for public repositories is free
within GitHub's published limits. See GitHub's Actions billing documentation
for current limits and rates.

## Configuration and logging

`binkw32.ini` is read from the folder containing the DLL. The `[openbinkw32]`
section accepts:

| Key | Default | Notes |
|---|---|---|
| `deblocking` | `0` | Non-zero enables the deblocking filter. |
| `deblock_passes` | `2` | Clamped to 1–3. |
| `deblock_thresh` | `12` | Clamped to 4–20; higher is stronger. |
| `blit_mode` | `10q` | `10q` = original 1.0q conversion; `27g` = 2.7g conversion with dither tables. |
| `simd` | `auto` | `auto`, `off`, `sse2`, `sse41` or `avx2`. |
| `log` | `0` | `1` enables `bink.log`; `BINK_LOG=1` enables it too. |

Logging is off by default because the original DLL
writes no log and logging adds overhead (~124 `fprintf` sites). When enabled,
`bink.log` is written next to the executable (falling back to the working
directory).

## Performance

`tools/bench/bench_decode.c` measures maximum-speed decode (and optional blit)
throughput for any `binkw32` build. Numbers on an Intel Core i3-10100 / Windows
10, MSVC 19.44 Release:

| File | openbinkw32 decode-only | original 1.0q decode-only | openbinkw32 decode+blit | original 1.0q decode+blit |
|---|---:|---:|---:|---:|
| `bik_gray_flag.bik` (1920x820) | 65.8 fps | 65.6 fps | 64.9 fps | 32.8 fps |
| `yuri_movie.bik` (1920x1080) | 75.6 fps | 75.8 fps | 74.6 fps | 39.7 fps |

These are indicative measurements, not a benchmark suite; details and
reproduction commands are in `docs/benchmarks.md`. The CI performance gate
requires at least 50 fps on `yuri_movie.bik`. `tests/fixtures/ra2.bik`
(939 frames, 540x960) is the small fixture for quick checks.

## Project structure

```
include/                 Public API and module headers
src/                     DLL implementation (C11 + MASM RDFT kernels)
  binkw32.c              Remaining API and shared state
  bink_lifecycle.c       DLL entry, BinkOpen/BinkOpenWithOptions, BinkClose
  bink_container.c       .bik header, track table and frame offsets
  bink_video.c           Frame entry, planes, gray fallback
  bink_video_decoder.c   Video decoder: DCT/IDCT, motion, Huffman/VLC
  bink_blit.c            YUV→RGB blit, scaling, dither
  bink_deblock.c         Deblocking filter
  bink_pacing.c          Pacing, frame skipping, timer
  bink_audio.c           Audio decoder (DCT/RDFT)
  bink_audio_state.c     Per-handle audio state
  bink_audio_pending.c   Pending audio ring buffer
  bink_audio_device.c    waveOut, DirectSound, Miles output
  bink_bitstream.c       Bitstream reader
  bink_huffman.c         Huffman decoding
  bink_vlc.c             Variable-length codes
  bink_rdft.c            RDFT (and MASM kernels bitrv2, cftb1st, cft_old,
                         rftbsub, rftfsub)
  bink_ddraw.c           DirectDraw and BinkBuffer
  bink_thread.c          Background IO thread
  bink_cs.c              Audio critical section
  bink_timer.c           RADTimerRead
  bink_config.c          binkw32.ini reader
  bink_error.c           Error API
  bink_info.c            Summary/info API
  bink_memory.c          Allocator and logging
  bink_stubs.c           Low-level API and stubs
  exports.def            83 DLL exports
  version_info.rc.in     Version resource template (generated by CMake)
tests/                   GTest suites, fixtures, golden PCM, CTest scripts
tools/                   Harness, comparison, fuzzing, benchmark, coverage tools
third-party/             Optional game samples (see THIRD_PARTY_NOTICES.md)
docs/                    ABI, architecture, module map, clean-room, benchmarks,
                         FPU precision, audit tasks, leak check, crash dumps
```

`third-party/yuri_movie.bik`
is a user-provided sample. Rights remain with its owner.
See `THIRD_PARTY_NOTICES.md`.
`docs/clean-room.md` lists third-party reference material and the clean-room
method.

## License

MIT — see `LICENSE`. Third-party material keeps its own terms; details and
contribution rules are in `docs/clean-room.md` and `CONTRIBUTING.md`.
