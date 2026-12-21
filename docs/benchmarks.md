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
- `surface` — `10` = 565 (default), `3` = 32bpp, `1` = 24bpp,
  `0` = decode only (no blit).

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

## Performance gate (CI)

A separate performance gate lives in `.github/workflows/perf.yml`. It runs on
`workflow_dispatch` and on a weekly schedule. It builds `bench_decode`, runs it
on `third-party/yuri_movie.bik` (252 frames, surface 10) and fails if the
measured fps is below the documented threshold of 50 fps. The same workflow
also runs `bench_hotpaths` on `third-party/yuri_movie.bik` and logs the
hot-path numbers; it has no pass/fail threshold.
