# src/ coverage audit

Reproduces the line-coverage numbers in `Agent.md` (`## Coverage audit - union 90.24%`).

Requirements: [OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage) installed
(default `C:\Program Files\OpenCppCoverage\OpenCppCoverage.exe`, pass `--occ` to change) and a
Release build with symbols — the DLL and the test binaries both need them:

```powershell
.\tools\ci.ps1 -SkipAsan     # or: cmake --build build --config Release
```

## Run the audit

From the repo root:

```bash
python tools/coverage/run_legs.py                     # 13 legs -> build/coverage/cov_<leg>.xml
python tools/coverage/union.py --dir build/coverage   # union + per-file table
python tools/coverage/classify.py --src src --dir build/coverage
```

Both readers also take XML paths instead of `--dir`; a parse failure is reported as
`skipped`. On top of that `union.py` prints `empty:` and leaves out an XML with no source
lines (the 248-byte case below); `classify.py` simply reads no lines from it.

`run_legs.py` also copies `build/bin/Release/{binkw32.dll,binkw32.pdb}` next to every harness
(`build/Release`, `build/tests/Release`, `build/tests/nolat`). Without a PDB beside the module
OpenCppCoverage emits a 248-byte "No source files were selected" XML, so keep that step unless
you know the symbols are already in place (`--no-sync-symbols` disables it).

Legs are `unit`, `api`, `player` x `{plain, _log, _qdbg}` (`BINK_LOG=1` / `BINK_QDBG=1`) plus
`real`, `nolat` and `csrace`; pick a subset with `--legs unit,nolat`. `player_scalar` runs
the same player under a temporary `binkw32.ini` (`simd=off`) beside the DLL: `bink_simd_allows()`
caps every SIMD tier, so the scalar C bodies behind the SSE2/AVX2 dispatches run as well, and the
file is removed afterwards (an existing one is restored verbatim). Only the DLL legs can be
capped - the unit tests compile `src/*.c` into the exe and never run `DllMain`, the one place the
ini is read. The player legs run `test_bink_player.exe third-party/ra2mdre00.bik 5` (`--bik`,
`--frames`). `real` is the DirectDraw/DirectSound harness (`tests/test_real_device.cpp`): it opens a real
primary surface and the five off-screen modes, and skips the two overlay cases on machines where
DDRAW reports `DDCAPS_OVERLAY = 0` / `CreateSurface` returns `DDERR_NOOVERLAYHW`.

## What the numbers mean

- **union** — a line is covered if at least one leg hit it. `union.py` prints up to three
  slices: `plain` (unit+api+player), `audit` (the nine-run set) and `all` legs; the first two
  appear only when their legs are among the input XMLs.
- **zeros** — line-table entries with 0 hits everywhere. `classify.py` splits them into
  *unattributed* (the enclosing function ran, so OpenCppCoverage + `/O2` dropped the lines) and
  *unexecuted* (the function has no hits anywhere — only a new test can close it). Function
  boundaries are heuristic: a line belongs to the nearest preceding definition-looking line
  (optional `static` or inlining macro such as `inline`/`__forceinline`/`BINK_NOINLINE`/
  `BINK_RDFT_INLINE`/`__declspec(noinline)`, a scalar, project or Win32 return type such as
  `s32`/`HBINK`/`HWND`, an optional `__stdcall`/`WINAPI`/`APIENTRY`, then `name(`); a line ending
  in `;` is a prototype and does not start a function. A misfire only moves lines between the two
  buckets (and misnames a function), never into or out of the zero set, so the percentage does not
  depend on it.

Reference result on the 2026-11-29 sources: **6603/7317 = 90.24%**, 714 zeros =
670 unattributed + 44 unexecuted (`blit_scatter_region`). Eight clean batches on 2026-11-29 (the
last two on the tree that ships these notes) gave identical zero-line sets. What used to move was
the DirectDraw cursor block: `dd_restore_cursor` and the swcursor arms of
`BinkBufferLock`/`BinkBufferUnlock` only run when the open-time probe reports a software cursor,
and that probe reads the live desktop under the pointer. `BufferSwCursorArmsThroughFakeSurface`
covers those arms through a fake surface vtable, and the two opens that reach the probe pin its
inputs: `BufferPrimaryModeDrivesSurfaceLockAndBlit` pushes the show count to -1, so the composited
cursor cannot sit over the sample pixel, and the stub-exports open in
`tests/test_bink_container.cpp` pins it to 0, the state in which the hide/restore bookkeeping
(`binkw32.c` 6037-6040) is reported covered. Both guards put the count back exactly as they found
it, so a hidden cursor stays hidden and no leg's leftover moves the next one (the count is shared
per desktop). Each entrance takes `result = 1` (6029). What no test can pin is the marker-pixel
comparison itself: the `SetPixel` arm (6026-6028) runs only when the live desktop lets the marker
write show through the probe's 32x32 window, and when it does those 3 lines add themselves and the
union reads 6606 instead of 6603. Residual noise: that arm, plus one `bink_video.c` line in the
three-leg `plain` slice, which reads 5766-5767/7317 (78.80-78.82%).

XMLs land in `build/coverage/` (gitignored); the tools only read the sources.
