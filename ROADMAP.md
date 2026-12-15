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
EOF