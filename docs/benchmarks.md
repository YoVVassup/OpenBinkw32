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
- `surface` — `10` = 565 (default), `3` = 32bpp, `1` = 24bpp.

The last line is machine-readable:

```
RESULT fps=... wall_ms=... file_MBps=... out_MBps=... median_ms=... p95_ms=... min_ms=...
```

`file_MBps` uses the compressed file size. `out_MBps` uses decoded output size.
Run each DLL in its own process. The original DLL keeps state between decodes.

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

## Notes

- The audio path is included. RDFT cost is part of the total decode time.
- FFmpeg writes to `-f null` and does no blit. Compare its `fps` and
  `file_MBps` with that difference in mind.
- FFmpeg can decode fewer frames than requested when the stream is truncated
  or reports an error. The printed `frames` value is the actual count.
- The FFmpeg step exits with an error when it decodes zero video frames.
- Use the same file, frame count, surface and CPU state for a fair comparison.
- Do not use malformed fixtures for performance numbers. They can crash the
  original DLL.
