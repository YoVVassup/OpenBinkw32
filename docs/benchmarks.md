# Decode benchmarks

`bench_decode` measures maximum-speed decode and blit throughput for one DLL.
It does not call `BinkWait`, so the result is throughput, not playback rate.

## Build

```powershell
cmake --build build --config Release --target bench_decode
```

## Run

```powershell
build\Release\bench_decode.exe build\bin\Release\binkw32.dll tests\fixtures\bik_gray_flag.bik 300 10
build\Release\bench_decode.exe "$env:BINK_ORIG_DLL" tests\fixtures\bik_gray_flag.bik 300 10

# Fast check on the small fixture:
build/Release/bench_decode.exe build/bin/Release/binkw32.dll tests/fixtures/ra2.bik 100 10

```

Arguments:

- `dll` — DLL under test.
- `file.bik` — input file.
- `frames` — frame limit. Default: all frames.
- `surface` — `10` = 565 (default), `9` = 555, `11` = 655, `1`/`2` = 24bpp,
  `3..6` = 32bpp, `7..14` = 16bpp formats, `0` = decode only (no blit).
  Surface `15` (YV12) is not supported by this benchmark tool.
- `--nothreadedio` — optional flag; adds `BINKNOTHREADEDIO` so no
  background IO thread runs and `BinkDoFrame` has no `Sleep(1)` pacing wait.
- `--dx N`, `--dy N` — non-negative destination offsets passed to
  `BinkCopyToBuffer`; the buffer is sized for the offset rows and columns.
- `--dirty` — call `BinkGetRects` after every decoded frame. Measures dirty
  rect calculation together with the masked blit.
- `--alpha` — add `BINKALPHA` to the `BinkOpen` flags. Use it with an alpha
  file and an alpha surface, for example `bik_alpha_multiframe.bik` and
  surface `5` (`BINKSURFACE32A`).

  `bik_alpha_multiframe.bik` is a synthetic fixture, not a real multi-frame
  recording: it is 60 copies of the one real alpha frame in
  `bik_alpha_real.bik`, each marked as a keyframe.
  `tools/compare/make_alpha_multiframe.py` builds it. No real multi-frame
  Bink 1 file with an alpha plane was available to add. The unit test
  `BinkContainer.AlphaMultiframeDecodesAllFrames` checks that all 60 frames
  decode and give the same RGBA output as the real single frame.
- `--tracks` — open every audio track and call `BinkGetTrackData` for each
  track on every frame. Use it with a multi-track file, for example
  `red_alert_movie.bik`.
- `--goto` — call `BinkGoto` before each frame with targets `1, 4, 7, 10, ...`
  (1-based, full seek with catch-up). Covers forward catch-up and backward
  keyframe seeks.

`BinkCopyToBuffer` returns `0` when it copies a frame. A non-zero return means
the frame was skipped and no blit happened. The benchmark prints an error and
exits non-zero in that case, so a skipped frame cannot pass as a valid result.

The `video=` line includes `dx`, `dy`, `dirty`, `alpha`, `tracks` and `goto`.
To compare surfaces, offsets and modes,
run a matrix and compare `fps` and `median_ms` for the same file and frame
count, for example:

```bash
for spec in "0 0 0" "9 0 0" "10 0 0" "11 0 0" "10 7 5"; do
  set -- $spec
  build/Release/bench_decode.exe build/bin/Release/binkw32.dll \
    third-party/yuri_movie.bik 60 "$1" --dx "$2" --dy "$3"
done
```

The last line is machine-readable:

```text
RESULT fps=... wall_ms=... file_MBps=... out_MBps=... median_ms=... p95_ms=... min_ms=...
```

`file_MBps` uses the compressed file size. `out_MBps` uses decoded output size;
it is `0.00` for `surface=0`. Run each DLL in its own process. The original DLL
keeps state between decodes.

## Compare all three

```bash
tools/bench/run_bench.sh --runs 3
```

`--runs N` runs each tool N times and prints the run with the median fps.
N must be odd; the default is 3.

Optional environment variables:

- `BINK_ORIG_DLL` — path to `binkw32_1.0q.dll`.
- FFmpeg is used when `ffmpeg` is on `PATH`; otherwise that step is skipped.

When FFmpeg runs, the script prints one machine-readable line:

```text
RESULT source=ffmpeg frames=... wall_ms=... fps=... file_MBps=...
```

## Results

Three runs per tool per row, same fixtures and frame limits. The table shows
the median. Decode-only rows use `surface=0`; the `+blit` rows use
`surface=10` (565).

Measured on 2026-12-11:

- CPU: Intel Core i3-10100, 4 cores / 8 threads, 3.60 GHz.
- OS: Windows 10 Enterprise 22H2, build 19045.
- Build: MSVC 19.44.35227, Win32 (x86), Release.
- FFmpeg: `N-129786-g3166f4523b-20261210`, win64 LGPL shared.

Reproduce the decode-only rows with:

```bash
tools/bench/run_bench.sh --runs 3 build/Release/bench_decode.exe tests/fixtures/bik_gray_flag.bik 30 0
tools/bench/run_bench.sh --runs 3 build/Release/bench_decode.exe third-party/yuri_movie.bik 252 0
```

Use `10` instead of `0` for the `+blit` rows.

## Fast fixture

`tests/fixtures/ra2.bik` is 540x960 and has 939 frames. It is the small
fixture for quick checks. Sample result:

```
file=tests/fixtures/ra2.bik size=9361924 bytes
video=540x960 frames=939 surface=10
RESULT fps=65.95 wall_ms=14238.1 file_MBps=0.63 out_MBps=0.00 median_ms=15.706 p95_ms=16.247 min_ms=0.392
```

Decode only (no blit, `surface=0`):

| File | Size | Frames | openbinkw32 | original 1.0q | FFmpeg (no blit) |
|---|---:|---:|---:|---:|---:|
| `bik_gray_flag.bik` (1920x820) | 132 MiB | 300 | 65.8 fps | 65.6 fps | not measured |
| `yuri_movie.bik` (1920x1080) | 64.6 MiB | 252 | 75.6 fps | 75.8 fps | not measured |

Decode + blit (`surface=10`, 565):

| File | Size | Frames | openbinkw32 | original 1.0q |
|---|---:|---:|---:|---:|
| `bik_gray_flag.bik` (1920x820) | 132 MiB | 300 | 64.9 fps | 32.8 fps |
| `yuri_movie.bik` (1920x1080) | 64.6 MiB | 252 | 74.6 fps | 39.7 fps |

FFmpeg decoded 29 of 30 frames from `bik_gray_flag.bik`. Its `fps` value uses
the real decoded count. The FFmpeg gray runs took 10-12 ms, so that `fps` is
approximate. The gray result still varies between runs; the median only
reduces the noise. These numbers are indicative, not a benchmark suite.

A trial `libbinkdec` build measured about 754 fps on gray and 509 fps on
`yuri_movie.bik`. It is not in the table: it is an old FFmpeg port and needs an
external build.

## Notes

- The audio path is included in all three. RDFT cost is part of the total
  decode time.
- FFmpeg writes to `-f null` and does no blit. Use `surface=0` for a direct
  comparison with its `fps` and `file_MBps`.
- FFmpeg timing includes input open and demux. `bench_decode` starts its timer
  after `BinkOpen`.
- FFmpeg can decode fewer frames than requested when the stream is truncated
  or reports an error. The printed `frames` value is the actual count.
- The FFmpeg step exits with an error when it decodes zero video frames.
- Use the same file, frame count, surface and CPU state for a fair comparison.
- Do not use malformed fixtures for performance numbers. They can crash the
  original DLL.

## Allocation profile

`alloc_profile` measures one `BinkOpen`/decode/`BinkClose` cycle of one
fixture. It hooks the DLL allocator through `RADSetMemory` and reports the
number, sizes, lifetimes and peak live memory of the recorded allocations.

```powershell
cmake --build build --config Release --target alloc_profile
build\Release\alloc_profile.exe build\bin\Release\binkw32.dll tests\fixtures\bik_gray_flag.bik 10
```

Usage: `alloc_profile <dll> <file.bik> [frames]` (default frames: 10).

Reported fields:

- `total`, and the per-phase table (`open`, `decode`, `close`) with allocation
  and free calls and bytes;
- `live` after open, after decode and after close, plus `peak` live blocks and
  bytes;
- `staging`: the direct `VirtualAlloc` staging buffer, with its committed
  bytes; it is included in the totals and in `peak`;
- allocation size min/median/p90/max and buckets;
- lifetimes by birth and death phase, including the frame lifetime of
  decode-time allocations;
- per-frame decode allocation/free churn and the most frequent decode sizes;
- a `RESULT` line with the main numbers for comparisons.

`RADSetMemory` covers `bink_malloc`, `bink_free` and, with the hook set, the
plane/bundle allocations that normally use `VirtualAlloc`. The streaming
staging buffer from `bink_stage_alloc` calls `VirtualAlloc` directly, so the
tool patches the DLL's `VirtualAlloc`/`VirtualFree` import entries and counts
it at its committed size (page-rounded). The `staging` line reports that part
separately; its bytes are included in the totals, lifetimes, size buckets and
peak memory. The tool replaces the allocator, so the reported sizes and
lifetimes came from the hook path, not from the CRT heap internals; use it to
spot allocation churn and long-lived blocks, not as a direct fragmentation
counter.

## Hot-path benchmark

`bench_hotpaths` measures three hot paths:

- `deblock_plane` on synthetic 1920x1080 Y and 960x540 U/V planes with the
  default configuration (`deblock_passes=2`, `deblock_thresh=12`).
- `bink_audio_decode` directly against the library sources on the real audio
  packets of every track in a `.bik` file. Packets are loaded once; timing
  covers decode calls only.
- Audio through the DLL public API: `BinkOpenTrack`, `BinkDoFrame`,
  `BinkGetTrackData` and `BinkNextFrame` over 252 frames. This result includes
  video decode, file I/O and API overhead, so it reflects the DLL's own LTO
  and code generation.

Build and run:

```powershell
cmake --build build --config Release --target bench_hotpaths
build\Release\bench_hotpaths.exe third-party\yuri_movie.bik build\bin\Release\binkw32.dll
build\Release\bench_hotpaths.exe tests\fixtures\red_alert_movie.bik build\bin\Release\binkw32.dll
build\Release\bench_hotpaths.exe third-party\yuri_movie.bik "$env:BINK_ORIG_DLL"
```

Usage: `bench_hotpaths <file.bik> <binkw32.dll>`. The tool runs 100 deblock
frames, 20 static decode passes per audio track, and one DLL API pass over 252
frames. The numeric fields of each `RESULT` line are stable for comparisons:
`us_per_frame` for deblocking, and `ms_per_pass` / `realtime_x` for audio
(`hotpath=audio_dll` points include video decode in `ms`).

### Baseline

Measured on 2026-12-17 on the same machine as the tables above: Intel Core
i3-10100, Windows 10 Enterprise 22H2, MSVC 19.44, Win32 Release. Each value is
the median of 3 runs; treat them as a reference for spotting a large
regression after a refactor, not as a strict gate.

| Hot path | Input | Decoded per pass | Time | Throughput |
|---|---|---|---:|---:|
| `deblock` (Y+U+V, passes=2, thresh=12) | synthetic 1080p | 1 frame | 2.5 ms | ~400 fps |
| audio static, track 0, 48000 Hz stereo RDFT | `yuri_movie.bik` | 1490 packets, 2,895,360 samples/ch | 137.6 ms | ~21.0 Msample/s, ~438x realtime |
| audio static, track 0, 48000 Hz stereo RDFT | `red_alert_movie.bik` | 2352 packets, 4,550,400 samples/ch | 202.1 ms | ~22.5 Msample/s, ~469x realtime |
| audio static, track 1, 24000 Hz mono RDFT | `red_alert_movie.bik` | 2352 packets, 2,275,200 samples/ch | 22.7 ms | ~100 Msample/s, ~4181x realtime |
| `audio_dll` (video+audio), track 0 | `yuri_movie.bik` | 252 frames, 437,760 samples/ch | 3332.2 ms | ~131.4 ksamples/s, 2.7x realtime |
| `audio_dll` (video+audio), track 0 | `red_alert_movie.bik` | 252 frames, 437,760 samples/ch | 3706.7 ms | ~118.1 ksamples/s, 2.5x realtime |
| `audio_dll` (video+audio), track 1 | `red_alert_movie.bik` | 252 frames, 218,880 samples/ch | 3706.7 ms | ~59.0 ksamples/s, 2.5x realtime |

For `red_alert_movie.bik`, the two `audio_dll` rows share one timed frame
loop. The `realtime_x` value for those rows is relative to the file's sample
rate, not a standalone audio-only speed.

