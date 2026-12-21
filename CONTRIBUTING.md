# Contributing to openbinkw32

## Requirements

- Windows 10 or newer.
- Visual Studio 2022 (MSVC 17.x) or newer with the C/C++ workload and x86 MASM (`ml.exe`).
- CMake 3.28 or newer.
- Windows SDK 10.0.19041 or newer.
- Optional: Python 3 for the generated multi-track CTest check.
- Optional: FFmpeg for audio and frame cross-checks.
- Optional: the original `binkw32_1.0q.dll` for differential tests (`BINK_ORIG_DLL`).

## Build

Use a 32-bit Win32 Visual Studio generator:

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

The build supports Win32 x86 only. `src/bink_rdft.c` uses MSVC inline assembly
and `src/*.asm` uses MASM. The shipped DLL uses the static CRT and no third-party
runtime libraries.

## Tests

Build the tests and run CTest after each change:

```powershell
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The six GTest binaries run in separate processes because audio devices and
sound systems are process-wide. CTest registers optional checks only when their
inputs exist: FFmpeg (`BINK_FFMPEG_EXE`), Python 3, the committed test movies,
or the original DLL (`BINK_ORIG_DLL`). For the ASan gate, see the
AddressSanitizer section in `README.md`.

## Compatibility checks

Compare frames, dirty rects and stat slots against the original DLL:

```powershell
cmake --build build --config Release --target cmp8 audio_diff
.\build\Release\cmp8.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
.\build\Release\audio_diff.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
```

On passing fixtures `cmp8` prints `checked 1657 combos, 0 failed`, and
`audio_diff` prints `bit-exact OK`. For known `cmp8` exceptions, see the
**Known cmp8 limitations** section in `docs/audit_tasks.md`.

## Code style

- Follow `.clang-format` and `.editorconfig`.
- Keep the line endings configured in `.gitattributes`.
- Keep comments that explain original addresses and behavior when changing
  parity code.
- Do not add third-party runtime dependencies to the DLL. FFmpeg is an
  external test oracle only.

## Documentation

- `README.md` and `README.ru.md`: user and build documentation. Keep both
  languages in sync.
- `docs/MODULE_MAP.md` and `docs/architecture.md`: module layout and flow.
- `docs/clean-room.md` and `docs/provenance-review.md`: provenance,
  third-party terms and the clean-room review.
- `docs/benchmarks.md`: benchmark results and commands.
- `docs/audit_tasks.md`: known `cmp8` and ASan limitations.
- `docs/leak-check.md`: Dr. Memory leak check workload and policy.
- `docs/crash-dumps.md`: collecting and opening WER crash dumps.

Update these files, `ROADMAP.md` and this guide when behavior, tests or
workflows change.

## Third-party fixtures

`third-party/yuri_movie.bik`
is committed directly to git, without Git LFS, because tests
and CI depend on it. The real multi-track fixture
`tests/fixtures/red_alert_movie.bik` is also committed.

The large movie totals about 62 MiB, and `.git` is about 65 MiB locally.
Do not delete these files without updating the tests and scripts. Discuss new
large `.bik` files before adding them.

## Commit messages

Use a short imperative subject line (about 50 characters or less), then an
optional body that explains why. Do not end the subject with a period. Group
related changes in one commit. Example:

```
Add range checks to bink_config load

Clamp deblock_passes to 1-3 and deblock_thresh to 4-20 so a bad ini value
cannot produce an out-of-bounds pass count.
```
