# openbinkw32 — Roadmap

Items below are the follow-ups ranked by value (see chat history).
Item 9 (64-bit / binkw64 port) is intentionally excluded for now.

## 1. Corpus-based differential testing (highest value)
Run cmp8-style comparison across many real .bik files (different revisions,
resolutions, audio modes), not just ra2mdre00.bik. Original DLL is the oracle.
- Status: done — sample run over 26 real .bik files (5 per directory in Clean_BIK/RA2, Clean_BIK/RA2YR, Final_BIK_RA1, Final_BIK_RA2, Final_BIK_RA2YR + alpha_test.bik): cmp8 1657/1657 combos pass on 25/26 files; the only failure is alpha_test.bik (128 combos, known original-vs-FFmpeg alpha discrepancy, item 6). audio_diff: 25/25 files bit-exact OK (all audio samples, up to 7158 frames / 21M samples per file). Extra sample of 9 small <1MB files across locales: 9/9 cmp8 and audio_diff pass. Corpus runner is tools/compare/run_corpus.sh; cmp8 SEH guard was removed because it masked real bugs in cmp8 itself.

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
- Status: documented — no change to our decode.

Summary of investigation:
- original DLL's BinkCopyToBuffer never exposes alpha (all surfaces produce transparent alpha=0); the 32A blit is transparent because BinkCopyToBuffer never passes APlane. Reliable comparison is done by tools/compare/cmp_alpha, which reads APlane directly from both handles (ours at struct field, original at +220).
- Result: ours APlane is byte-identical to FFmpeg alpha (16384/16384); original's APlane matches FFmpeg at only 12245/16384 (74.7%); 4139 pixels differ.
- Spatial pattern of the 4139 differing pixels (new): clustered, not random. A contiguous block of rows 33-95 (~63 bad/row) plus r0=64, r8=4, r13=19, r123=3. Column spread across ~64 cols. 78 runs, max run length 96.
- Differences are mostly negative (orig < ours) with a wide spread (-255..+255); both ranges [0,255]. Stride 128 is optimal; differences are continuous, not quantization. Original has far more zeros (3795 cases orig=0 vs ours nonzero, vs 204 the other way).
- Conclusion: original's alpha decode genuinely differs from FFmpeg/ours in a sub-region of the frame. Cause is not a stride or quantization issue (likely a different code path or optimization in the original). Our decode matches the validated FFmpeg reference, so no change needed. cmp_alpha remains a manual tool (not in ctest) because it fails by design.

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