### Original 1.0q comparison

The `audio_dll` pass was also run against `binkw32_1.0q.dll` with the same
files, 252 frames and `BINKNOSKIP`. Median of 3 runs on 2026-12-17, same machine:

| File | Track | openbinkw32 | original 1.0q |
|---|---:|---:|---:|
| `yuri_movie.bik` | 0 | 3332.2 ms, ~131.4 ksamples/s | 3328.2 ms, ~131.5 ksamples/s |
| `red_alert_movie.bik` | 0 | 3706.7 ms, ~118.1 ksamples/s | 3706.8 ms, ~118.1 ksamples/s |
| `red_alert_movie.bik` | 1 | 3706.7 ms, ~59.0 ksamples/s | 3706.8 ms, ~59.0 ksamples/s |

The difference is below 0.2% on both files. This pass includes video decode, file
I/O and API calls, so it checks the full public frame path; the static `audio`
rows above remain the audio-only reference.

## Deblock share of full decode (2026-12-22)

Measured on the same Intel Core i3-10100 / Windows 10 machine with the Win32
Release build, `third-party/yuri_movie.bik`, 252 frames, AVX2 horizontal and
vertical deblock paths active (`simd=auto`, `deblocking=1`, default passes=2,
thresh=12). Each run used a copy of `binkw32.dll` with its own `binkw32.ini`
and was repeated 3 times; medians below.

- `bench_hotpaths` `hotpath=deblock` (synthetic 1080p Y+U+V): 0.874 ms/frame
  (runs: 0.964, 0.830, 0.874 ms).
- `bench_decode` (standard, threaded IO, surface 10): deblocking=0 median
  3344.0 ms / 75.36 fps; deblocking=1 median 3420.1 ms / 73.68 fps. The wall
  delta is 0.302 ms/frame (2.3%). Most frames include a `Sleep(1)` pacing wait,
  so this wall delta does not show the pure deblock cost.
- To remove the pacing wait, run `bench_decode` with `--nothreadedio`
  (`BINKNOSKIP | BINKNOTHREADEDIO`) and use per-frame `median_ms`:
  ```bash
  build/Release/bench_decode.exe <dll-with-deblocking-ini> third-party/yuri_movie.bik 252 0 --nothreadedio
  build/Release/bench_decode.exe <dll-with-deblocking-ini> third-party/yuri_movie.bik 252 10 --nothreadedio
  ```
  - surface 0 (decode only): 1.742 ms with deblocking off, 3.054 ms on; delta
    1.312 ms/frame, 43.0% of the deblocking-on frame.
  - surface 10 (decode + 565 blit): 4.449 ms off, 5.511 ms on; delta
    1.062 ms/frame, 19.3% of the deblocking-on frame.

The on/off delta covers the full-plane Y/U/V copy in `BinkDoFrame` plus the
deblock pass. Standalone deblock is 0.874 ms, so the copy and surrounding
overhead are about 0.2-0.4 ms per frame.

When deblocking is enabled it is still a significant part of frame time. The
full-plane copy is a large piece of its remaining cost, so deblock/copy remains
a secondary optimization target for `deblocking=1`. When deblocking is off
(the default), the filter has no cost, and default decode time belongs to
bitstream, Huffman/VLC, motion compensation and IDCT; that is the next primary
focus for default decode.

## Default decode path profile before blit and copy changes (2026-12-24)

Measured on 2026-12-24 on the same Intel Core i3-10100 / Windows 10 machine
with the Win32 Release build, `third-party/yuri_movie.bik`, 252 frames,
deblocking off (default), AVX2 enabled, `--nothreadedio`. The profile used
Windows Performance Recorder CPU sampling (`wpr -start CPU -filemode`) and
`xperf -i <trace> -symbols -a profile -detail`. To attribute code that
`bink_decode_plane` normally inlines, a temporary build marked `copy_block8`,
`bink_huff_value` and `read_residue` as `BINK_NOINLINE`; that source change was
reverted and the normal DLL was rebuilt after the capture. Noinline call
overhead makes the `copy_block8` and Huffman shares slightly high; use the
shares to rank targets, not as exact limits.

Samples: 5,255 for surface 10 (4 runs, decode + 565 blit, 46.90% in
`blit_row_565_tbl`) and 3,726 for surface 0 (6 runs, decode only). The
profiling build itself ran slower, so ms values are scaled to the normal
Release build median of 5 runs: surface 10 = 4.636 ms/frame (213.9 fps),
surface 0 = 1.766 ms/frame (557.6 fps). Percentages are of total sampled CPU
time in the process.

Category mapping:

- **Bitstream**: `read_*` bundle, block-type, color, motion, DCT and residue
  readers plus `bink_bs_read_bits`/`bink_bs_read_bit`, excluding Huffman decode.
- **Huffman/VLC**: `bink_huff_value` (LUT fast path), `bink_huff_slow`,
  `read_tree`.
- **Motion compensation**: `copy_block8`, `scale_block`.
- **IDCT**: `bink_idct_xf/add/put_avx2`, scalar stubs, `unquantize_dct_coeffs`.
- **Blit**: all `blit_*` and `bink_blit_*` functions (surface 10 only).
- **Other decode**: rest of `binkw32.dll`: `bink_decode_plane` body (block
  dispatch, fills, patterns), `memset`/`memcpy`, audio, unnamed code.
- **Other/system**: OS and driver time sampled in the process (ntoskrnl, ntdll,
  file system, drivers).

| Category | Decode only (surface 0) | ms/frame | Decode + 565 blit (surface 10) | ms/frame |
|---|---:|---:|---:|---:|
| Bitstream | 20.37% | 0.360 | 9.23% | 0.428 |
| Huffman/VLC | 11.13% | 0.197 | 5.25% | 0.243 |
| Motion compensation | 35.96% | 0.635 | 14.61% | 0.677 |
| IDCT | 3.57% | 0.063 | 1.85% | 0.086 |
| Blit | 0% | 0 | 56.24% | 2.607 |
| Other decode | 20.33% | 0.359 | 8.62% | 0.400 |
| Other/system | 8.02% | 0.142 | 3.93% | 0.182 |
| Audio | 0.62% | 0.011 | 0.29% | 0.013 |

Main functions (share of total sampled CPU time):

| Function | Decode only | Decode + blit |
|---|---:|---:|
| `copy_block8` | 35.85% | 14.49% |
| `bink_decode_plane` body | 17.57% | 7.28% |
| `read_dct_coeffs` | 12.01% | 5.55% |
| `bink_huff_value` | 7.64% | 3.69% |
| `read_colors` | 2.18% | 0.95% |
| `bink_bs_read_bits` | 1.66% | 0.72% |
| `read_motion_values` | 1.53% | 0.49% |
| `memset` (in DLL) | 1.21% | 0.59% |
| `bink_idct_xf_avx2` | 0.99% | 0.44% |
| `unquantize_dct_coeffs` | 0.94% | 0.40% |
| `bink_idct_add_avx2` | 0.83% | 0.54% |
| `bink_idct_put_avx2` | 0.65% | 0.30% |
| `bink_huff_slow` | 3.38% | 1.43% |
| `read_block_types` | 0.86% | 0.49% |
| `read_channel_coeffs` | 0.85% | 0.42% |
| `blit_row_565_tbl` | n/a | 46.90% |
| `blit_row_565_avx2` | n/a | 4.70% |
| `blit_yuv_to_rgb565` | n/a | 3.44% |
| `blit_uv_row` | n/a | 0.51% |
| `bink_blit_masked_cells` | n/a | 0.42% |
| `blit_dispatch` | n/a | 0.19% |

`read_residue` had no samples at this resolution, and `read_runs`/
`read_patterns` were each below 0.25%.

Findings:

- Without blit, motion compensation is the largest part: `copy_block8` is
  35.9% of decode-only time (about 0.64 ms/frame). It copies 8x8 blocks with
  SSE2 8-byte row stores. This is the top decode target.
- Bitstream parsing is next at 20.4% (about 0.36 ms/frame). `read_dct_coeffs`
  alone is 12.0% (0.21 ms/frame).
- The remaining `bink_decode_plane` body is 17.6% (about 0.31 ms/frame). It
  holds block dispatch, fills and the pattern/residue path.
- Huffman/VLC is 11.1% (about 0.20 ms/frame). The LUT fast path is 7.6% and the
  slow path 3.4%.
- IDCT is only 3.6% (about 0.06 ms/frame); the AVX2 paths already carry it.
- With a 565 blit (surface 10), blit is 56.2% (about 2.6 ms/frame), while the
  whole decode is about 43.8% (about 2.0 ms/frame). Almost all blit time is
  `blit_row_565_tbl` (46.9%, about 2.2 ms/frame). `bink_blit_to_buffer` sends
  clean dirty-map cells to `bink_blit_masked_cells`, which calls
  `blit_row_565_avx2` per 16x16 cell; the AVX2 row function falls back to the
  scalar table when `x0 != 0`, and cell x offsets are multiples of 16. So the
  masked path pays the scalar row conversion on almost every cell.
  `bink_blit_masked_cells` itself is only 0.42%.

The default decode path has no deblock cost, so motion compensation and
bitstream are the primary targets. For blit-inclusive throughput, the masked
565 blit fallback is the largest cost by far.

## Masked 565 blit AVX2 fix (2026-12-24)

The profile above showed `blit_row_565_tbl` at 46.9% of total frame time.
Cause: the masked blit path calls `blit_dispatch` per dirty 16x16 cell with
`rx = cx * 16`, so `blit_yuv_to_rgb565` passes `x0 = x + rx > 0` to the row
function. Both `blit_row_565_avx2` and `blit_row_565_sse2` fell back to the
scalar `blit_row_565_tbl` whenever `x0 != 0`, so most masked cells used the
table path.

Fix: `blit_row_565_avx2` and `blit_row_565_sse2` now accept `x0 >= 0` and shift
`dstLine` by `x0` before the SIMD loop. Negative `x0` (clipped row) still uses
the scalar path, which skips destination columns before 0. The other row
functions (16bpp formats, 24 and 32bpp) still use the scalar fallback for
`x0 != 0`. The tables, rounding and output pixels are unchanged.

Correctness: new test `BinkBlit.Row565PositiveOffsetMatchesScalar` compares
`blit_row_565_tbl`, `blit_row_565_sse2` and `blit_row_565_avx2` for
`x0 = 1, 7, 16, 37`, widths 1..33, color and grayscale, and checks that words
outside `[x0, x0 + width)` are untouched. `BinkBlit.*`, `GoldenFramesTest.*`
and `ScaleSwitch.*` all pass (62 tests).

Measured with `bench_decode` on the same machine and build setup as the
profile: `third-party/yuri_movie.bik`, 252 frames, surface 10, `--nothreadedio`,
deblocking off (default), AVX2. Baseline and fixed DLLs were run interleaved
in 5 pairs with the same `bench_decode.exe`; medians below.

| DLL | median_ms | wall_ms | fps | p95_ms |
|---|---:|---:|---:|---:|
| Baseline (old fallback) | 4.935 | 1277.1 | 197.31 | 9.905 |
| Fixed (AVX2 masked path) | 3.094 | 780.2 | 322.98 | 5.923 |
| Change | -1.841 ms (-37.3%) | -496.9 ms (-38.9%) | +63.7% | -3.982 ms |

Run ranges: baseline median_ms 4.440-5.071, fixed 3.040-3.546; baseline wall_ms
1178.1-1335.4, fixed 755.4-871.4.

Surface 0 (decode only, no blit) does not use this path; 3 runs with the fixed
DLL gave median_ms 2.046 and 593.9 ms wall (424.4 fps).

## Motion-copy optimization (2026-12-24)

Profile context: the default decode profile above had `copy_block8` at 35.85%
of decode-only CPU samples (`yuri_movie.bik`, 252 frames, surface 0,
`--nothreadedio`, deblocking off, AVX2). The copy cost was about 0.5 ms/frame:
a temporary no-op `copy_block8` build cut decode-only median from about
1.83 ms to 1.30 ms; a store-only build took 1.51 ms, so source loads dominated.
The function already compiles to `vmovq` load/store pairs. Micro-variants
(load-all-then-store, next-line prefetch, AVX2 cached stores, non-temporal
stores) gave no clear win or were not worth the extra code.

Call counts (temporary counters, 252 frames): 10,786,350 copies = 42,803 per
frame. Split: SKIP 9,856,662 (91.4%), MOTION 745,175, INTER 184,513, RESIDUE 0.
A single 8x8 copy is optimal, but almost all calls are sequential SKIP blocks.

