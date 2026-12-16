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
- Status: done — audio_diff (CTest: audio_diff_ra2mdre00, audio_diff_s04yr) validates audio decode bit-exact against the original DLL on real .bik files and handles any track count (nt). Pending-write path on a real file is covered by AudioOutput.RealFileDecodePushesPcmIntoWaveOut (test_audio_output.cpp, ra2mdre00.bik). A real 2-track recording is committed as tests/fixtures/s07_p01e_final.bik (41 frames, two 44100 Hz stereo RDFT tracks) and is covered by audio_internal_multitrack, audio_api_multitrack and MultiTrackRealFileIfAvailable; the weekly oracle job also builds a 2-track fixture (real stereo 22050 Hz s04yr-0.bik track plus a distinct mono 44100 Hz RDFT track) with tools/compare/make_multitrack_fixture.py and runs cmp8/audio_diff on it.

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

## Audit

### A. Executive Summary

openbinkw32 is a clean-room reimplementation of binkw32.dll 1.0q for Windows x86 (C11 + MASM), a drop-in replacement with bit-exact output. One author, 221 commits, 163 files in git, ~24k lines of src/+include/, ~15k lines of tests, 452 TEST(), 36 CTest tests. License/business context and maintainer need clarification.

Key findings:
1. Technically mature: modular split, 92.92% line coverage (tools/coverage/reference.json: 10559/11363), ASan + fuzz + differential tests vs the original DLL.
2. Main risk: differential tests (cmp8, audio_diff, cmp8_goto_keyframe, cmp_alpha) do not run in CI without the proprietary original DLL (CMakeLists.txt:410-445). CI checks only golden hashes and fixtures.
3. LICENSE (MIT) and docs/clean-room.md added. Legal risk reduced; GPL/LGPL references remain reference-only.
4. Heavy repository: third-party/ra2mdre00.bik is 65.6 MB, third-party/s04yr-0.bik is 4.0 MB in git; .git is 118 MB; no LFS.
5. Monolithic functions and global state hinder growth: BinkOpen 602 lines (src/bink_lifecycle.c:302), bink_do_frame_impl 469 (src/bink_pacing.c:206), bink_container_open 374 (src/bink_container.c:152), BinkBufferOpen 314 (src/bink_ddraw.c:1369); 92 static g_* and 13 sync primitives.

Maturity: Production-ready for the narrow task (Win32 x86 DLL) once legal risk is removed and oracle tests are wired into CI.

Top 3 risks:
1. Legal: mitigated (LICENSE + clean-room doc); GPL/LGPL references stay reference-only.
2. Bit-exactness regressions are not caught in CI (no original DLL in CI).
3. Changes in hot code (BinkOpen, decoder, blit) are risky due to function size and global state.

### Completed (2026-12-15)

- Release pipeline: .github/workflows/release.yml validates the tag, derives/accepts `a.b.c.d` version (`-DBINK_VERSION`), checks the DLL version resource, writes SHA-256 checksums for DLL and PDB, uploads a workflow artifact and publishes the DLL, PDB and checksums to the GitHub release.
- Scheduled fuzz campaign: .github/workflows/fuzz-campaign.yml runs weekly and on manual dispatch with an ASan Release build, 2000 container iterations, 200000 bit/Huffman iterations, 50 audio-coeffs and 100 audio-decode iterations; the log is uploaded as the `fuzz-campaign` artifact.

