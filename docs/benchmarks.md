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

## Performance gate (CI)

A separate performance gate lives in `.github/workflows/perf.yml`. It runs on
`workflow_dispatch` and on a weekly schedule. It builds `bench_decode`, runs it
on `third-party/yuri_movie.bik` (252 frames, surface 10) and fails if the
measured fps is below the documented threshold of 50 fps.