Change (`src/bink_video_decoder.c`): in the `BINK_SKIP` case, check the next
8 block-type bytes with one 64-bit compare (bounded by the bundle end,
`min(cur_dec, data_end)`). Only when all 8 are SKIP (a run of at least 9
blocks) call the out-of-line `copy_skip_blocks`, which scans the run once and
copies it with one `memcpy` per row (`copy_skip_run`, width = blocks * 8).
`copy_skip_blocks` stops the run at the row end (`bw`), so no row-width test is
needed in the check. Shorter runs and single SKIP blocks keep the inline
`copy_block8` path. To keep the check cheap on short runs, it runs only at a
run start: when `bx > 0` and the previous block-type byte in the same row
(`p[-2]`) is SKIP, the check is skipped. `bx == 0` always checks, because
block-type bytes continue across rows in one bundle and a run can cross a row
boundary.
MOTION, RESIDUE and INTER paths are unchanged. The bytes written are the same
as one `copy_block8` per block.

Checks: `GoldenFramesTest.*`, `VideoDecoder.*`, `ScaleSwitch.*` and `BinkBlit.*`
ran 102 tests, 102 passed, 1 skipped (pre-existing skip in
`DecodePlaneRunPatternOverrunClampsToLastByte`). `golden_hash` on
`yuri_movie.bik`, 252 frames, surface 10, gave the same hash for the baseline
and the new DLL: `0xFEF074918C6211ED`.

Performance: `bench_decode` on `third-party/yuri_movie.bik`, 252 frames,
`--nothreadedio`, deblocking off, AVX2; baseline and new DLLs run interleaved,
order shuffled each round, in 8 pairs per mode. Medians below.

| Mode | DLL | median_ms | wall_ms | fps |
|---|---|---:|---:|---:|
| surface 0 (decode only) | baseline | 1.757 | 439.5 | 573.28 |
| surface 0 (decode only) | new | 1.609 | 402.4 | 626.22 |
| surface 0 change | | -8.5% | -8.5% | +9.2% |
| surface 10 (decode + 565 blit) | baseline | 3.040 | 734.4 | 343.16 |
| surface 10 (decode + 565 blit) | new | 2.894 | 700.1 | 360.08 |
| surface 10 change | | -4.8% | -4.7% | +4.9% |

The remaining copy cost is the real memory traffic of reading the previous
plane and writing the current plane. Surface 10 gain is smaller in median_ms
because blit dominates that mode.

## Non-skip copy profile and fixture checks (2026-12-24)

Profile of the remaining copy calls outside skip runs: `yuri_movie.bik`, 252
frames, surface 0, `--nothreadedio`, deblocking off, AVX2. Temporary noinline
wrappers replaced the `copy_block8` calls at the BINK_MOTION, BINK_RESIDUE and
BINK_INTER sites; the 4-run WPR CPU traces (20 runs total, about 7,075
samples) were summed. The motion wrapper had a distinct marker so identical
code folding could not merge it into the other wrappers.

- MOTION copy: 3.84% of decode-only samples (about 0.06 ms/frame), 745,175
  calls = 2,957 per frame (6.9% of all copy calls).
- INTER copy: 0.77% of decode-only samples (about 0.01 ms/frame), 184,513
  calls = 732 per frame (1.7% of all copy calls).
- RESIDUE copy: 0 calls.
- Total copy outside skip runs: about 4.6% of decode-only CPU (about 0.07
  ms/frame at the 1.609 ms/frame median above). Skip-run copy is now 17.1%
  (`memcpy` 15.75% + `copy_skip_blocks` 1.36%), so non-skip copies are about
  21% of the remaining copy cost. Per-call cost is about 21 ns motion and
  17 ns inter; the samples are budgeted from a 1 kHz CPU sampler, so the
  INTER share has the larger relative range.

Fixture regression check: the first all-runs version (batch every run of 2+
blocks with `memcpy`) reduced yuri decode time but slowed the other fixtures:
shuffled A/B runs at 120 frames, surface 0 gave `bik_gray_flag.bik` median
2.208 -> 2.332 ms (+5.6%) and `red_alert_movie.bik` 1.800 -> 1.850 ms (+2.8%).
Cause: gray_flag averages only 3.4 skip blocks per run (4,020 runs/frame), so
8 `memcpy` calls per short run cost more than the per-block 8-byte copies;
red_alert has 16,288 skip blocks/frame but many short runs too. The long-run
check above (batch only runs of 9+ blocks; short runs keep inline
`copy_block8`) removes most of that cost.

Run-start check follow-up: the first run-start check used only `p[-2] ==
BINK_SKIP` to skip the check. This lost part of the yuri gain: block-type
bytes continue across rows in one bundle, so a SKIP run that crosses a row
boundary looked like a run interior at the new row (`bx == 0`). Adding the
`bx == 0` exception fixed this.

Simplified check and remaining overhead: the lookahead itself costs about
1-3% wall time on red_alert and gray_flag, where skip runs are short (section
above: gray_flag averages 3.4 blocks per run). Changes were tested to remove
or reduce it:

- Fewer bounds conditions: the `bx + 8 < bw` row-width test was removed.
  `copy_skip_blocks` already stops the run at `bw`, and the bundle end limit
  keeps the 8-byte load in bounds. This left one end limit (`min(cur_dec,
  data_end)`) and one `run` result. The check is now
  `(bx == 0 || p[-2] != BINK_SKIP) && p + 8 <= end` plus the 8-byte compare.
  Paired gray_flag A/B: surface 0 about +0.5-1% wall against baseline (was
  about +2%), surface 10 about -0.5% to -2.5% wall (was about +1-2%). Kept.
- Single-byte early-out: test `p[0] == BINK_SKIP` before the 8-byte compare,
  so single-block skip runs skip the 64-bit load. Mixed result: gray_flag
  surface 0 got worse (about +2% wall), surface 10 was about -1.8% wall.
  Dropped; it adds one condition without a clear win.
- Counter instead of lookahead: count consecutive SKIP blocks in the row and
  batch only when the count reaches 9. This removes the per-run-start loads
  and bounds tests. It was not faster: paired median wall time against the
  baseline was +1.7% (red_alert surface 0), +0.8% (red_alert surface 10),
  +3.5% (gray_flag surface 0) and +1.0% (gray_flag surface 10). Extra state in
  the hot loop costs as much as the lookahead; the counter variant was
dropped.

So the remaining overhead is the lookahead check at the start of each short
skip run. Removing it needs either a scan pass over block types or extra
state in the block loop, and the tested alternatives cost as much or more.
The check stays, because removing it loses the yuri gain (about 6-10% wall).

Final A/B check (baseline git-HEAD decoder vs final DLL): 120 frames each
(252 for yuri), `--nothreadedio`, deblocking off, AVX2, `bench_decode`,
shuffled order, 16 pairs per fixture/surface (10 for yuri). Medians and
paired median of the per-round change:

| Fixture | Surface | baseline median_ms | new median_ms | baseline wall_ms | new wall_ms | dMedian | dWall | paired dWall |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ra2.bik | 0 | 0.542 | 0.522 | 79.2 | 77.8 | -3.5% | -1.8% | -1.5% |
| ra2.bik | 10 | 0.843 | 0.813 | 126.3 | 117.7 | -3.5% | -6.9% | -2.6% |
| red_alert_movie.bik | 0 | 1.874 | 1.867 | 240.8 | 253.1 | -0.4% | +5.1% | +2.0% |
| red_alert_movie.bik | 10 | 2.639 | 2.667 | 345.5 | 347.4 | +1.1% | +0.5% | +3.8% |
| bik_gray_flag.bik | 0 | 2.242 | 2.263 | 293.4 | 295.2 | +0.9% | +0.6% | +1.4% |
| bik_gray_flag.bik | 10 | 4.824 | 4.771 | 610.2 | 596.6 | -1.1% | -2.2% | -2.5% |
| yuri_movie.bik | 0 | 1.921 | 1.694 | 479.1 | 430.0 | -11.8% | -10.2% | -10.5% |
| yuri_movie.bik | 10 | 3.236 | 2.986 | 797.0 | 742.4 | -7.7% | -6.9% | -6.5% |

Result: yuri keeps its gain (about -7% to -10% wall), ra2 is faster, and
gray_flag surface 10 is now faster than baseline (about -2% wall) with
surface 0 at about +0.5-1% wall. red_alert was mixed in this run (+2-4%
paired wall), while an earlier 24-pair run gave about -1% wall on surface 0
and +0.5% on surface 10; the machine had a run-to-run wall spread of about
0.5-3% during these tests. Overall the gray_flag residual is reduced from
about 1-3% to about 0-1%, and the rest of the tradeoff for the yuri gain is
small.

## Skip-run copy optimization attempts (2026-12-24)

The profile above puts skip-run copy at 25.8% of decode-only CPU time
(`memcpy` 24.38% + `copy_skip_blocks` 1.40%, about 0.44 ms/frame at the
1.720 ms/frame median). `copy_skip_run` does 8 rows of `memcpy` per run,
width = blocks * 8. Three changes were tested against that baseline, all with
identical output hashes:

- Manual AVX2 cached copy (32-byte unaligned load/store, 16-byte and 8-byte
tail) in `copy_skip_run`: slower than the CRT `memcpy` (about +2% to +3%
wall on yuri). The CRT already uses AVX2/ERMS with better tuning. Dropped.
- Non-temporal AVX2 stores (`_mm256_stream_si256`) for runs of at least 128
bytes: crashed because the destination rows are not 32-byte aligned and the
stream intrinsic requires alignment. Not pursued further; adding alignment
handling would add per-row overhead.
- Word-wise run scan in `copy_skip_blocks` (8 bytes at a time, then byte tail)
instead of one byte at a time: no measurable change (within about 1% wall).
Dropped to keep the code small.

Conclusion: the CRT `memcpy` is the best tested option for `copy_skip_run`,
and the byte scan in `copy_skip_blocks` is cheap enough. No code change from
this attempt; output hashes are unchanged.

Correctness: `golden_hash` gave identical hashes for the baseline and new DLL
on all checked cases: ra2.bik surface 10/3 (120 frames), red_alert_movie.bik
surface 10/3 (120 frames), bik_gray_flag.bik surface 10/3 (120 frames), and
yuri_movie.bik surface 10/3 (120 frames). Earlier 60/252-frame runs gave the
same hashes as the baseline, including ra2.bik 565
`0xDEEAA4E0B786AC54` / 32-bit `0x374E829E3C7CE845` and yuri_movie.bik 565
`0xFEF074918C6211ED` / 32-bit `0x1D9C475033A70875`. `GoldenFramesTest.*`,
`VideoDecoder.*`, `ScaleSwitch.*` and `BinkBlit.*` ran 102 tests: 102 passed,
1 skipped (pre-existing skip in `DecodePlaneRunPatternOverrunClampsToLastByte`).

## Default decode path profile after blit and copy changes (2026-12-24)

Measured after the masked 565 blit fix and the skip-run copy change, on the
same Intel Core i3-10100 / Windows 10 machine with the Win32 Release build,
`third-party/yuri_movie.bik`, 252 frames, deblocking off (default), AVX2
enabled, `--nothreadedio`. Profile method is the same as the earlier section:
Windows Performance Recorder CPU sampling (`wpr -start CPU -filemode`) and
`xperf -i <trace> -symbols -a profile -detail`. A temporary build marked
`copy_block8`, `bink_huff_value` and `read_residue` as `BINK_NOINLINE`; that
source change was reverted and the normal DLL was rebuilt after the capture.
Noinline call overhead makes those shares slightly high; use the shares to
rank targets, not as exact limits.

Samples: 4,522 for surface 10 (3 traces, 6 runs, decode + 565 blit) and 3,858
for surface 0 (4 traces, 8 runs, decode only). Percentages are of total sampled
CPU time in the process. ms values scale the shares to the normal Release
build median of 5 runs: surface 10 = 2.896 ms/frame (about 345 fps), surface 0
= 1.720 ms/frame (about 581 fps). Some traces were lost to ETW buffer drops
(xperf exit 112); only successful traces were summed.

Category mapping:

- **Bitstream**: `read_*` bundle, block-type, color, motion, DCT and residue
  readers plus `bink_bs_read_bits`/`bink_bs_read_bit` and `bs_getbits`,
  excluding Huffman decode.
- **Huffman/VLC**: `bink_huff_value` (LUT fast path), `bink_huff_slow`,
  `read_tree`.
- **Motion compensation / copy**: `copy_block8`, `copy_skip_blocks`,
  `scale_block`, and `memcpy` (the skip-run copy now uses `memcpy`).
- **IDCT**: `bink_idct_xf/add/put_avx2`, scalar stubs, `unquantize_dct_coeffs`.
- **Blit**: all `blit_*` and `bink_blit_*` functions (surface 10 only).
- **Other decode**: rest of `binkw32.dll`: `bink_decode_plane` body (block
  dispatch, fills, patterns), `memset`, unnamed code.