- LICENSE (MIT) + docs/clean-room.md (method, reference-only projects, third-party material).
- Oracle differential tests in private CI: .github/workflows/oracle.yml (BINK_ORIG_DLL_URL secret), CMake option BINK_REQUIRE_ORIG_DLL=ON.
- Split long functions: BinkOpen 111 lines, bink_do_frame_impl 59, bink_container_open 35, BinkBufferOpen 111. Full CTest pass (36/36).
- Stale docs fixed: README VS 2022, audit_tasks test count, coverage README, README structure.
- Large binaries: kept in git, documented (no LFS, no history rewrite).
- ASan leak detection: detect_leaks=0 removed (unsupported on Win32); leaks covered by g_alloc_live/g_wave_alloc_live.
- Hardcoded E:/ paths removed; CMake uses BINK_ORIG_DLL/env.
- DllMain lazy init (bink_dll_init); ini/log/timer/MessageBox moved to BinkOpen.
- docs/architecture.md added.
- Coverage pin refreshed: 10559/11363 = 92.92%; PendingAudioAccessors.RoundTrip added (unexecuted count 0).

### B. Assessment by category

1. Architecture and structure - acceptable
- Modular split exists: 27 modules in src/, map in docs/MODULE_MAP.md (core/video/audio/platform). Split of binkw32.c (7317 lines) was done.
- Coupling through globals: include/bink_globals.h (12 extern), 92 static g_* in src/*.c, 49 extern declarations in headers; bink_audio_state.c/bink_audio_device.c hold process-wide state (one device per process, as in the original; tests run in separate processes).
- Growth points limited: monolithic functions BinkOpen 602 lines, bink_do_frame_impl 469, bink_container_open 374, bink_audio_decode 263 (bink_audio.c:467).
- DllMain does file I/O (bink_config_load, bink_log_init) and MessageBoxA under the loader lock (bink_lifecycle.c:47-85) - potential deadlock and side effects on LoadLibrary.
- Impact: maintenance and new features are expensive; acceptable for a single developer.

2. Code quality - acceptable
- Comments are detailed and explain original addresses/semantics (src/bink_container.c:213-235, src/bink_pacing.c:377-486) - valuable for parity.
- Almost no TODO/FIXME (only a mention in src/bink_video.c:6).
- DLL builds with /W4 /we4013 /analyze (CMakeLists.txt, target_compile_options(openbinkw32 ...)).
- Style debt: strcpy of constants in src/bink_ddraw.c:1048-1075, 1585-1627 (safe now but fragile); bink_config.c:39-47 uses atoi without range checks; strncpy in bink_config.c:44-47 without an explicit terminator (struct is zero-initialized, but the pattern is fragile).
- Duplication of decode/error-handling logic is high due to reverse engineering; touching it without oracle tests is dangerous.

3. Security - acceptable
- No secrets, keys or .env files found (grep clean).
- No network/DB/web surface; main attack surface is parsing damaged .bik files.
- Parser protections exist: limits NumTracks <= 256, sizes <= 32767, NumFrames <= 2^20 (src/bink_container.c:235-240), frame index validation (bink_container.c:462-478); fuzz + ASan in CI.
- 32-bit DLL builds with /SAFESEH:NO because of MASM (CMakeLists.txt comment); ASan job in CI disables leak detection (ASAN_OPTIONS: detect_leaks=0).
- Legal: LICENSE (MIT) and docs/clean-room.md added; GPL/LGPL references remain reference-only.

4. Testing - good (with caveat)
- 452 TEST(), 36 CTest tests locally; coverage 93.69% (tools/coverage/reference.json), golden PCM, golden frame hashes, fixtures, fake MSS32 (tests/fake_mss32.c).
- Fuzz: --fuzz-container, --fuzz-bits, --fuzz-huffman, --fuzz-audio-coeffs, libFuzzer (container_libfuzzer.c); CI has ASan, libFuzzer, fuzz-smoke (.github/workflows/ci.yml, 4 jobs).
- Caveat: differential tests vs the original run only when BINK_ORIG_DLL is present (CMakeLists.txt:410-445), so they do not run in CI -> parity regressions are not caught. No TIMEOUT properties; longest tests audio_diff_ra2mdre00 ~110 s and audio_api_ra2mdre00 ~55 s.

5. Performance - acceptable
- bench_decode.c, tools/bench/run_bench.sh, tables in docs/benchmarks.md:83-91 (e.g. bik_gray_flag.bik: 79.8 fps ours / 93.5 orig; s04yr-0.bik: 68.9 / 68.9).
- SIMD tiers (SSE2/SSE41/AVX2), config simd=auto (bink_config.c:54-67), scalar fallback.
- No automated perf gate in CI; benchmarks are manual.

6. Reliability and observability - acceptable
- Logging: BINK_LOG/bink.log via env BINK_LOG=1 or binkw32.ini (src/bink_memory.c:140-164), 88 BINK_LOG sites.
- Errors: BinkGetError/BinkSetError through static g_errorString[256] (src/bink_error.c:12-27) - not thread-safe across several handles.
- Timeouts/retry/circuit breaker do not apply (local DLL). There is a background thread with a manual handshake on BinkClose (test CloseHandshakeWaitsForBackgroundThreadAck).
- DLL_PROCESS_DETACH is empty (bink_lifecycle.c:88-89) - resources are freed in BinkClose; this matches the usage model.

7. Dependencies and infrastructure - acceptable
- No runtime dependencies except system DLLs. FFmpeg is used only as an external test oracle for cross-checks, not linked into the DLL.
- CMake 3.28+, MSVC x86 required (MASM in src/*.asm, inline asm in bink_rdft.c).
- CI: GitHub Actions, checkout@v5, upload-artifact@v5, FFmpeg 7.1 pinned with SHA256 (.github/workflows/ci.yml:10-14).
- Hardcoded paths: CMakeLists.txt:413-414 (E:/Git/Proxy_Bink32w/...), CMakeLists.txt:529 (E:/Converted_BIK/third-party), tools/bench/run_bench.sh:26, tools/compare/dct_vs_ffmpeg.ps1:19, tools/run_cmp8_all.sh:4. Works locally but hurts portability.
- No packaging/release/signing of the DLL, no versioning of artifacts.

8. Documentation and DX - acceptable
- README.md (RU+EN), CONTRIBUTING.md, docs/MODULE_MAP.md, docs/abi.md (148 lines, 83 exports), docs/benchmarks.md, docs/fpu-precision.md, docs/audit_tasks.md.
- Mismatches: README.md and CONTRIBUTING.md now agree on VS 2022/17; audit_tasks.md updated to 417 TEST(); the stale Agent.md reference in tools/coverage/README.md is gone.
- LICENSE (MIT) and docs/clean-room.md added.

9. Process and repository hygiene - acceptable
- 221 commits, one author; mixed messages: Add(27), Fix(24), ROADMAP, Blit, coverage: etc. - not Conventional Commits, but meaningful.
- No PR/issue templates, no branching/review rules (one author), no .gitattributes, .clang-format, .editorconfig, pre-commit hooks.
- .gitignore is correct (build*/, ffmpeg-install/, Agent.md, *.log, __pycache__/), working tree clean.
- Large binaries in git: third-party/ra2mdre00.bik 65.6 MB, third-party/s04yr-0.bik 4.0 MB; .git 118 MB.

