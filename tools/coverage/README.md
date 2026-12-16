# src/ coverage audit

Reproduces the line-coverage numbers pinned in `reference.json`
(union 10559/11363 = 92.92%, pinned 2026-12-15).

Requirements: [OpenCppCoverage](https://github.com/OpenCppCoverage/OpenCppCoverage) installed
(default `C:\Program Files\OpenCppCoverage\OpenCppCoverage.exe`, pass `--occ` to change) and a
Release build with symbols — the DLL and the test binaries both need them:

```powershell
.\tools\ci.ps1 -SkipAsan     # or: cmake --build build --config Release
```

## Run the audit

From the repo root:

```bash
python tools/coverage/run_legs.py                     # 14 legs -> build/coverage/cov_<leg>.xml
python tools/coverage/union.py --dir build/coverage   # union + per-file table
python tools/coverage/classify.py --src src --dir build/coverage
```

`union.py` takes `--per-file none` to drop the per-file table, which is useful when only the
totals and the reference check matter. `classify.py` takes `--top N` (default 10) for how many
unexecuted functions it lists per file, and `--src DIR` when the sources are not under
`<root>/src`.

Both readers also take XML paths instead of `--dir`, and both gate the batch through
`common.load_legs()`: a parse failure is reported as `skipped`, an XML with no source lines (the
248-byte case below) as `empty:` and dropped before the reference is consulted, so a batch of 13
legs is not comparable in either reader. A directory left with no usable leg is refused (`no
usable XMLs (all unreadable or empty)`, exit 2) instead of being read as a stale reference.

`run_legs.py` keeps each leg's run log next to its XML (`log_<leg>.txt`) and writes
`capabilities.json`: the tests gtest skipped, i.e. the capabilities the machine lacks (no
DirectDraw device, no YV12 overlay). Both readers print `capabilities: N tests skipped (...)`
when the logs show any. `reference.json` records the skip set its figures were pinned with, so a
batch that skipped a different set prints `reference: not checked (capabilities differ)`, lists
both sets and exits 0: the lines behind a skipped test are dark because the machine lacks the
device, not because the code regressed. A headless CI agent, which skips every DirectDraw test,
therefore reports `not checked` instead of a false `MISMATCH`; the full check needs an agent
with a desktop.

`run_legs.py` re-runs a leg once when it failed or when its skip set differs from the pin
(`--retries 1`, the default; `--retries 0` disables). The DirectDraw probe has skipped two extra
tests that way on a loaded machine (`Video mode not supported`, four skips instead of two), and
without the retry one flaky leg turns the whole batch into `not checked`. The retry says why it
ran (`retry: real skipped 4 test(s), the pin has 2`), and the last attempt is the one whose XML
and `log_<leg>.txt` stay in the output directory.

`run_legs.py` also copies `build/bin/Release/{binkw32.dll,binkw32.pdb}` next to every harness
(`build/Release`, `build/tests/Release`, `build/tests/nolat`). Without a PDB beside the module
OpenCppCoverage emits a 248-byte "No source files were selected" XML, so keep that step unless
you know the symbols are already in place (`--no-sync-symbols` disables it).

Legs are `unit`, `api`, `player` x `{plain, _log, _qdbg}` (`BINK_LOG=1` / `BINK_QDBG=1`) plus
`real`, `nolat`, `csrace` and `miles`; pick a subset with `--legs unit,nolat`. `miles` is the
only leg that closes a handle with audio still in the pending ring, so it is what runs
`miles_pending_drain` (`binkw32.c:204`). `player_scalar` runs
the same player under a temporary `binkw32.ini` (`simd=off`) beside the DLL: `bink_simd_allows()`
caps every SIMD tier, so the scalar C bodies behind the SSE2/AVX2 dispatches run as well, and the
file is removed afterwards (an existing one is restored verbatim). Only the DLL legs can be
capped - the unit tests compile `src/*.c` into the exe and never run `DllMain`, the one place the
ini is read. The player legs run `test_bink_player.exe third-party/yuri_movie.bik 5` (`--bik`,
`--frames`). `real` is the DirectDraw/DirectSound harness (`tests/test_real_device.cpp`): it opens a real
primary surface and the five off-screen modes, and skips the two overlay cases on machines where
DDRAW reports `DDCAPS_OVERLAY = 0` / `CreateSurface` returns `DDERR_NOOVERLAYHW`.

## What the numbers mean

- **union** — a line is covered if at least one leg hit it. `union.py` prints up to three
  slices: `plain` (unit+api+player), `audit` (the nine-run set) and `all` legs; the first two
  appear only when their legs are among the input XMLs. Slice lines print `raw zeros` to flag
  that their zero count is raw: an ambient line a leg covered is still counted there, but not in
  the canonical view the per-file table and the reference check use, so the two can differ by
  exactly the ambient lines a batch covered.
- **zeros** — line-table entries with 0 hits everywhere. `classify.py` splits them into
  *unattributed* (the enclosing function ran, so OpenCppCoverage + `/O2` dropped the lines),
  *unexecuted* (the function has no hits anywhere — only a new test can close it) and *ambient*
  (declared in `reference.json`: whether those lines are reached depends on the desktop, so they
  get a bucket of their own and are counted neither as covered nor as a zero with a dead
  function). Function boundaries are heuristic: a line belongs to the nearest preceding
  definition-looking line (optional `static` or inlining macro such as
  `inline`/`__forceinline`/`BINK_NOINLINE`/`BINK_RDFT_INLINE`/`__declspec(noinline)`, a scalar,
  project or Win32 return type such as `s32`/`HBINK`/`HWND`, an optional
  `__stdcall`/`WINAPI`/`APIENTRY`, then `name(`); a line ending in `;` is a prototype and does
  not start a function. A misfire only moves lines between the first two buckets (and misnames a
  function), never into or out of the zero set, so the percentage does not depend on it.

Reference result on the 2026-12-15 sources: **10559/11363 = 92.92%**, 414 zeros = 410 unattributed
+ 0 unexecuted + 4 ambient; the rest are MASM kernel lines, which `classify.py` leaves out of the
split because they have no C function definitions. The earlier pin read 6602/7317 = 90.23%, and
the two percentages are not comparable. It was taken before 2026-12-08, when the rdft kernel lived
in `src/bink_rdft.c` as a 3452-line inline-asm blob (about 1840 executable lines). Commit `eb7eba0`
split it into 246 lines of C plus five `.asm` files, whose PDBs carry a line record per MASM line:
5582 executable lines. So the C table lost about 1730 rdft lines while the kernels added 5582, and
the total rose from 7317 to 11169. The pin was retaken for the new table, not compared across the
two. `ScaleSwitch.MaskedScaledBlitWritesOnlyDirtyCells`
now exercises `blit_scatter_region`, which held the 44 unexecuted lines of the old pin, and the
tree has no unexecuted lines left: `dd_release_mode_ref` needed `BINK_NOINLINE` (see its comment),
and `miles_pending_drain` needed the `miles` leg. That figure is pinned in
`reference.json` beside these tools, and both readers check every batch against it: a full
14-leg run ends with `reference 2026-12-15: 10559/11363 = 92.92% - match` (or a `MISMATCH` line
carrying both figures), a subset of legs, or a batch that skipped a different set of tests, with
`reference: not checked`. The exit status is 1 on a MISMATCH and 2 when the input is refused: a
`reference.json` the line table no longer matches (`reference is stale: binkw32.c:5996 not in
the line table (source moved? update reference.json)`), or a batch with no usable XMLs. A stale
pin is refused by name instead of silently unpinning. Only the all-legs union and the zero split are pinned;
per-leg lines and slice lines (the latter marked `raw zeros`) print raw counts, while the
per-file table and the reference check are the canonical view, so the table rows add up to the
pinned total.

What used to move was the DirectDraw cursor block: `dd_restore_cursor` and the swcursor arms of
`BinkBufferLock`/`BinkBufferUnlock` only run when the open-time probe reports a software cursor,
and that probe reads the live desktop under the pointer.
`BufferSwCursorArmsThroughFakeSurface` covers those arms through a fake surface vtable, and the
two opens that reach the probe pin its inputs: `BufferPrimaryModeDrivesSurfaceLockAndBlit` pushes
the show count to -1, so the composited cursor cannot sit over the sample pixel, and the
stub-exports open in `tests/test_bink_container.cpp` pins it to 0, the state in which the
hide/restore bookkeeping (the `ShowCursor` restore block of `dd_probe_sw_cursor`) is reported covered. Both guards put the count
back exactly as they found it, so a hidden cursor stays hidden and no leg's leftover moves the
next one (the count is shared per desktop).

The marker comparison (`binkw32.c` 5996-5999) is the one spot no caller can pin, so
`reference.json` declares both of its arms ambient: the union totals count the four lines as
uncovered, and the split gives them a bucket of their own (`without()` drops them, so there they
are neither covered nor a zero line). It runs only when the desktop's own composition shows a
write to the locked surface back through `GetPixel`: a write to the screen DC or to a fake
surface never appears there (a `CS_PARENTDC` popup over the sample point reads the same pixel
before and after), and the real primary surface shows it or not depending on when composition
picks the write up. The covered subset depends on the batch: on 2026-12-09 it was `5996, 5997`, so
the raw union read 10468/11169 with `binkw32.c` 2592/2801, while the pinned 10464 came out, naming
the lines it discounted in `counted as uncovered:`.

XMLs, the per-leg logs and `capabilities.json` land in `build/coverage/` (gitignored); the tools
only read the sources.