- **Other/system**: OS and driver time sampled in the process.
- **Audio**: `bink_audio_decode`, `bink_publish_track_pcm`,
  `audio_state_ensure_track`, `bink_audio_service`.

| Category | Decode only (surface 0) | ms/frame | Decode + 565 blit (surface 10) | ms/frame |
|---|---:|---:|---:|---:|
| Bitstream | 27.21% | 0.468 | 16.04% | 0.464 |
| Huffman/VLC | 13.81% | 0.238 | 9.04% | 0.262 |
| Motion compensation / copy | 34.07% | 0.586 | 18.49% | 0.535 |
| IDCT | 4.53% | 0.078 | 2.99% | 0.087 |
| Blit | 0% | 0 | 40.29% | 1.167 |
| Other decode | 11.54% | 0.198 | 7.85% | 0.227 |
| Other/system | 7.89% | 0.136 | 4.87% | 0.141 |
| Audio | 0.96% | 0.016 | 0.44% | 0.013 |

Main functions (share of total sampled CPU time):

| Function | Decode only | Decode + blit |
|---|---:|---:|
| `memcpy` (in DLL) | 24.38% | 13.05% |
| `read_dct_coeffs` | 16.89% | 9.71% |
| `bink_huff_value` | 9.43% | 5.59% |
| `bink_decode_plane` body | 8.74% | 5.75% |
| `copy_block8` | 8.24% | 4.65% |
| `bink_huff_slow` | 4.20% | 3.32% |
| `read_colors` | 2.60% | 1.37% |
| `bink_bs_read_bits` | 1.84% | 1.30% |
| `read_motion_values` | 1.68% | 1.28% |
| `memset` (in DLL) | 1.40% | 0.90% |
| `copy_skip_blocks` | 1.40% | 0.71% |
| `bink_idct_add_avx2` | 1.35% | 0.75% |
| `read_block_types` | 1.32% | 0.57% |
| `unquantize_dct_coeffs` | 1.14% | 0.88% |
| `bink_idct_xf_avx2` | 1.11% | 0.75% |
| `read_channel_coeffs` | 0.81% | 0.66% |
| `read_dcs` | 0.70% | 0.62% |
| `bink_idct_put_avx2` | 0.70% | 0.42% |
| `read_bundle` | 0.62% | 0.31% |
| `read_tree` | 0.18% | 0.13% |
| `scale_block` | 0.05% | 0.09% |
| `blit_row_565_avx2` | n/a | 33.50% |
| `blit_yuv_to_rgb565` | n/a | 5.28% |
| `blit_uv_row` | n/a | 0.73% |
| `bink_blit_masked_cells` | n/a | 0.44% |
| `blit_dispatch` | n/a | 0.22% |
| `blit_get_565_row` | n/a | 0.07% |

`read_residue` had no samples, and `read_runs`/`read_patterns` were each
below 0.25%.

Findings:

- With 565 blit (surface 10), blit is 40.3% (1.17 ms/frame), down from 56.2%
  (2.61 ms/frame) before the masked-cell fix. `blit_row_565_avx2` is 33.5%
  (about 0.97 ms/frame) and `blit_yuv_to_rgb565` is 5.3% (about 0.15
  ms/frame); `blit_row_565_tbl` has no samples. The decode part is now 59.7%
  of surface-10 time (about 1.73 ms/frame).
- Decode-only time is 1.720 ms/frame. Copy is still the largest category:
  34.1% (0.586 ms/frame). The skip-run path dominates it: `memcpy` 24.4% plus
  `copy_skip_blocks` 1.4% = 25.8% (about 0.44 ms/frame). `copy_block8` is 8.2%
  (about 0.14 ms/frame) and covers motion/inter blocks and SKIP runs shorter
  than 9 blocks.
- Bitstream is 27.2% (0.468 ms/frame). `read_dct_coeffs` alone is 16.9%
  (about 0.29 ms/frame).
- Huffman/VLC is 13.8% (0.238 ms/frame): fast path 9.4%, slow path 4.2%.
- The rest of the `bink_decode_plane` body is 8.7% (about 0.15 ms/frame),
  down from 17.6% before skip-run batching.
- IDCT is 4.5% (0.078 ms/frame); the AVX2 paths carry almost all of it.
- Audio is 1.0% (0.016 ms/frame); other/system is 7.9% (0.136 ms/frame).

The default decode path has no deblock cost. After the blit and skip-run copy
changes, the top decode target is the wide skip-run copy (`memcpy` plus
`copy_skip_blocks`, 25.8% of decode-only time), then bitstream parsing (27.2%,
mostly `read_dct_coeffs`) and the Huffman LUT (9.4%). Motion and inter
`copy_block8` calls are about 4.6% of decode-only time from the wrapper
profile above; the rest of `copy_block8` is short SKIP runs.

## Performance gate (CI)

A separate performance gate lives in `.github/workflows/perf.yml`. It runs on
`workflow_dispatch` and on a weekly schedule. It builds `bench_decode`, runs it
on `third-party/yuri_movie.bik` (252 frames, surface 10) and fails if the
measured fps is below the documented threshold of 50 fps. The workflow
also runs a 9-row `bench_decode` matrix: surfaces `0`, `9`, `10`, `11`, and
`10` with `dx=7, dy=5` on `yuri_movie.bik`; `10` with `--dirty` and `10` with
`--goto --nothreadedio` with 240 frames on `yuri_movie.bik`; surface `5` with
`--alpha --nothreadedio` on `bik_alpha_multiframe.bik`; and surface `10` with
`--tracks --nothreadedio` with 240 frames on `red_alert_movie.bik`. The alpha,
`--goto` and `--tracks` rows use `--nothreadedio` because the background IO
thread wait (`Sleep(1)`, about 15 ms on Windows) made their medians jump
between CI runs (45.8 vs 9.0 ms for `--goto`, 15.5 vs 3.0 ms for `--tracks`).
The `--goto` and `--tracks` rows also use 240 frames instead of 60 to make
their medians steadier. Together, 240 frames and `--nothreadedio` reduce the
spread: they remove the `Sleep(1)` wait and make the sample longer. Local runs
with these settings gave 1.74-2.53 ms for `--goto` and 2.92-3.11 ms for
`--tracks`; the 100% `median_ms` tolerance covers that spread.
Those two rows still need a new CI run to confirm their spread on the runner.
It fails if any row has no `RESULT` line, or if a row is missing or unexpected.
The matrix results
are saved as `bench-matrix-baseline.json` with actions/cache, and the next run
compares each row's `median_ms` and `p95_ms` with the saved previous run.
A row fails when a value rises by more than its tolerance in
`tools/bench/matrix_limits.json`: `percent` of the previous value or
`floor_ms`, whichever is larger. The current defaults are 100% or 0.5 ms for
`median_ms` and 60% or 20 ms for `p95_ms`. The `median_ms` floor is sized from
two CI runs: rows based at 0.14-0.62 ms varied by up to 0.34 ms, so 0.5 ms
covers that noise while a 10x jump still fails. A new row without a previous value
passes and is saved. The baseline is saved only when the matrix step passes,
so a failed run does not hide a regression. A restore miss or restore error does
not fail the job: the matrix records a new baseline. A save error does fail the
job, so a lost baseline is visible instead of only a warning. Perf runs on the same branch are
serialized so two runs cannot overwrite each other's baseline in the cache.
Update the row list in the JSON file when the matrix rows change. The same
workflow runs `bench_hotpaths` on `third-party/yuri_movie.bik` and logs the
hot-path numbers; it has no pass/fail threshold.

## Bitstream parsing optimization (2026-12-24)

Profile context: the decode-only profile above has bitstream parsing at 27.2%
(0.468 ms/frame). `read_dct_coeffs` is the largest reader at 16.9%
(about 0.29 ms/frame). The other readers are smaller: `read_colors` 2.6%,
`read_motion_values` 1.7%, `read_block_types` 1.3%, `bink_bs_read_bits` 1.7%,
`read_channel_coeffs` 0.9%, `read_runs`/`read_patterns` below 0.25%.

The bit reader uses a 32-bit accumulator (`BINKBITSTREAM.bits`) refilled
4 bytes at a time. The DCT reader keeps its own 32-bit accumulator
(`_dctBits`) and syncs with the bit reader only on refill.

Attempts:

- 64-bit accumulator: changed `BINKBITSTREAM.bits` to 64 bits and refilled
  8 bytes at a time in `bink_bs_read_bit`, `bink_bs_read_bits`, the Huffman
  fast/slow paths and the DCT reader. Hashes stayed bit-exact. Measured with
  `bench_decode` on `third-party/yuri_movie.bik`, 252 frames, `--nothreadedio`,
  deblocking off, AVX2, 10 interleaved pairs: decode-only wall time went
  from 400.3 ms to 434.4 ms (+8.0%). The larger accumulator added cost to
  the hot DCT and Huffman paths, so this change was rejected. The 32-bit
  accumulator remains.
- DCT `totalBitsRead` tracking: considered removing the `_dctTotal`
  increments and the final sync in `read_dct_coeffs`. This is debug-only
  data used by `bink_bs_bits_read` for log messages. A/B on yuri (8 pairs)
  showed no clear change (decode-only wall -0.1% to +1.9%). The tracking was
  kept to preserve log accuracy.
Result: no measurable speedup was found in bitstream parsing, and no source
change was kept. The decode-only wall time stays at about 1.60 ms/frame on
yuri (about 626 fps) with the skip-run copy change in place. The 32-bit bit
reader and the DCT accumulator remain unchanged.

Golden hashes after the change: `third-party/yuri_movie.bik` surface 10
`0xFEF074918C6211ED`, surface 3 `0x1D9C475033A70875`; `bik_gray_flag.bik`
surface 10 `0x71D71110EDE775FC`, surface 3 `0x11B719B04D240299`. These
match the baseline DLL. Tests passed (102 passed, 1 pre-existing skipped).

## Huffman/VLC optimization (2026-12-24)

Profile context: the decode-only profile above has Huffman/VLC at 13.8%
(0.238 ms/frame): fast path 9.4%, slow path 4.2%. `bink_huff_value` is the
hot function. It uses a 7-bit (128-entry) LUT built in `read_tree`.

Attempts:

- Fast path: store the LUT entry index once and read `val` and `bits` from
  that entry instead of indexing `tree->lut` twice. The mask is already
  limited by `maxbits` (at most 7), so `idx & 127` is not needed.
- Slow path: `maxbits` is at most 7, so the extra window byte needs at most
  one byte from the buffer. The multi-byte assembly loop was replaced by one
  byte load.

Hashes stayed bit-exact. Measured with `bench_decode` on
`third-party/yuri_movie.bik`, 252 frames, `--nothreadedio`, deblocking off,
AVX2, 10 interleaved pairs: decode-only wall time moved from 397.1 ms to
397.1 ms on surface 0 and from 696.4 ms to 694.6 ms on surface 10
(about -0.5%). The change is kept because it is simpler and does not hurt,
but it is not a measurable speedup.

Golden hashes after the change: `third-party/yuri_movie.bik` surface 10
`0xFEF074918C6211ED`, surface 3 `0x1D9C475033A70875`; `bik_gray_flag.bik`
surface 10 `0x71D71110EDE775FC`, surface 3 `0x11B719B04D240299`. These
match the baseline DLL.

## Step 0 profile and microbenchmarks (2026-12-29)

Step 0 of the optimization and quality roadmap. Profiling method is the same as
in the earlier sections: Windows Performance Recorder CPU sampling
(`wpr -start CPU -filemode`) plus
`xperf -i <trace> -symbols -a profile -detail`. VTune is not installed in this
environment, so WPR/xperf is used as the Windows CPU sampling profiler.

`tools/prof/run_profile.sh <file.bik> <frames> <surface> [runs] [prefix]` runs
`bench_decode --nothreadedio` N times under one WPR capture, exports the trace
with local symbols (`_NT_SYMBOL_PATH` = the DLL/PDB folder,
`_NT_SYMCACHE_PATH` = a scratch folder) and prints the category table from
`tools/prof/summarize_xperf.py`. Categories map the sampled functions of
`binkw32.dll`:

- **bink_huffman**: `read_tree`, `bink_huff_value`, `bink_huff_slow`
- **bink_video_decoder**: `read_*`, `copy_block8`, `copy_skip_blocks`,
  `scale_block`, `bink_decode_plane`, `bink_idct_*`, `unquantize_dct_coeffs`,
  `bink_video_decoder*`, `bink_do_frame*`, and DLL `memcpy`/`memset`
- **bink_blit**: `blit_*`, `bink_blit_*`
- **bink_rdft**: `*rdft*`, `bitrv2`, `cft*`, `rftf*`, `rftb*`, `makewt`,
  `makect`