### C. Prioritized improvement plan

| Priority | Task | Rationale | Estimate | Expected effect |
|---|---|---|---|---|
| P1 | [x] Set TIMEOUT for long CTest tests and label them slow | audio_diff_ra2mdre00 ~110 s, no hang protection | S | CI stability |
| P2 | Replace strcpy of constants with const char*/strncpy_s in bink_ddraw.c:1048-1075,1585-1627 | Fragile pattern | S | Less overflow risk |
| P2 | Validate ranges in bink_config.c:39-47 | atoi without checks; bad ini changes behavior | S | Predictable config |
| P2 | [x] .gitattributes, .clang-format, .editorconfig added; commit convention documented | Uniform style and stable diffs | S | Clean history |
| P2 | [x] Perf gate in CI on bench_decode with a threshold | Benchmarks exist (docs/benchmarks.md:83-91) but no regression control | M | Catch speed regressions |
| P3 | [x] Multi-track: synthetic container tests, real fixture tests/fixtures/s07_p01e_final.bik, and BINK_MULTI_TRACK_BIK override in MultiTrackRealFileIfAvailable | ROADMAP item 4 | M-L | Wider parity confidence |
| P3 | [x] Thread-safety of BinkGetError documented (process-wide limit); global state reviewed | One error buffer per process | L | Correctness with several handles/threads |
| P3 | [x] DLL release pipeline (version, checksums, artifact) | No packaging/signing | M | Ready for shipping |

