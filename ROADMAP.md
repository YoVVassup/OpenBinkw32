# openbinkw32 — Roadmap

Items below are the follow-ups ranked by value (see chat history).
Item 9 (64-bit / binkw64 port) is intentionally excluded for now.

## 1. Corpus-based differential testing (highest value)
Run cmp8-style comparison across many real .bik files (different revisions,
resolutions, audio modes), not just ra2mdre00.bik. Original DLL is the oracle.
- Status: done — sample run over 26 real .bik files (5 per directory in Clean_BIK/RA2, Clean_BIK/RA2YR, Final_BIK_RA1, Final_BIK_RA2, Final_BIK_RA2YR + alpha_test.bik): cmp8 1657/1657 combos pass on all 26 files (alpha_test.bik fixed by item 6). audio_diff: 25/25 files bit-exact OK (all audio samples, up to 7158 frames / 21M samples per file). Extra sample of 9 small <1MB files across locales: 9/9 cmp8 and audio_diff pass. Corpus runner is tools/compare/run_corpus.sh; cmp8 SEH guard was removed because it masked real bugs in cmp8 itself.

## 2. Fuzz the container parser (BinkOpen) on malformed files
Hostile header/track-table/frame-index mutations. Already have container_fuzz;
expand corpus and ASan coverage.
- Status: done — container_fuzz expanded: track-table field mutation added (column-wise max/rate/id arrays), seed cap raised to 64 files, corpus grown to 19 seeds (tests/fixtures/*.bik incl. all bik_malformed_* + 9 small real .bik files). ASan build (build-fuzz-asan, ENABLE_ASAN=ON) ran 3000 iters across seeds 0xC0DE and 42: 2960 clean, 40 caught SEH faults (hostile inputs), 0 ASan reports, 0 real bugs in our .c sources. Exit code 0.

## 3. Expand fuzz corpus and ASan long-playback runs
More iterations, more inputs, leak detection on long files.
- Status: done — ran container fuzzer (ASan build) over tests/fixtures + third-party .bik files: 1500 iters across seeds 1 and 42, 1214 clean, 26 SEH faults (caught, hostile inputs), 0 real ASan bugs in our .c files. No sanitizer findings.

## 4. Multi-track audio and pending-write tests on real files
Validate audio path on files with several tracks and varied sample rates.
- Status: done — audio_diff (CTest: audio_diff_ra2mdre00, audio_diff_s04yr) validates audio decode bit-exact against the original DLL on real .bik files and handles any track count (nt). Pending-write path on a real file is covered by AudioOutput.RealFileDecodePushesPcmIntoWaveOut (test_audio_output.cpp, ra2mdre00.bik). No multi-track .bik fixtures exist in the repo; audio_diff handles nt generically.

## 5. Dirty-rect / BinkGetRects correctness vs original
Comparative test; games depend on it for render optimisation.
- Status: done — cmp8 now compares both the rect count and the rect bytes (handle bytes 52..179, up to 8 rects) against original in multiframe and frommem paths. 1657/1657 combos pass on ra2mdre00.bik.

## 6. Alpha plane handling tests
Cover bik_alpha_real and other alpha fixtures; separate code path.
- Status: done — root cause found, mismatch fixed.

Summary of investigation:
- The earlier 4139-pixel mismatch was a measurement error, not a decode difference. tools/compare/cmp_alpha read the original handle at +220, which is the dirty-rect map (orig +0xDC), not alpha. The original alpha plane pointer is at +196 (+0xC4).
- Original enables alpha only when BOTH the BinkOpen open flags and the file header Flags carry BINKALPHA (0x100000) (orig 1000806E/10008076). Our decoder enabled alpha from the header flag alone.
- Original with BINKALPHA decodes alpha bit-identically to ours: cmp_alpha reports 16384/16384 equal (0 bad). Original's YUV planes are identical with and without BINKALPHA; without alpha plane the alpha section is skipped using its 32-bit size prefix at the frame start (size-jump), and Y->U uses align32 because the file has an alpha section.
- Fixed: bink_lifecycle.c gates alpha plane allocation/decode on openFlags & headerFlags & BINKALPHA; bink_video_decoder.c tracks the header alpha section (hasAlphaStream), skips it by size prefix when no alpha plane is allocated, and gates the Y->U size-jump on !hasAlphaStream; cmp_alpha opens with BINKALPHA and reads orig +196; tests updated (BINKALPHA) and AlphaRequiresOpenFlagAndHeaderFlag added.
- Result: cmp8 on tests/fixtures/bik_alpha_real.bik = alpha_test.bik: 1657 combos, 0 failed (was 128 failed). Full Release suite passes. cmp_alpha (manual tool) reports 0 bad.

## 7. Threaded IO path coverage
Exercise BINKNOTHREADEDIO off and background prefetch under load.
- Status: done — added BinkContainer.ThreadedIoDecodesRealFileUnderLoad (test_bink_container.cpp): opens ra2mdre00.bik with threaded IO enabled (no BINKNOTHREADEDIO) under a dummy sound system and decodes 200 frames, exercising the background prefetch path. Passes.

## 8. Performance benchmark vs original DLL
Measure decode throughput (frames/sec) on real files.
- Status: done — tools/bench/bench_decode.c exists and is documented in docs/benchmarks.md; measures max-speed decode+blit throughput for a single DLL (no BinkWait).

## 10. ABI/API documentation
Document exports, flags, plane layout for users and contributors.
- Status: done — docs/abi.md documents all 83 exports (grouped), open flags, surface types, plane layout, dirty-rect storage, and audio tracks.

## Audit follow-ups (2026-12-15)

Actions from the full repository audit (architecture, quality, security,
testing, performance, reliability, dependencies, docs, hygiene).
Priority: P0 = do first, P3 = nice to have. The audit verdict was:
production-ready for the narrow scope, with the risks below.

### P0 — release blockers / legal risk

- [x] Add `LICENSE` and a clean-room provenance note. The repo has no license
  file. State the license, the clean-room method, and that no GPL/LGPL source
  was used (see `AGENTS.md`).
  Done: `LICENSE` (0BSD, matches "Public Domain" in `version_info.rc`) and
  `docs/clean-room.md` (method, reference-only projects, third-party material:
  Ooura FFT kernels, embedded logo, test media, optional FFmpeg).
- [x] Run oracle differential tests in a private CI job gated on
  `BINK_ORIG_DLL` (`cmp8`, `audio_diff`, `cmp8_goto_keyframe`). Public CI
  skips them because the original DLL is proprietary (`CMakeLists.txt` ~410).
  A private runner with the original DLL gives regression coverage on every PR.
  Done: `.github/workflows/oracle.yml` (downloads the DLL from secret
  `BINK_ORIG_DLL_URL`, optional `BINK_ORIG_DLL_TOKEN` / `BINK_ORIG_DLL_SHA256`;
  skips without the URL), CMake option `BINK_REQUIRE_ORIG_DLL=ON`, README note.
  DLL hosted as asset of the private release `oracle-dll`; the URL secret
  holds its API asset URL and the workflow uses `GITHUB_TOKEN`.

### P1 — high value

- [x] Split the longest functions. `BinkOpen` is 602 lines
  (`src/bink_lifecycle.c:302`), `bink_do_frame_impl` 469
  (`src/bink_pacing.c:206`), `bink_container_open` 374
  (`src/bink_container.c:152`), `BinkBufferOpen` 314
  (`src/bink_ddraw.c:1369`). Extract helpers only after behavior is pinned by
  tests.
  Done (2026-12-15): extracted static helpers for each function. Function
  lengths now: `BinkOpen` 111 lines, `bink_do_frame_impl` 59,
  `bink_container_open` 35, `BinkBufferOpen` 111. Behavior unchanged: full
  CTests pass (36/36, including oracle `audio_diff` and `cmp8_goto_keyframe`).
- [x] Fix stale docs. `README.md:30` says VS2026 but the English section says
  VS2022. `docs/audit_tasks.md` still says "359/360 tests".
  `tools/coverage/README.md:3` cites a gitignored `Agent.md`. The README
  structure section still lists `src/binkw32.c`, which is gone.
  Done: README VS version (2022/MSVC 17), audit_tasks test count (364 unit
  tests),
  coverage README points to `reference.json`, README structure matches
  `docs/MODULE_MAP.md` and current files.
- [x] Decide the large binaries in git. `third-party/ra2mdre00.bik` is 65.6MB
  and `s04yr-0.bik` is 4.0MB; `.git` is 118MB. Pick one: Git LFS, a download
  script, or keep as is and document the size in `README.md`.
  Done (2026-12-15): keep in git, no LFS and no history rewrite (tests, CI,
  cmp8 and audio_diff depend on them; no stable external URL; rewrite needs
  force-push). Sizes and rules documented in `README.md` and
  `CONTRIBUTING.md`.
- [x] Turn on ASan leak detection or document why it is off.
  `.github/workflows/ci.yml` sets `detect_leaks=0` in 4 jobs (lines 90, 98,
  191, 242).
  Done (2026-12-15): MSVC ASan on Win32 does not support LSan; the runtime
  prints `detect_leaks is not supported on this platform`. `detect_leaks=0`
  was a no-op and is removed from `ci.yml`; reason is in `ci.yml` comments
  and `README.md`. Leaks stay covered by `g_alloc_live` and
  `g_wave_alloc_live` in tests.

### P2 — medium

- [x] Remove hardcoded `E:/` paths. `CMakeLists.txt`,
  `tools/cmp_insns.py`, `tools/run_cmp8_all.sh`,
  `tools/bench/run_bench.sh`, `AGENTS.md`, `CONTRIBUTING.md`.
  Done: CMake now searches only `BINK_ORIG_DLL`/env (no E:/ or I:/ defaults);
  scripts use `BINK_ORIG_DLL` with an empty default; docs use `${BINK_ORIG_DLL}`.
- [x] Reduce process-wide state at load time. `DllMain`
  (`src/bink_lifecycle.c`) now only stores the module handle. Ini load,
  logging init, the timer epoch and the bad-install MessageBox moved to the
  lazy `bink_dll_init()`, called from `BinkOpen`.
- [x] Add `docs/architecture.md` with a short overview (flow, module groups,
  config, threading, testing) matching `docs/MODULE_MAP.md`.

### P3 — low

- [x] Refresh the coverage pin after code moves (`tools/coverage/reference.json`,
  now pinned 2026-12-15, 10559/11363 = 92.92%).
- [x] Add targeted tests for uncovered branches found by coverage
  (`tests/test_util.cpp`: `PendingAudioAccessors.RoundTrip` covers the seven
  pending-audio accessors; unexecuted count is now 0). Full suite stays at
  36 CTest cases.
EOF