- **bink_audio**: other `bink_audio*`, `bink_publish_track_pcm`, `*pcm*`
- **other_binkw32**: remaining unnamed/small functions in the DLL
- **system**: OS and driver samples in the process

Run matrix on the same machine as the earlier tables (Intel Core i3-10100,
Windows 10 Enterprise 22H2, Win32 Release, AVX2 enabled, deblocking off):

| File | Resolution | Frames | Surface | Runs | Samples |
|---|---|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 1920x1080 | 252 | 0 (decode) | 3 | 1,865,510 |
| `third-party/yuri_movie.bik` | 1920x1080 | 252 | 10 (+565 blit) | 2 | 2,413,132 |
| `tests/fixtures/ra2.bik` | 540x960 | 939 | 0 (decode) | 1 | 853,144 |
| `tests/fixtures/ra2.bik` | 540x960 | 240 | 10 (+565 blit) | 2 | 1,004,872 |
| `tests/fixtures/red_alert_movie.bik` | 1278x720 | 480 | 0 (decode) | 1 | 1,075,093 |
| `tests/fixtures/red_alert_movie.bik` | 1278x720 | 480 | 10 (+565 blit) | 1 | 1,534,660 |

Note on resolutions: exact 640x480 and 800x600 real RA2/YR clips are not in the
repository. The real RA2/YR fixtures available are `ra2.bik` (540x960) and
`red_alert_movie.bik` (1278x720); the low-resolution case is represented by
`ra2.bik`. Add 640x480/800x600 real clips to the corpus when available and
rerun `tools/prof/run_profile.sh`. Some WPR captures were dropped by ETW (lost
events, xperf exit 112) and were retried; the table lists only successful
traces.

Share of sampled CPU time in the `bench_decode.exe` process:

| Category | yuri decode | yuri +565 | ra2 decode | ra2 +565 | red_alert decode | red_alert +565 |
|---|---:|---:|---:|---:|---:|---:|
| bink_huffman | 3.48% | 1.99% | 1.52% | 0.50% | 3.17% | 1.68% |
| bink_video_decoder | 83.04% | 46.86% | 79.80% | 47.72% | 84.06% | 54.31% |
| bink_blit | 0% | 41.08% | 0% | 36.15% | 0% | 34.96% |
| bink_rdft | 0.05% | 0% | 0% | 0.11% | 0% | 0% |
| bink_audio | 0.38% | 0.17% | 0.59% | 0.10% | 0.56% | 0.33% |
| other_binkw32 | 3.44% | 2.36% | 5.30% | 3.38% | 4.84% | 3.51% |
| system | 9.62% | 7.55% | 12.79% | 12.05% | 7.38% | 5.22% |

Main functions (share of total sampled time in the process):

| Function | yuri decode | yuri +565 | ra2 decode | ra2 +565 | red_alert decode | red_alert +565 |
|---|---:|---:|---:|---:|---:|---:|
| `memcpy` (DLL) | 30.14% | 17.38% | 16.65% | 10.36% | 8.29% | 5.21% |
| `read_dct_coeffs` | 12.76% | 7.29% | 30.89% | 18.33% | 38.37% | 24.76% |
| `bink_decode_plane` body | 19.32% | 10.75% | 15.05% | 9.26% | 17.45% | 10.21% |
| `read_colors` | 6.17% | 3.90% | 1.03% | 0.70% | 1.95% | 1.36% |
| `bink_huff_slow` | 3.32% | 1.95% | 1.05% | <0.5% | 2.70% | 1.55% |
| `bink_idct_xf_avx2` | 1.07% | 0.46% | 2.91% | 0.80% | 1.77% | 1.43% |
| `bink_idct_add_avx2` | 1.56% | 0.46% | 2.11% | 0.99% | 1.58% | 1.43% |
| `bink_idct_put_avx2` | 0.38% | 0.46% | ≤0.47% | 0.40% | 0.93% | 0.79% |
| `blit_row_565_avx2` | n/a | 36.11% | n/a | 21.60% | n/a | 25.90% |
| `blit_row_565_tbl` | n/a | ≤0.33% | n/a | 11.56% | n/a | 4.63% |
| `blit_yuv_to_rgb565` | n/a | 3.93% | n/a | 2.09% | n/a | 3.58% |

Findings:

- Without blit, the video decoder is 79.8-84.1% of sampled time on all three files.
  Bitstream/DCT reading and the skip-run copy dominate: `read_dct_coeffs` is
  13% on yuri, 31% on ra2 and 38% on red_alert; DLL `memcpy` is 30% on yuri,
  17% on ra2 and 8% on red_alert. `bink_decode_plane` body (block dispatch,
  fills, patterns) is 15-19%.
- The smaller files have a different balance than 1080p: `read_dct_coeffs`
  and bitstream work grow relative to the skip-run copy. That matches the
  roadmap note that the 640x480 case has a higher per-frame overhead share.
  Profiling both resolutions is required.
- Huffman (`bink_huff_slow` plus inlined LUT work inside the readers) is
  1.5-3.5% of decode-only time. The slow path is the visible part; the fast LUT
  is inlined into `bink_decode_plane` and `read_dct_coeffs`.
- IDCT is small: the AVX2 IDCT kernels are about 3% on yuri, 4.3% on
  red_alert and 5.0-5.5% on ra2 decode-only.
- Blit is 35-41% of sampled time with surface 10 on all three files;
  `blit_row_565_avx2` carries most of it. For frames whose width is not a
  multiple of 16 (`ra2.bik` 540, `red_alert_movie.bik` 1278), the scalar
  `blit_row_565_tbl` still appears (11.56% on ra2 +565, 4.63% on red_alert
  +565) for the row tail. On 1920-wide yuri the tail is not in the top 25.
- Audio/RDFT is below 1% on every file and mode; `bink_rdft` is at most 0.11%
  of sampled time. Audio is not a priority target.

### Google Benchmark microbenchmarks

`tools/bench/bench_micro.cpp` adds Google Benchmark microbenchmarks for the
three kernels named in step 0: RGB565 blit row, 8x8 IDCT (put/add), and Huffman
symbol decode (`bink_huff_value` on `BinkTree.lut`). The target is off by
default because it fetches `google/benchmark` with FetchContent:

```powershell
cmake -S . -B build -A Win32 -DBINK_BUILD_MICROBENCH=ON
cmake --build build --config Release --target bench_micro
build\Release\bench_micro.exe --benchmark_min_time=0.3s
```

Results (one run of the same machine, `--benchmark_min_time=0.3s`; CPU time
per call and the benchmark's items/s counter; absolute values vary a few
percent between runs):

| Benchmark | CPU time | Rate |
|---|---:|---:|
| `BM_Blit565_Tbl/640` (row, 640 px) | 2.44 us | 262.1 M px/s |
| `BM_Blit565_Tbl/1920` (row, 1920 px) | 7.56 us | 254.1 M px/s |
| `BM_Blit565_SSE2/640` | 0.907 us | 705.8 M px/s |
| `BM_Blit565_SSE2/1920` | 2.67 us | 719.6 M px/s |
| `BM_Blit565_AVX2/640` | 0.471 us | 1.359 G px/s |
| `BM_Blit565_AVX2/1920` | 1.52 us | 1.266 G px/s |
| `BM_IdctPut_Scalar` (8x8) | 0.227 us | 4.41 M blocks/s |
| `BM_IdctAdd_Scalar` (8x8) | 0.233 us | 4.30 M blocks/s |
| `BM_IdctPut_SSE2` | 0.087 us | 11.47 M blocks/s |
| `BM_IdctAdd_SSE2` | 0.091 us | 11.03 M blocks/s |
| `BM_IdctPut_AVX2` | 0.042 us | 23.89 M blocks/s |
| `BM_IdctAdd_AVX2` | 0.044 us | 22.64 M blocks/s |
| `BM_HuffValue/0` (`bink_huff_value`, tree 0, maxbits 4) | 18.1 us / 4096 | 225.8 M symbols/s |
| `BM_HuffValue/13` (`bink_huff_value`, tree 13, maxbits 7) | 22.2 us / 4096 | 184.6 M symbols/s |

Microbenchmark notes:

- Blit AVX2 is about 5x the table row at both 640 and 1920 px (the scalar
  table is still used for row tails). SSE2 is about 2.7-2.8x the table.
- IDCT AVX2 is about 5.3x the scalar kernel; SSE2 is about 2.6x.
- `BM_HuffValue` measures the real hot Huffman fast path `bink_huff_value`
  with a `BinkTree.lut` built the same way as `read_tree` (128-entry combined
  LUT: symbol value + bit length per 7-bit peek). It decodes 4096 symbols from
  the 64 KB synthetic buffer through the wrapper, so the path includes the
  real `bink_huff_slow` refill when fewer than `maxbits` bits remain. The
  wrapper `bink_huff_value_wrapper` in `src/bink_video_decoder.c` is
  out-of-line, so the benchmark adds one call per symbol; the production path
  inlines `bink_huff_value` into the readers, and the profile attributes its
  time to `bink_decode_plane` and `read_dct_coeffs`. The argument is the VLC
  tree number: `0` (maxbits 4) and `13` (maxbits 7).
- These are kernel-level numbers on synthetic data, not full-frame results.
  Use them to compare kernel variants and to watch for regressions.

## Step 1 decode hot-path optimization (2026-12-29)

The step 0 profile puts the decode-only cost in three places: `read_dct_coeffs`
(12.8% on yuri, 30.9% on ra2, 38.4% on red_alert), the `bink_decode_plane`
body (15.1-19.3%), and the skip-run `memcpy` (30.1% on yuri, 16.7% on ra2,
8.3% on red_alert). Huffman fast-path work is inlined into the readers
(`read_colors` is 6.2% on yuri); `bink_huff_slow` is 1.1-3.3%.

Step 1 started with `read_dct_coeffs` and `bink_decode_plane`. Temporary
counters in `read_dct_coeffs` (not kept) showed why the DCT reader is
expensive on ra2/red_alert: on red_alert each call walks about 27 list entries,
reads about 64 bits (20 of them 4-coefficient flag bits), writes about 12
coefficients, and takes about 1000-1200 TSC cycles. Only about 2 of those bit
reads per call hit the out-of-line sync path, and most of the cost is the
data-dependent tree branches (mode switch, presence bits, 4-coefficient flags).

Kept changes:

- `bink_bs_read_bits` slow path consumes whole chunks of the accumulator and
  refills 4 bytes at a time instead of calling `bink_bs_read_bit` per bit.
  Bit order, `totalBitsRead` and the error flag are unchanged. The refill code
  is now one helper shared by `bink_bs_read_bit` and `bink_bs_read_bits`.
  Also `count == 32` with a full accumulator now goes through the bulk path
  instead of the old `1u << 32` fast path, which was undefined behavior on the
  fast path (`bs_getbit`/`bs_getbits`/DCT never ask for 32 bits).
- `DCT_BIT`/`DCT_BITS` inline the common mid-buffer refill: when the local
  accumulator is empty and the buffer has at least 4 bytes, they load one
  32-bit word and pull 1 or n bits from it. The old sync/call/load round trip
  is kept for partial buffers (tail) and errors.
- `bs_getbit`/`bs_getbits` (used by the bundle readers) also refill from a
  32-bit word when the accumulator cannot satisfy the read and the buffer has
  4 bytes left. This removes a call per bundle header and per slow flag read.
- `bink_decode_plane`: `FILL` 8x8 and SCALED `FILL` 16x16 use SSE2 broadcast
  stores; RAW copies 8-byte rows with SSE2 loads/stores; the `ublock` memset is
  skipped for sub-block types that overwrite all 64 bytes (kept for the default
  scale-a-zero-block case); `planeBase`/`planeBytes`/`7*stride` are computed
  once per plane instead of per MOTION/RESIDUE/INTER block; logging-only
  `bink_bs_bits_read` calls are gated on `g_binkLog`; dirty-map fields are
  hoisted out of the block loop.
- Restructured the `read_dct_coeffs` tree traversal:
  - The 4-coefficient flag loop (modes 0/2) now reads the flag bit, value bits
    and sign bit as one window in the accumulator and decodes/consumes it
    without a branch on the flag. When the window crosses the accumulator end,
    it refills from one 4-byte buffer word and applies the same state change as
    the reference `read_bit`/`read_bits` sequence (including the `flag == 1`
    case that consumes only one bit). Partial-buffer tails and errors keep the
    old branchy path.
  - Leaf values (mode 3) use the same combined magnitude+sign window decode
    with inline boundary refill.
  - `list` is now a padded buffer (`listbuf + 1`) so the branchless flag path
    can write an inactive slot at `list_start - 1`; `coef_idx` arrays are 65
    entries so the branchless speculative write stays in bounds.