### D. Quick wins (<= 1 day)

4. [x] Add set_tests_properties(... PROPERTIES TIMEOUT 300) for audio_diff_*/audio_api_* in CMakeLists.txt.
5. [x] Replace strcpy(g_errorBuffer/g_descBuffer, "literal") in src/bink_ddraw.c:1048-1075,1585-1627 with strcpy_s.
6. [x] Add range checks in bink_config.c:39-47 (deblock_passes 1-3, deblock_thresh 4-20, etc.).
7. [x] .gitattributes and .clang-format added.

### E. Long-term initiatives (1-3 months)

- Continuous parity check: private runner with the original DLL, regular runs of cmp8/audio_diff/cmp_alpha over an expanded .bik corpus (hundreds of files, different revisions/resolutions/audio), store results and alert on regressions.
  Status: weekly schedule + manual run added to .github/workflows/oracle.yml. The corpus run covers committed real files plus an optional corpus zip from secret BINK_CORPUS_URL, runs cmp8 and audio_diff per file, fails on any mismatch/timeout and uploads parity-results/parity.log. The corpus includes a 2-track fixture built by tools/compare/make_multitrack_fixture.py from a real stereo 22050 Hz s04yr-0.bik track and a distinct mono 44100 Hz RDFT second track. A large private corpus archive is still needed to reach hundreds of files.
- Core decomposition: staged refactor of BinkOpen, bink_do_frame_impl, bink_container_open into named phases while preserving behavior (under oracle tests); reduce global state, move to per-handle state where ABI allows.
- Thread-safety and errors: remove the shared g_errorString or make it thread-safe, review all process-wide switches (devices, DirectDraw, sound driver) and document limits.
- Release process and repo: move large binaries to LFS/artifacts, set up release builds of the DLL with checksums and version, add PR/issue templates and review rules.
- Test base expansion: multi-track .bik fixtures (synthetic and real), longer scheduled fuzz campaigns, perf regression on bench_decode.

### F. What NOT to do

- Do not copy code from GPL/LGPL projects listed in AGENTS.md (read only as reference).
- Do not rewrite MASM/x87 code (src/*.asm, bink_rdft.c) for "portability" or "modernity" - bit-exactness depends on computation order (docs/fpu-precision.md).
- Do not change the audio path and blit/decode algorithms without running oracle tests (cmp8, audio_diff, cmp_alpha).
- Do not bring web/microservices/containers/databases/telemetry into a native Windows DLL - it does not fit the project.
- Do not refactor for style in hot code and do not remove "strange" branches that mirror original behavior (size/flag checks) without confirmation on real files.
- Do not introduce heavy frameworks or external dependencies into the DLL itself - the project claims no dependencies besides system ones.

### G. Known limitations (documented)

- ASan on Win32 + SEH: false stack-buffer-overflow reports after caught faults; handled via child process + `__asan_handle_no_return`.
- cmp8 FROMMEM on `bik_gray_flag.bik` and `bik_rdft_dc.bik`: original reads uninitialized heap memory; our output is deterministic.
- `bik_dct_dc.bik`: cmp8 crashes during probing in this environment.

Not verified (needs clarification): actual context (team, stage, criticality, deadlines), license terms, real shipping security requirements. Private CI with the original DLL is configured and verified. Effort estimates are relative (S/M/L).
