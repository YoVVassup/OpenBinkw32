# openbinkw32 — Leak Check (Dr. Memory)

## Why Dr. Memory

MSVC ASan on Win32 does not support LeakSanitizer (`detect_leaks` is not
available on that platform), and the in-test allocation counters
(`g_alloc_live`, `g_wave_alloc_live`) only see allocations routed through
`RADSetMemory` or the swept `VirtualAlloc` IAT slots. Dr. Memory is an
external detector that also tracks CRT/`HeapAlloc` allocations, handle leaks
and thread leaks at process exit.

## Workload

`tools/harness/bink_leak_check.c` builds the `bink_leak_check` target next to
the DLL. It takes `.bik` paths and, for every file:

- opens and closes it with flags `0` and `BINKALPHA`;
- in the single-handle pass decodes and blits three frames through
  `BinkDoFrame`, `BinkCopyToBuffer` (BINKSURFACE565) and `BinkNextFrame`, so
  lazy decode-path allocations are created and then released by `BinkClose`;
- opens two handles at the same time, then closes both;
- repeats the cycle twice;
- accepts either outcome for `bik_malformed_*` files (open failure or a safe
  handle that is then closed).

A missing temp file is also opened to exercise the early failure path. The
workload links no test framework, so the only allocations come from the CRT,
the harness and the DLL.

`tools/check_drmemory.py` runs the harness with:

```text
drmemory.exe -batch -leaks_only -exit_code_if_errors 1 -logdir <dir> -- <target> ...
```

It fails if the target or Dr. Memory exits nonzero, if the results report
`ERRORS FOUND`, or if the `leak(s)` or `possible leak(s)` counters are not
zero. Still-reachable allocations are allowed: they cover process-lifetime
CRT and DLL state and are only listed with `-show_reachable`. The built-in
allocator's pointer registry is freed in `DLL_PROCESS_DETACH`, so unloading
the DLL does not leave it behind.

## CI

The `leak-check (Dr. Memory)` job in `.github/workflows/ci.yml` downloads a
pinned Dr. Memory build (`2.6.20434`, SHA-256 checked), builds the DLL and
`bink_leak_check` in Release, and runs the workload over
`tests/fixtures/bik_gray_flag.bik`, `red_alert_movie.bik`,
`bik_alpha_real.bik`, `ra2.bik` and the four `bik_malformed_*` fixtures. The
Dr. Memory log directory is uploaded as the `drmemory-leak-check` artifact.

## Local run

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DBUILD_TESTS=OFF
cmake --build build --config Release --target bink_leak_check
python tools/check_drmemory.py `
  --drmemory C:\Tools\DrMemory-Windows-2.6.20434\bin64\drmemory.exe `
  --logdir build\drmemory-logs -- `
  build\Release\bink_leak_check.exe `
  tests\fixtures\bik_gray_flag.bik `
  tests\fixtures\red_alert_movie.bik `
  tests\fixtures\bik_alpha_real.bik `
  tests\fixtures\ra2.bik `
  tests\fixtures\bik_malformed_truncated.bik
```

Use the `bin64/drmemory.exe` front end; it also runs the 32-bit target and
loads the 32-bit Dr. Memory client.

## Known environment limitation

Dr. Memory relies on DynamoRIO injection and can fail before the target starts
on locked-down Windows installations (enterprise security hooks or private
library fiber-local-storage handling; see DynamoRIO/drmemory issues #2455 and
#2456). That failure is reported as a tool exit code with no `results.txt`,
which `tools/check_drmemory.py` treats as a failure, not as a pass.
