# Contributing to openbinkw32

## Build

Minimum toolchain:
- Windows 10 or later.
- Visual Studio 2022 (MSVC 17.x) or later, with the C/C++ workload.
- CMake 3.28 or later.
- Windows SDK 10.0.19041 or later.

Use CMake with a 32-bit (Win32) Visual Studio generator:

```
cmake -G "Visual Studio 17 2022" -A Win32 -B build
cmake --build build --config Release
```

The build is 32-bit only. Inline assembly in `src/bink_rdft.c` requires MSVC x86.

## Tests

Run the unit and API tests after each change:

```
build/tests/Release/openbinkw32_tests.exe
build/tests/Release/openbinkw32_apitests.exe
```

## Compatibility check

Run cmp8 on the reference sample:

```
build/Release/cmp8.exe build/bin/Release/binkw32.dll third-party/s04yr-0.bik "${BINK_ORIG_DLL}"
```

For this passing reference sample, the expected result is `checked 1657 combos,
0 failed`. For known fixture exceptions, see `docs/audit_tasks.md`, section
**Known cmp8 limitations**.

## Module map

See `docs/MODULE_MAP.md` for the list of modules and their responsibilities.
## Third-party fixtures

`third-party/ra2mdre00.bik` (62.6 MiB) and `third-party/s04yr-0.bik` (3.8 MiB)
are reference Bink videos used by cmp8, audio_diff and the golden tests. They
are kept directly in git, without Git LFS, because the tests and CI depend on
them and there is no stable external download URL. They make `.git` about
113 MiB. Do not delete them without updating the tests and cmp8 commands, and
do not add new large `.bik` files without discussion.

## Commit messages

Use a short imperative subject line (50 characters or less), an optional
body explaining why, and no trailing period. Group related changes in one
commit. Example:

```
Add range checks to bink_config load

Clamp deblock_passes to 1-3 and deblock_thresh to 4-20 so a bad ini value
cannot produce an out-of-bounds pass count.
```