- Local-accumulator Huffman fast path in `read_motion_values` and
  `read_block_types`: `BinkHuffAcc` mirrors `bits`/`bitCount`/`totalBits`/
  `error` in locals and decodes through `tree->lut`; crossing the accumulator
  end refills from one 4-byte buffer word with the same state change as
  `bink_huff_slow`, and partial-buffer tails/errors sync back to
  `bink_huff_value`. `read_motion_values` also reads the sign bit only for
  nonzero values without a branch (`v == 0` consumes no bit).
- Logging-only `bink_bs_bits_left` checks in `read_tree`, `read_block_types`,
  `read_colors`, `read_motion_values`, `read_runs`, `read_patterns`,
  `read_dct_coeffs`, the RUN sub-block path in `bink_decode_plane` and the
  SCALED RUN path are gated on `g_binkLog`.

Rejected attempts (all bit-exact, none kept):

- Combined magnitude+sign read in `read_dct_coeffs` (`DCT_BITS(bits+1)`
  instead of `DCT_BITS(bits)` + sign bit): DCT cycles got worse by 6.5-8%
  (red_alert 1014 -> 1096, ra2 1221 -> 1302, yuri 1048 -> 1116 per call).
- Replacing the 4-way `mode` switch in `read_dct_coeffs` with an if/else
  chain: full decode got 3-5% slower (red_alert +5.3%, ra2 +4.7%, yuri +3.0%).
- Refilling the DCT accumulator to 16 bits inside every `DCT_BIT`/`DCT_BITS`
  call: no gain and slightly slower on ra2/yuri, because the extra check on
  every bit read costs more than the saved tail calls.
- Inlined Huffman fast path in `read_colors` and `read_patterns` (local
  `BinkHuffAcc` with inline 4-byte refill, plus local `colLastVal`): neutral
  and it duplicated the refill logic, so it was dropped. Pinned A/B against the
  prior step 1 DLL: yuri 1000 surface 0 (20 pairs) -0.13%, yuri 252 surface 10
  (16 pairs) -0.50%, red_alert 480 surface 0 (16 pairs) -0.47%, ra2 939
  surface 0 (16 pairs) +0.10%. Isolated on yuri 1000 surface 0 (14 pairs):
  logging gates alone +0.23%, Huffman path alone -0.10%. In the yuri profile
  `read_colors` (5.66%) is latency-bound on the serial chain of two LUT loads
  per output byte; call and memory savings hide behind that chain. The
  logging-only `bink_bs_bits_left` gates were kept.
- Local-accumulator Huffman fast path in `read_runs` (using the same
  `BinkHuffAcc` helper as `read_motion_values`/`read_block_types`): neutral,
  dropped. Pinned A/B against the prior step 1 DLL: yuri 1000 surface 0 +0.11%
  (14 pairs), then -0.41% (20 pairs); red_alert 480 surface 0 -0.85% (14
  pairs), then -0.12% (24 pairs); ra2 939 surface 0 -0.21% (14 pairs); the
  signs changed between runs, so this is noise on a below-0.25% reader.
  `read_channel_coeffs` (audio) and `read_dcs` do not decode Huffman symbols
  (`read_channel_coeffs` reads fixed-width fields with `bink_bs_read_bits`,
  `read_dcs` with `bs_getbits`/`bs_getbit`), so there is no Huffman fast path
  to apply there.
- Local cached Huffman accumulator in the `read_colors` loop: neutral
  (yuri -0.5%, red_alert -0.2%, ra2 +0.1%).
- A 64-bit accumulator across the whole bitstream was already rejected in the
  `Bitstream parsing optimization (2026-12-24)` section (+8% wall on yuri).
  Two-level Huffman LUT is not needed here: the combined LUT already covers
  all codes because every tree has `maxbits <= 7`.

Final A/B against the baseline DLL (commit `2e1d6dd`), `bench_decode`,
`--nothreadedio`, deblocking off, AVX2, pinned to one CPU at high priority,
interleaved base/new pairs, median of paired `median_ms`:

| Fixture | Frames | Surface | Pairs | Baseline median_ms | New median_ms | dMedian |
|---|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 1000 | 0 | 12 | 1.976 | 1.917 | -2.91% |
| `tests/fixtures/red_alert_movie.bik` | 480 | 0 | 12 | 1.783 | 1.700 | -4.37% |
| `tests/fixtures/ra2.bik` | 939 | 0 | 12 | 0.520 | 0.501 | -3.65% |
| `third-party/yuri_movie.bik` | 252 | 10 | 10 | 2.851 | 2.772 | -1.93% |

Bit-exact: `golden_hash` gives unchanged hashes on `yuri_movie.bik`
surface 10 `0xFEF074918C6211ED` and surface 3 `0x1D9C475033A70875`,
`ra2.bik` surface 10 `0x4CF29974D5541D21` (and surface 3
`0xAA8BC7434BD98697`), `red_alert_movie.bik` surface 10
`0x76B2E14677A1F9BC`, and `bik_gray_flag.bik` surface 10 `0x9092B33D204D7171`.
`openbinkw32_tests` ran 393 tests: 391 passed, 2 pre-existing skips.

### Step 1 continuation: read_dct_coeffs tree traversal restructure

Pinned A/B against the prior step 1 DLL (same harness, `--nothreadedio`,
de-blocking off, AVX2, pinned CPU, interleaved pairs, 12 pairs):

| Fixture | Frames | Surface | Prior median_ms | New median_ms | dMedian |
|---|---:|---:|---:|---:|---:|
| `tests/fixtures/red_alert_movie.bik` | 480 | 0 | 1.712 | 1.659 | -3.23% |
| `tests/fixtures/ra2.bik` | 939 | 0 | 0.502 | 0.484 | -3.49% |
| `third-party/yuri_movie.bik` | 1000 | 0 | 1.980 | 1.964 | -0.73% |

A first version with the branchless 4-coefficient loop but no inline
boundary refill (calling `bink_bs_read_bits` on every accumulator crossing)
gave only -1.14% (red_alert), -0.39% (ra2), -0.13% (yuri); adding the inline
buffer-word refill gave the numbers above. `golden_hash` stayed unchanged on
all six cases; full `openbinkw32_tests` ran 393 tests: 391 passed, 2
pre-existing skips. The inlined Huffman fast path experiment in
`read_colors`/`read_patterns` was dropped as neutral (see rejected attempts),
but its logging-gate cleanup stays.

The yuri 500-frame surface 0 profile puts `bink_decode_plane` 22.06%,
`read_dct_coeffs` 20.95%, `memcpy` 18.62%, `read_colors` 5.66%,
`read_motion_values` 3.21%, `read_block_types` 2.93%, `bink_huff_slow` 2.48%.

### Step 1 continuation: read_motion_values/read_block_types fast path

Pinned A/B against the prior step 1 DLL (same harness, `--nothreadedio`,
de-blocking off, AVX2, pinned CPU, interleaved pairs):

| Fixture | Frames | Surface | Pairs | Prior median_ms | New median_ms | dMedian |
|---|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 1000 | 0 | 16 | 1.940 | 1.909 | -1.43% |
| `tests/fixtures/red_alert_movie.bik` | 480 | 0 | 16 | 1.647 | 1.633 | -0.64% |
| `tests/fixtures/ra2.bik` | 939 | 0 | 16 | 0.483 | 0.481 | -0.41% |
| `third-party/yuri_movie.bik` | 252 | 10 | 10 | 2.847 | 2.777 | +0.04% |

A first version with the local accumulator but without the inline crossing
refill (slow path synced and called `bink_huff_value`) gave yuri 1000 surface 0
-0.77% (12 pairs) and red_alert -0.27%, ra2 -0.21%; adding the inline 4-byte
refill gave another -0.89% yuri and -0.70% red_alert against that version.
These two readers together are about 6.1% of yuri profile samples
(`read_motion_values` 3.21%, `read_block_types` 2.93%), so -1.43% decode-only
is about a quarter of their cost. Surface 10 (decode + blit) is neutral within
the noise. The earlier `read_colors`/`read_patterns` attempt was dropped as
neutral; these readers have one symbol per value plus a sign bit or RLE branch,
so the local state and refill savings show up here.

Checks: `golden_hash` unchanged on all six cases; full `openbinkw32_tests` ran
393 tests: 391 passed, 2 pre-existing skips.

Remaining: the DCT traversal still pays for the presence-bit branch, the
4-way mode dispatch and the scans over zero list slots. `read_runs` stays on
`GET_HUFF` (local accumulator measured neutral); `read_colors`/`read_patterns`
were also dropped as neutral. Other decode targets from step 0 are the
skip-run `memcpy` and the IDCT kernels.

### Step 1 continuation: skip-run memcpy and IDCT kernels

Tried three small changes against the prior step 1 DLL, all bit-exact (`golden_hash` unchanged on all checked cases; focused tests 169 passed, 1 pre-existing skip):

- `copy_skip_blocks`: scan eight bytes at a time while they are all `BINK_SKIP` (zero), with a byte tail for the exact end. The old byte-by-byte scan is retained for the tail.
- `copy_skip_run`: when the plane stride equals the run width, copy the eight rows with one `memcpy` instead of eight calls. This only applies to full-row runs.
- IDCT AVX2: keep `temp[64]` 32-byte aligned and use aligned loads/stores for it in `bink_idct_col_avx2` and `bink_idct_rows_avx2`.

Pinned A/B against the prior step 1 DLL (`--nothreadedio`, deblocking off, AVX2, pinned CPU, interleaved pairs, 20 pairs for yuri/ra2):

| Fixture | Frames | Surface | Pairs | Prior median_ms | New median_ms | dMedian |
|---|---:|---:|---:|---:|---:|---:|
| tests/fixtures/red_alert_movie.bik | 480 | 0 | 12 | 1.699 | 1.696 | -0.33% |
| tests/fixtures/ra2.bik | 939 | 0 | 20 | 0.484 | 0.462 | -4.79% |
| third-party/yuri_movie.bik | 1000 | 0 | 20 | 1.885 | 1.868 | -0.57% |

The gain is concentrated on ra2; red_alert and yuri are within noise. `golden_hash` is unchanged on all checked cases and the focused test suite passes.

### Step 1 continuation: audio bitstream fast path

Profiled with `bench_hotpaths` on `third-party/yuri_movie.bik` and
`tests/fixtures/ra2.bik`. The largest isolated hot path was
`bink_audio_decode`: 154.348 ms/pass (yuri, 1490 packets) and 22.093 ms/pass
(ra2, 343 packets), versus 0.980 ms/frame and 0.878 ms/frame for deblocking.

Change: `read_channel_coeffs` and `get_float` now use audio-local inlined
fast paths for `bink_bs_read_bits` and `bink_bs_read_bit`. The fast paths
read directly from the 32-bit accumulator when enough bits are available and
fall back to the existing slow path on refill or error. No bit order or
accumulator state changed.

`bench_hotpaths` audio direct:

| File | Before ms/pass | After ms/pass | Change |
|---|---:|---:|---:|
| `third-party/yuri_movie.bik` | 154.348 | 116.356 | -24.6% |
| `tests/fixtures/ra2.bik` | 22.093 | 19.937 | -9.8% |

Pinned A/B with `bench_decode --nothreadedio --tracks`, one CPU, high
priority, 10 interleaved pairs (audio is a small share of a full frame):

| Fixture | Frames | Surface | Pairs | Baseline median_ms | New median_ms | dMedian |
|---|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 252 | 10 | 10 | 2.808 | 2.662 | -1.80% |
| `tests/fixtures/ra2.bik` | 100 | 10 | 10 | 0.743 | 0.727 | 0.00% |

Bit-exact: `AudioGolden` passed (3 tests), including
`AudioGoldenRealContent.YuriMovieTrack0`; `openbinkw32_tests` ran 393 tests:
391 passed, 2 pre-existing skips. `golden_hash` stayed unchanged on
`yuri_movie.bik` surface 10 and `ra2.bik` surface 10. `clang-tidy` on
`src/*.c` exited 0.

### Step 1 continuation: shared bitstream fast path (2026-12-30)

The audio-local `audio_bs_read_bits` and `audio_bs_read_bit` helpers moved to
shared inline helpers `bink_bs_read_bits_fast` and `bink_bs_read_bit_fast` in
`include/bink_bitstream.h`. All `src/` callers now use the shared helpers:
audio, Huffman, the DCT and residue readers, and the bitstream wrapper
functions. The slow `bink_bs_read_bits` and `bink_bs_read_bit` functions stay as
the fallback. No bit order or accumulator state changed.

Code size (Win32 Release DLL): the prior build with audio-local helpers was
343,552 bytes; the shared-helper build is 345,600 bytes (+2,048 bytes, +0.60%).
The HEAD build without the skip-copy change was 341,504 bytes.

