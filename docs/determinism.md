# Determinism of uninitialized-memory fixtures

Fixtures `bik_gray_flag.bik`, `bik_dct_dc.bik` and `bik_rdft_dc.bik` exercise
paths where the original Bink 1.0q DLL reads uninitialized memory, so its
output is not reproducible across runs or machines.

## What we test

`GoldenFramesTest.DeterministicDecodeUninitializedMemoryFixtures`
(tests/test_golden_frames.cpp) decodes each fixture twice in one process and
asserts the resulting 64-bit FNV-1a hashes match. This pins our own output as
deterministic and catches regressions in our decode/blit paths.

## Why no external decoder comparison

The referenced decoders (`centrevilletech/bink-decoder`,
`1372704087/Bink-Decoder`) are not available in this build environment, and
building them is out of scope for this repository. Their output on these
fixtures would also differ from ours by construction, because they do not
reproduce the original DLL's uninitialized-memory reads. Comparing against them
would measure decoder divergence, not correctness.

The golden-frame hashes in `tests/test_golden_frames.cpp` are the comparison
against the original DLL where its output is stable (see
`tools/compare/cmp8.c` and `tools/compare/golden_hash.c`). For the three
fixtures above, only internal determinism is asserted.
