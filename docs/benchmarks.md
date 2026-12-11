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
build\Release\bench_decode.exe "E:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll" tests\fixtures\bik_gray_flag.bik 300 10
```

Arguments:

- `dll` — DLL under test.
- `file.bik` — input file.
- `frames` — frame limit. Default: all frames.
- `surface` — `10` = 565 (default), `3` = 32bpp, `1` = 24bpp,
  `0` = decode only (no blit, comparable to FFmpeg).

The last line is machine-readable:

```
RESULT fps=... wall_ms=... file_MBps=... out_MBps=... median_ms=... p95_ms=... min_ms=...
```

`file_MBps` uses the compressed file size. `out_MBps` uses decoded output size;
it is `0.00` for `surface=0`. Run each DLL in its own process. The original DLL
keeps state between decodes.

## Compare all three

```bash
tools/bench/run_bench.sh
```

Optional environment variables:

- `BINK_ORIG_DLL` — path to `binkw32_1.0q.dll`.
- FFmpeg is used when `ffmpeg` is on `PATH`; otherwise that step is skipped.

When FFmpeg runs, the script prints one machine-readable line:

```
RESULT source=ffmpeg frames=... wall_ms=... fps=... file_MBps=...
```

## Results

One session on the development machine. Each tool ran once per row, on the
same fixtures and frame limits. Decode-only rows use `surface=0`; the `+blit`
rows use `surface=10` (565).

Decode only (no blit, `surface=0`):

| File | Size | Frames | openbinkw32 | original 1.0q | FFmpeg (no blit) |
|---|---:|---:|---:|---:|---:|
| `bik_gray_flag.bik` (320x240) | 322 KiB | 30 (FFmpeg 29) | 79.3 fps | 92.5 fps | ~2900 fps |
| `s04yr-0.bik` (800x600) | 3.8 MiB | 252 | 68.6 fps | 68.6 fps | 1595 fps |

Decode + blit (`surface=10`, 565):

| File | Size | Frames | openbinkw32 | original 1.0q |
|---|---:|---:|---:|---:|
| `bik_gray_flag.bik` (320x240) | 322 KiB | 30 | 78.0 fps | 64.6 fps |
| `s04yr-0.bik` (800x600) | 3.8 MiB | 252 | 68.4 fps | 34.5 fps |

FFmpeg decoded 29 of 30 frames from `bik_gray_flag.bik`. Its `fps` value uses
the real decoded count. The FFmpeg gray run took 10 ms, so that `fps` is
approximate. These numbers are indicative, not a benchmark suite.

## Notes

- The audio path is included in all three. RDFT cost is part of the total
  decode time.
- FFmpeg writes to `-f null` and does no blit. Use `surface=0` for a direct
  comparison with its `fps` and `file_MBps`.
- FFmpeg can decode fewer frames than requested when the stream is truncated
  or reports an error. The printed `frames` value is the actual count.
- The FFmpeg step exits with an error when it decodes zero video frames.
- Use the same file, frame count, surface and CPU state for a fair comparison.
- Do not use malformed fixtures for performance numbers. They can crash the
  original DLL.
