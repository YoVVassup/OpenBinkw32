# openbinkw32 — Roadmap

Items below are the follow-ups ranked by value (see chat history).
Item 9 (64-bit / binkw64 port) is intentionally excluded for now.

## 1. Corpus-based differential testing (highest value)
Run cmp8-style comparison across many real .bik files (different revisions,
resolutions, audio modes), not just ra2mdre00.bik. Original DLL is the oracle.
- Status: started — corpus runner script added (tools/compare/run_corpus.sh). cmp8 SEH guard was tried and removed: it masked real bugs in cmp8 itself. The runner already survives a cmp8 crash via its exit code.

## 2. Fuzz the container parser (BinkOpen) on malformed files
Hostile header/track-table/frame-index mutations. Already have container_fuzz;
expand corpus and ASan coverage.
- Status: in progress (existing tool).

## 3. Expand fuzz corpus and ASan long-playback runs
More iterations, more inputs, leak detection on long files.
- Status: planned.

## 4. Multi-track audio and pending-write tests on real files
Validate audio path on files with several tracks and varied sample rates.
- Status: planned.

## 5. Dirty-rect / BinkGetRects correctness vs original
Comparative test; games depend on it for render optimisation.
- Status: planned.

## 6. Alpha plane handling tests
Cover bik_alpha_real and other alpha fixtures; separate code path.
- Status: done — cmp8 now exercises alpha via 32A/32RA surfaces on bik_alpha_real.bik. Verified our APlane is non-null and byte-identical to FFmpeg's alpha output. Original DLL's 32A output produces transparent (0) alpha, differing from ours/FFmpeg; documented as a known discrepancy (original does not expose alpha through 32A blit the same way).

## 7. Threaded IO path coverage
Exercise BINKNOTHREADEDIO off and background prefetch under load.
- Status: planned.

## 8. Performance benchmark vs original DLL
Measure decode throughput (frames/sec) on real files.
- Status: planned.

## 10. ABI/API documentation
Document exports, flags, plane layout for users and contributors.
- Status: planned.
EOF