Pinned A/B against the prior audio-local DLL (`bench_decode --nothreadedio`,
AVX2, one CPU at high priority, alternating pairs):

| Fixture | Frames | Surface | Pairs | Prior median_ms | Shared median_ms | dMedian |
|---|---:|---:|---:|---:|---:|---:|
| `tests/fixtures/ra2.bik` | 120 | 10 | 12 | 0.7795 | 0.7635 | -2.05% |
| `tests/fixtures/ra2.bik` | 120 | 0 | 12 | 0.512 | 0.503 | -1.76% |
| `third-party/yuri_movie.bik` | 252 | 10 | 10 | 2.9665 | 2.905 | -2.07% |

Audio static `bench_hotpaths`, two runs per DLL: `yuri_movie.bik` was
113.800/112.964 ms per pass with the audio-local helpers and 115.379/113.334 ms
with the shared helpers; `ra2.bik` was 20.740/22.289 ms and 20.180/19.770 ms.
These runs do not show a clear regression from sharing the helpers: `yuri_movie.bik`
was slightly slower with the shared helpers, and the `ra2.bik` results were mixed.

Correctness: `openbinkw32_tests` ran 393 tests: 391 passed, 2 pre-existing skips.
`golden_hash` on `ra2.bik` surface 10, 60 frames gave
`0xDEEAA4E0B786AC54` for both the prior and shared-helper DLLs.

Final verification: `clang-tidy` on `src/*.c` exited 0. The ASan fuzz modes with
the CI seeds also exited 0 with no sanitizer findings: `--fuzz-bits 500 0xB17F00D`,
`--fuzz-audio-coeffs 10 0xC0EF001`, and `--fuzz-audio-decode 5 0xB1A5`.

## Decode-plane block-loop cleanup (2026-12-30)

Profile on `third-party/yuri_movie.bik`, 252 frames, surface 0,
`--nothreadedio`, deblocking off, AVX2, normal Release DLL (WPR/xperf CPU
sampling): `bink_decode_plane` self time was 27.67% (the inlined
`copy_block8`/fills/pattern code and the block loop are included), `memcpy`
16.85%, `read_dct_coeffs` 13.52%, `read_colors` 6.90%. Temporary block
counters (removed) showed about 2.6 million block iterations for the run:
`SKIP` runs started 986,068 times, `MOTION` 745,175, `SCALED` 267,498,
`FILL` 231,556, `INTER` 184,513, `INTRA` 94,295, `RAW` 70,532 and `PATTERN`
24,715. Most of the body cost is per-block loop/branch work over short skip
runs and non-skip blocks.

Kept change (`src/bink_video_decoder.c`, two conditions in the block loop):

- Change the first non-skip flush test from `if (blk != BINK_SKIP) { ... }`
  to `if (!seenNonSkip && blk != BINK_SKIP) { ... }`. Pending deferred SKIP
  blocks only exist while `seenNonSkip` is false, and once it is true the
  flush cannot run again. After the first non-skip block, every block takes
  one `seenNonSkip` test instead of testing the block type, `pendCount` and
  storing `seenNonSkip = 1` again.
- Test the block type before the scaled sub-block position:
  `if (blk == BINK_SCALED && ((by & 1) || (bx & 1)))` instead of
  `if (((by & 1) || (bx & 1)) && blk == BINK_SCALED)`. Non-SCALED blocks no
  longer pay the row/column parity checks.

Pinned paired A/B against the prior DLL (`bench_decode`, `--nothreadedio`,
deblocking off, AVX2, one CPU, high priority, alternating base/new pairs):

| Fixture | Frames | Surface | Pairs | Baseline median_ms | New median_ms | dMedian | Paired median delta | New wins |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 500 | 0 | 24 | 1.9265 | 1.8695 | -2.96% | -0.0445 ms (-2.31%) | 22/24 |
| `tests/fixtures/red_alert_movie.bik` | 480 | 0 | 20 | 1.7005 | 1.6820 | -1.09% | -0.0210 ms (-1.23%) | 16/20 |
| `tests/fixtures/ra2.bik` | 939 | 0 | 20 | 0.4950 | 0.4905 | -0.91% | -0.0030 ms (-0.61%) | 14/20 |

A second yuri check (`looponly` vs HEAD, 20 pairs) gave 18/20 wins, confirming
the direction. The profile after the change on the same yuri surface 0 case
(2 runs, 1,008,223 samples) put `bink_decode_plane` at 24.51% (was 27.67%),
`memcpy` 15.17%, `read_dct_coeffs` 14.57% and `read_colors` 8.53%; the
run-to-run sample mix varies, so the paired A/B above is the performance
evidence.

### Pending SKIP-buffer deferral (reverted)

A reusable pending SKIP-block pointer buffer (allocated once at decoder init)
was tried to defer `copy_skip_blocks`/`copy_block8` until the first non-SKIP
block and then swap plane pointers for all-SKIP frames. Paired measurement
(8 runs, yuri/red_alert/ra2, surfaces 0 and 10) showed no clear consistent
gain: pending was slower on yuri surface 0 (+21%) and ra2 surface 10 (+4%).
The change was reverted; the immediate `copy_skip_blocks`/`copy_block8` path
remains. No pending fields, allocation or free code is kept.

### Dirty-row dirty-map trim

A follow-up trimmed the dirty-map mark path in `bink_decode_plane`. It computes
`dirtyCy` and row pointers `dirtyRow0`/`dirtyRow1` once per block row (`by`),
and computes `markCx` before the block switch. A marked block then writes its
cells directly through the row pointers. This removes per-block `markBy`/`cy`
work, the `cy * dirtyStride` multiply, and the repeated row-bounds check. Luma
still marks one cell, chroma `SCALED` still marks the same 2x2 cells using
`dirtyRow1` for the second row, and `SKIP`/unknown blocks stay unmarked.

Pinned paired A/B against the prior DLL (block-loop cleanup only, same harness,
alternating pairs, decode-only surface 0):

| Fixture | Frames | Pairs | Baseline median_ms | New median_ms | dMedian | Paired median delta | New wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 500 | 20 | 1.9090 | 1.8960 | -0.68% | -0.0195 ms (-1.02%) | 15/20 |
| `tests/fixtures/red_alert_movie.bik` | 480 | 20 | 1.6675 | 1.6615 | -0.36% | -0.0200 ms (-1.20%) | 18/20 |
| `tests/fixtures/ra2.bik` | 939 | 20 | 0.4935 | 0.4880 | -1.11% | -0.0055 ms (-1.11%) | 13/20 |
| `third-party/yuri_movie.bik` (repeat) | 500 | 20 | 1.8550 | 1.8295 | -1.37% | -0.0270 ms (-1.46%) | 19/20 |

Surface 10 check (decode plus 565 blit), paired A/B against the same
pre-change DLL:

| Fixture | Frames | Pairs | Baseline median_ms | New median_ms | dMedian | Paired median delta | New wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 500 | 24 | 4.9395 | 4.8870 | -1.06% | -0.0835 ms (-1.69%) | 14/24 |
| `tests/fixtures/red_alert_movie.bik` | 480 | 20 | 3.0380 | 3.0215 | -0.54% | -0.0180 ms (-0.59%) | 13/20 |
| `tests/fixtures/ra2.bik` | 939 | 20 | 0.8880 | 0.8645 | -2.65% | -0.0190 ms (-2.14%) | 15/20 |

The dirty-row gain is still visible with blit included, but it is smaller than
in decode-only mode because blit takes most of the frame time. The ra2 result
is the clearest; yuri and red_alert win fewer pairs but still show lower paired
median time.

Correctness for the combined loop/dirty-row build: `golden_hash` matched the
baseline DLL on all six checked cases (60 frames each, hashes listed below).
The focused dirty-rect and decode-plane test filter
(`*Dirty*:*DecodePlane*:*GetRects*:*Rect*`) ran 21 tests: 20 passed, 1
pre-existing skip (`VideoDecoder.DecodePlaneRunPatternOverrunClampsToLastByte`).

Rejected attempts (none kept):

- Pattern/SCALED RAW rewrite: a 16-entry `pattern_nibble_mask` table with an
  8-byte row builder for `BINK_PATTERN`/SCALED `BINK_PATTERN`, and a direct
  64-byte copy for SCALED `BINK_RAW`. Paired A/B against the baseline on 20
  pairs gave paired median deltas of +0.63% yuri (7/20 wins), +0.49%
  red_alert (5/20 wins) and +0.60% ra2 (8/20 wins); dropped.
- Straight-line dirty-map marking (replacing the 1x1/2x2 nested loops) on top
  of the kept change: +0.32% paired median on yuri (7/20 wins); dropped.
- Per-block logging trim, full variant: remove `_bx0`/`_t0` and log with
  `markBx`/`markBlk`, and read `bs->totalBitsRead` directly for `_bp0`. Paired
  A/B against the loop-cleanup DLL gave +0.42% paired median on yuri
  (20 pairs, 9/20 wins; the raw median difference was +4.83% because the run
  had system spikes) and +0.83% on red_alert (20 pairs, 4/20 wins); dropped.
- Per-block logging trim, narrow variant: keep the conditional `_bp0` read
  and only remove `_bx0`/`_t0` in favor of `markBx`/`markBlk`. Paired A/B
  gave +0.67% paired median on yuri (20 pairs, 8/20 wins) and +0.03% on
  red_alert (16 pairs, 7/16 wins); dropped.
- Unsigned range test for the dirty-map type check
  (`(unsigned)(markBlk - 1) < (unsigned)BINK_RAW`): neutral on yuri (+0.10%,
  9/20 wins) and red_alert (-0.03%, 10/20 wins) on top of the loop cleanup.
  Retested on top of the dirty-row change: yuri -0.94% (20 pairs, 13/20 wins)
  and red_alert +0.06% (16 pairs, 8/16 wins), mixed/neutral; dropped.
- Making `copy_block8` out-of-line (`BINK_NOINLINE`) on top of the pattern
  experiment: neutral on yuri (-0.27%) and worse on red_alert (+1.16%);
  reverted. `copy_block8` stays inline.

Correctness: `golden_hash` matched the baseline DLL on all six checked cases,
60 frames each: `yuri_movie.bik` surface 10 `0x6128ED88B7D4710E` and surface 3
`0x5173D0B2B68381FD`, `ra2.bik` surface 10 `0xDEEAA4E0B786AC54` and surface 3
`0x374E829E3C7CE845`, `red_alert_movie.bik` surface 10
`0xDF05100B95BFD0C0`, and `bik_gray_flag.bik` surface 10
`0xED01560350EDDED2`. `openbinkw32_tests` ran 393 tests: 391 passed, 2
pre-existing skips. `clang-tidy` on `src/*.c` exited 0.

### Surface 10 check (decode + 565 blit)

Pinned paired A/B against the baseline DLL, same harness and settings, surface
10 (decode plus 565 blit):

| Fixture | Frames | Pairs | Baseline median_ms | New median_ms | dMedian | Paired median delta | New wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| `third-party/yuri_movie.bik` | 500 | 24 | 4.0490 | 4.0520 | +0.07% | -0.0450 ms (-1.11%) | 21/24 |
| `tests/fixtures/red_alert_movie.bik` | 480 | 20 | 2.7490 | 2.7075 | -1.51% | -0.0360 ms (-1.31%) | 15/20 |
| `tests/fixtures/ra2.bik` | 939 | 20 | 0.7730 | 0.7605 | -1.62% | -0.0120 ms (-1.55%) | 18/20 |

The gain is still visible on surface 10: paired median time is lower on all
three fixtures by about 1.1-1.6%, and the new DLL wins most pairs. The yuri
median-of-medians difference is noise (the two medians differ by 0.07%), but
the paired result is -1.11% with 21/24 wins. Blit dominates this mode, so the
relative gain is smaller than the decode-only gain.

## DCT bits == 0 specialization (2026-12-31)

Status: kept.

`read_dct_coeffs` runs one pass for each value-bit width from `DCT_BITS(4) - 1`
down to 0. The `bits == 0` pass now runs in `dct_decode_pass_zero`: leaves read
only the sign bit, and the four-coefficient path reads a flag plus one sign bit
without shifts by `bits`. Other passes keep the generic loop. The branchless
fast path and one-word buffer refill follow the generic rules; errors and
partial buffer tails use `DCT_BIT` as before.

Correctness: all six golden hashes matched the baseline, `cmp8` on
yuri_movie.bik and ra2.bik checked 1657 combinations with 0 failures each,
and the full test suite passed (393 ran, 391 passed, 2 pre-existing skips).

Performance: paired A/B with `bench_decode --nothreadedio`, 120 frames,
surfaces 0 and 10, alternating A/B order. Run 1 used 16 pairs, run 2 used 20:

