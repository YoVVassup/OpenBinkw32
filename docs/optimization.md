# 16-bit blit optimization status

The roadmap item "Optimize 16-bit blit (555/565/655) and non-zero offsets
after profiling" is not implemented. No profiling was performed in this
environment, and the blit paths (src/bink_blit.c) are already heavily
optimized (table-driven, SSE2 and AVX2 row functions). A change without
profiling data would risk bit-exactness for no measured gain.

Any future change must be guarded by `cmp8`, golden-frame hashes
(tests/test_golden_frames.cpp) and `BinkBlit.*` tests, and must show a
measured improvement in `bench_decode` / the perf matrix (docs/benchmarks.md).