| Case | Run 1 paired median delta | Run 1 wins | Run 2 paired median delta | Run 2 wins |
|---|---:|---:|---:|---:|
| yuri surface 0 | -0.0245 ms (-1.91%) | 10/16 | -0.0180 ms (-1.34%) | 12/20 |
| yuri surface 10 | +0.0425 ms (+2.30%) | 5/16 | -0.0390 ms (-1.89%) | 11/20 |
| ra2 surface 0 | -0.0205 ms (-4.65%) | 15/16 | -0.0250 ms (-5.53%) | 18/20 |
| ra2 surface 10 | -0.0205 ms (-2.93%) | 14/16 | -0.0210 ms (-2.98%) | 17/20 |
| red_alert surface 0 | -0.0360 ms (-1.86%) | 10/16 | -0.0470 ms (-2.85%) | 14/20 |
| red_alert surface 10 | -0.0950 ms (-3.53%) | 10/16 | -0.0490 ms (-2.06%) | 14/20 |

yuri surface 10 was noisy at 120 frames. A separate 300-frame run (20 pairs)
gave base median_ms 3.4590, new 3.3975, paired median -0.0475 ms (-1.37%),
14/20 wins, wall -1.5 ms (12/20 wins). Surfaces 0 won on all three files in
both runs, so the change was kept.

## 16x16 masked 565 cell in AVX2 (2026-12-31)

Status: kept.

Masked 565 blits call `blit_yuv_to_rgb565` once per dirty 16x16 cell. The
old path then called `blit_row_565_avx2` 16 times, reloading all AVX2
constants and setting up the row each time. The new
`blit_cell16_565_avx2` handles a full 16x16 plain-565 cell with both
destination cell coordinates non-negative (not grayscale, rbinvert, 2.7g or
scale mode) in one call: the AVX2 constants stay across the 16-row loop and
each row writes one 16-pixel block. The normal 565 row path and the cell path
share one `BLIT565_16PX` macro for the block math. All other cases use the old
path.

Correctness: all six golden hashes matched the baseline, `cmp8` on
yuri_movie.bik and ra2.bik checked 1657 combinations with 0 failures each,
and the full test suite passed (393 ran, 391 passed, 2 pre-existing skips).

Performance: paired A/B with `bench_decode --nothreadedio`, 120 frames,
surface 10, 20 pairs per run, alternating A/B order:

| Run | Case | Base median_ms | New median_ms | Paired median delta | New wins | Wall delta |
|---|---|---:|---:|---:|---:|---:|
| 1 | ra2 surface 10 | 0.6785 | 0.6125 | -0.0650 ms (-9.58%) | 19/20 | -7.4 ms |
| 1 | red_alert surface 10 | 2.3265 | 2.1330 | -0.1745 ms (-7.50%) | 19/20 | -29.4 ms |
| 2 | ra2 surface 10 | 0.9780 | 0.8320 | -0.1045 ms (-10.69%) | 14/20 | -1.4 ms |
| 2 | red_alert surface 10 | 2.8125 | 2.4610 | -0.2985 ms (-10.61%) | 18/20 | -34.0 ms |

The win repeated on both files in both runs, so the change was kept.

## 565 blit row tail in AVX2 (2026-12-31)

The 2026-12-29 profile put the scalar `blit_row_565_tbl` at 11.56% on
`ra2.bik` surface 10 and 4.63% on `red_alert_movie.bik` surface 10. Widths
540 and 1278 are not multiples of 16, so `blit_row_565_avx2` passed the
remaining 12 or 14 pixels per row to the scalar table. The table row is about
5 times slower per pixel than AVX2 (microbenchmark above).

Change (`src/bink_blit.c`): after the full 16-pixel blocks, the AVX2 row
function runs one more 16-pixel block starting at `outW - 16`, rounded down to
an even column. The block overlaps the previous block and writes the same
values for the overlap, so no pixel outside `[0, outW)` is touched and no mask
store is needed. The start stays even because each pixel pair shares one
chroma sample; odd widths leave the final one pixel to the scalar table, as do
widths below 16. Both the normal and grayscale/rbinvert AVX2 loops use the same
last-block step.

Correctness: all six golden hashes matched the baseline (`yuri_movie.bik`
surface 10 `0x6128ED88B7D4710E`, surface 3 `0x5173D0B2B68381FD`, `ra2.bik`
surface 10 `0xDEEAA4E0B786AC54`, surface 3 `0x374E829E3C7CE845`,
`red_alert_movie.bik` surface 10 `0xDF05100B95BFD0C0`, `bik_gray_flag.bik`
surface 10 `0xED01560350EDDED2`). `cmp8` on `yuri_movie.bik` and `ra2.bik`
checked 1657 combinations with 0 failures each.

Performance: paired A/B with `bench_decode --nothreadedio`, 120 frames,
surface 10, 16 pairs per case, alternating A/B order:

| Fixture | Base median_ms | New median_ms | Paired median delta | New wins | Base wall_ms | New wall_ms |
|---|---:|---:|---:|---:|---:|---:|
| `ra2.bik` | 0.7655 | 0.7280 | -0.0370 ms (-4.83%) | 12/16 | 108.7 | 106.3 |
| `red_alert_movie.bik` | 2.4690 | 2.4290 | -0.0405 ms (-1.64%) | 10/16 | 311.1 | 305.5 |

The change was kept. `yuri_movie.bik` (width 1920, no row tail) is not
expected to change.

## Full-width SKIP run single memcpy (2026-12-31)

Status: kept.

`copy_skip_run` copies `blocks` consecutive 8x8 SKIP blocks with 8 row
`memcpy` calls of `blocks * 8` bytes. A full-width run has `blocks * 8 ==
stride`, so its 8 rows are contiguous and one `memcpy(dst, src, 8 * stride)`
covers the same bytes.

Correctness: all six golden hashes matched the baseline, `cmp8` on
`yuri_movie.bik` and `ra2.bik` checked 1657 combinations with 0 failures each,
and the full test suite passed (393 ran, 391 passed, 2 pre-existing skips).

Performance: paired A/B with `bench_decode --nothreadedio`, 120 frames,
surface 10, 32 pairs, alternating A/B order:

| Case | Base median_ms | New median_ms | Paired median delta | New wins | Base wall_ms | New wall_ms | Wall delta |
|---|---:|---:|---:|---:|---:|---:|---:|
| ra2 surface 10 | 0.7130 | 0.6980 | -0.0160 ms (-2.24%) | 30/32 | 102.0 | 99.3 | -3.2 ms |
| red_alert surface 10 | 2.3520 | 2.3340 | +0.0020 ms (+0.09%) | 16/32 | 298.0 | 297.2 | -0.2 ms |

ra2 has a clear win on both `median_ms` and wall time. red_alert is unchanged
(paired median +0.09%, 16/32 wins, wall -0.2 ms). The change was kept for
this scope: win on ra2 and no regression on red_alert.

An earlier attempt on the same day tested yuri, ra2 and red_alert on surfaces
0 and 10. ra2 won both surfaces, but yuri surface 0 changed sign between two
runs (+1.07% then -3.64%) and red_alert stayed within noise, so the change was
reverted. The retest above on ra2 and red_alert surface 10 was then used for
the keep decision.

## Rejected experiments (2026-12-31)

These experiments were bit-exact but did not give a measurable speedup. Do not
repeat them without new evidence.

### Local bundle pointers in bink_decode_plane

Replaced `get_value(dec, BINK_SRC_...)` calls in `bink_decode_plane` with
local `BinkBundle*` pointers and inline byte/signed-byte/int16 readers.

Correctness: all six golden hashes matched the baseline, and `cmp8` on
yuri_movie.bik and ra2.bik checked 1657 combinations with 0 failures each.

Performance: paired A/B with `bench_decode --nothreadedio`, 120 frames,
surfaces 0 and 10, 16 pairs per case, alternating A/B order:

| Case | Base median_ms | New median_ms | Paired median delta | New wins | Wall delta |
|---|---:|---:|---:|---:|---:|
| yuri surface 0 | 1.3340 | 1.2960 | -0.0135 ms (-1.01%) | 9/16 | +0.0 ms |
| yuri surface 10 | 1.8625 | 1.8860 | +0.0235 ms (+1.26%) | 6/16 | +2.8 ms |
| ra2 surface 0 | 0.4305 | 0.4385 | +0.0045 ms (+1.05%) | 4/16 | +0.6 ms |
| ra2 surface 10 | 0.7035 | 0.7105 | +0.0015 ms (+0.21%) | 5/16 | +0.5 ms |
| red_alert surface 0 | 1.6175 | 1.6230 | +0.0060 ms (+0.37%) | 7/16 | +1.3 ms |
| red_alert surface 10 | 2.3960 | 2.3635 | -0.0155 ms (-0.65%) | 9/16 | +2.2 ms |

Most cases were slower and wall time did not improve in any case; the yuri
surface 0 mean delta was positive (+0.0252 ms). No stable win; reverted.

### 64-bit bitstream reader

Changed `BINKBITSTREAM.bits`, `BinkHuffAcc.bits` and the DCT local accumulator
`_dctBits` from 32 to 64 bits and refilled 8 bytes at a time in
`bink_bs_refill`, the DCT macros and loop, and the Huffman fast/slow paths.

Correctness: `openbinkw32_tests` ran 393 tests (391 passed, 2 pre-existing
skips), `cmp8` checked 1657 combinations with 0 failures, and all six golden
hashes matched the baseline.

Performance: paired A/B with `bench_decode` on
`third-party/yuri_movie.bik`, 252 frames, surface 0, `--nothreadedio`, 6 pairs.
The new version was slower in every pair (baseline `median_ms` about 1.49-2.60,
64-bit about 1.93-3.32). On Win32 x86 the 64-bit shifts and loads cost more than
the saved refills. Reverted; the 32-bit accumulator remains.

The earlier 64-bit attempt (2026-12-24, `Bitstream parsing optimization` above)
was also slower (+8.0% wall on yuri surface 0). The two-level Huffman LUT is
not applicable: every Bink tree has `maxbits <= 7`, so the existing single
7-bit LUT already covers all codes.

### PGO (Profile-Guided Optimization)

Two profile-trained DLLs were built with `/GENPROFILE` and `/USEPROFILE`. The
linker applied the profile to 440 of 440 functions and 100.0% of instructions
in both cases. Both DLLs matched the baseline on all six golden hashes; `cmp8`
checked 1657 combinations with 0 failures.

- Trained on `yuri_movie.bik` surface 0 only (3 runs). Base DLL 343,552 bytes,
  PGO DLL 328,192 bytes. Paired A/B with `bench_decode` on yuri surface 0:
  `/USEPROFILE`, 16 pairs, `median_ms` +0.060 ms (worse), `wall_ms` +7.0 ms,
  5/16 wins. `/USEPROFILE:AGGRESSIVE`, 8 pairs, `median_ms` +0.053 ms (worse),
  `wall_ms` +8.2 ms, 1/8 wins. Not kept.
- Trained on `third-party/yuri_movie.bik`, `tests/fixtures/ra2.bik` and
  `tests/fixtures/red_alert_movie.bik`, surfaces 0, 3 and 10 (60 frames each,
  9 runs), all 9 `.pgc` files merged with `pgomgr /merge:1`. Base DLL 345,600
  bytes, PGO DLL 328,192 bytes. Paired A/B with `bench_decode --nothreadedio`,
  12 pairs per case, alternating A/B order:

| Case | Base median_ms | PGO median_ms | dMedian | Paired mean delta | PGO wins | Wall delta |
|---|---:|---:|---:|---:|---:|---:|
| yuri surface 0 | 0.565 | 0.806 | +0.122 ms | +0.156 ms | 2/12 | +5.0 ms |
| ra2 surface 0 | 0.438 | 0.457 | +0.020 ms | +0.020 ms | 1/12 | +1.2 ms |
| ra2 surface 10 | 0.697 | 0.687 | -0.009 ms | -0.019 ms | 10/12 | -0.2 ms |

PGO was slower on yuri surface 0 and ra2 surface 0. The small `median_ms` drop
on ra2 surface 10 had no wall-time change. No consistent gain; both PGO
builds were discarded and `CMakeLists.txt` was not changed.

The same multi-file training profile rebuilt with `/USEPROFILE:AGGRESSIVE`
(DLL 331,776 bytes, 440/440 functions and 100.0% instructions from profile,
same golden hashes and `cmp8` 1657/0) was also slower in 12 paired runs per
case: yuri surface 0 `median_ms` +0.284 ms (0/12 wins, wall +6.1 ms), ra2
surface 0 +0.025 ms (3/12 wins, wall +1.6 ms), ra2 surface 10 +0.010 ms
(5/12 wins, wall +0.3 ms). Discarded; aggressive PGO is not used.