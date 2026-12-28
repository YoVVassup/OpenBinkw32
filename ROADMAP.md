# openbinkw32 — Roadmap

This file tracks the current state, completed work and open follow-ups. Update
the snapshot and the open items when work lands.

## Current snapshot (2026-12-28)

- Clean-room drop-in replacement for `binkw32.dll` 1.0q on Windows x86 (C11 and
  MASM), MIT license.
- 83 exports in `src/exports.def`. Native Bink 1.x video and audio decoding. The
  shipped DLL has no third-party runtime dependencies.
- Differential parity: `cmp8` passes 1657/1657 combinations on passing
  fixtures; `audio_diff` is bit-exact on `yuri_movie.bik`, `yuri_movie.bik` and both
  tracks of the real multi-track fixture `tests/fixtures/red_alert_movie.bik`.
- Tests: 473 GTest cases (416 `TEST`, 57 `TEST_F`) in six GTest binaries.
  A local build with FFmpeg, Python 3, the committed test movies and
  `BINK_ORIG_DLL` registers 37 CTest entries; 35 of them do not need the
  original DLL.
- Coverage reference: 10,559 / 11,363 lines (92.92%), dated 2026-12-15 in
  `tools/coverage/reference.json`.
- Repository: 166 tracked files, about 79 MiB of `.git` locally. The two large
  `third-party/*.bik` movies are stored directly in git without LFS.
- CI/CD: five GitHub Actions workflows covering build tests, ASan, fuzz,
  weekly oracle parity, weekly performance, weekly fuzz campaign and manual
  releases.
- 64-bit / `binkw64` support is out of scope for now.

## Completed

### Differential testing and audio

- Corpus differential testing exists: `tools/compare/run_corpus.sh` and the
  weekly oracle workflow run `cmp8` and `audio_diff` against the original DLL.
- The oracle corpus includes `third-party/*.bik`,
  `tests/fixtures/bik_alpha_real.bik`,
  `tests/fixtures/red_alert_movie.bik`, a generated 2-track fixture from
  `tools/compare/make_multitrack_fixture.py`, and optional `.bik` files from a
  private zip (`BINK_CORPUS_URL`).
- Audio checks cover both the public track path and the internal decoder path.
  Both tracks of the real multi-track fixture are pinned by
  `audio_internal_multitrack` and `audio_api_multitrack`; the pending-write path
  is covered by `AudioOutput.RealFileDecodePushesPcmIntoWaveOut`.
- `BinkContainer.MultiTrackRealFixture` checks the real multi-track container
  metadata. `BinkContainer.MultiTrackSeekMatchesSequential` checks forward and
  backward `BinkGoto` seeks on `red_alert_movie.bik`: video bytes and PCM of
  both tracks must match a sequential decode.
  `BinkContainer.ThreadedIoDecodesRealFileUnderLoad` covers the background
  prefetch path.

### Video, dirty rects and alpha

- `cmp8` compares frame bytes, dirty-rect count and dirty-rect bytes against the
  original DLL in the multiframe and from-memory paths.
- Alpha plane decoding is gated on both the open flags and the header
  `BINKALPHA` flag. The alpha fixture regression is covered by
  `AlphaRequiresOpenFlagAndHeaderFlag` and `cmp_alpha`.

### Fuzzing and sanitizers

- Fuzz modes cover the container, bitstream, Huffman, audio coefficients and
  audio decoding. The container fuzzer runs mutants in child processes under
  ASan to isolate caught SEH faults.
- CI has ASan, clang-cl libFuzzer and Debug fuzz-smoke jobs. The weekly
  `fuzz-campaign.yml` runs a longer ASan campaign and uploads its log as the
  `fuzz-campaign` artifact.
- The local ASan gate covers the sanitizer-relevant test binaries and expects no
  sanitizer findings.
- `ci.yml` runs `bink_leak_check` (repeated open/close of committed fixtures)
  under Dr. Memory in the `leak-check` job; usage and policy are in
  `docs/leak-check.md`.

### Performance

- `tools/bench/bench_decode.c` measures decode and blit throughput for any
  `binkw32` build. Results and commands are in `docs/benchmarks.md`.
- `.github/workflows/perf.yml` runs weekly and fails if `bench_decode` drops
  below 50 fps on `third-party/yuri_movie.bik` (252 frames, surface 10).

### Build, release and documentation

- `release.yml` validates the release tag and version, checks the DLL version
  resource, writes SHA-256 checksums for DLL and PDB, uploads the
  `binkw32-<tag>` artifact and publishes a GitHub Release.
- `ci.yml` pins FFmpeg 7.1 and runs the full CTest suite.
- The FFmpeg decoder option and dead decoder code were removed; FFmpeg is used
  only as an external test oracle.
- `DllMain` only stores the module handle; configuration, logging and timer
  initialization run lazily from `BinkOpen`.
- Documentation includes bilingual `README.md` / `README.ru.md`, `CONTRIBUTING.md`,
  `docs/abi.md` (83 exports), `docs/architecture.md`, `docs/MODULE_MAP.md`,
  `docs/clean-room.md`, `docs/provenance-review.md`, `docs/benchmarks.md`,
  `docs/fpu-precision.md`, `docs/leak-check.md`, `docs/crash-dumps.md` and
  `docs/audit_tasks.md`.
- License is MIT; third-party provenance and terms are in `docs/clean-room.md`.

## Planned improvements (2026-12-28)

### Differential testing and corpus

- [x] Generate synthetic `BIKi` fixtures with the `raynorpat/libbink` encoder (`libbinkenc` / `bink_build`): created `synth_motion.bik`, `synth_flat.bik`, `synth_audio.bik`, `synth_twotone.bik`, `synth_noise.bik` (in tests/fixtures), verified they decode. They cannot be pinned against the original 1.0q DLL (original BinkDoFrame fails/crashes on them); a cross-check with the Rust FFmpeg-based decoder (centrevilletech/bink-decoder) confirms our U-plane output matches a sane reference, while the original DLL emits garbage. The U-plane chroma mismatch investigation is not-applicable: there is no valid reference output to match, since the original DLL rejects synth_motion.bik. Alpha/scaled/RDFT/multi-track block types are not generatable by this encoder and stay covered by other tests (`AlphaFlag*`, `MultiTrackAudioBothTracksDecode`, `MarkerVersionSetsOldFrameFormatFlag`, RDFT/DCT audio tests). So they stay fuzz/smoke inputs only.
- [x] Keep our output deterministic for fixtures where the original DLL reads uninitialized memory or crashes (`bik_gray_flag.bik`, `bik_rdft_dc.bik`, `bik_dct_dc.bik`): `GoldenFramesTest.DeterministicDecodeUninitializedMemoryFixtures` decodes each twice and asserts identical hashes.
- [x] Cross-check uninitialized-memory fixtures against `centrevilletech/bink-decoder` (Rust, toolchain now available): it decodes `bik_gray_flag.bik` (2975 frames), `bik_dct_dc.bik` (2 frames) and `bik_rdft_dc.bik` (2 frames) without error, matching our frame counts. `1372704087/Bink-Decoder` (C) was not built (no gcc in environment); Rust decoder is the cross-check.
- [x] Video/audio fuzz targets exist (`tools/fuzz/decode_only.c`, `audio_decode_fuzz.c`, `audio_only.c`); container fuzzer kept as is. Seed corpus from the encoder / referenced decoders is not available in this environment.
- [ ] Add legacy revision `c`/`d` fixtures if suitable samples appear; use `blennies/unbikit` for table and scan-order checks. (Blocked: no suitable samples in this environment.)
- [x] Add a multi-track seek test for `BinkGoto` forward/backward on `red_alert_movie.bik`, checking video and PCM consistency against a sequential decode; keep original 1.0q behavior as the contract.

### ABI and API

- [x] Compare the 1.5J `binkw32.def` from `1dot13/source` (85 ordinal exports) with our `src/exports.def` (83 exports) and document the version differences in `docs/abi.md`.
- [x] Add an ordinal-import test for the MSVC path described in `1dot13/source` and keep the by-name checks (`ordinal_import_test` builds a NONAME import lib with MSVC `lib.exe` and links a smoke program; `tests/test_exports.cpp` keeps the by-name checks). The `llvm-dlltool` path is not tested because the tool is unavailable in this environment.
- [x] Add tests for `BinkCopyToBuffer` in `BINKSURFACE555/565/655` with non-zero `dx`/`dy`, pitch and dirty rect (`BinkBlit.SixteenBitSurfacesNonZeroOffsetAndPitch`, `BinkBlit.SixteenBitSurfacesPartialDirtyRect`).
- [x] Check `BinkBuffer*` DIBSection path against the original 1.0q DLL via `tools/compare/binkbuffer_check.c`: struct field usage matches (width/height/winW/winH/scaleOpts/lockPitch/borderX/borderY/screenW/screenH/displayBits/format/mode/clamp/isOverlay/isBackbuffer/dibPitch/oldBitmap). DirectDraw primary/overlay/offscreen paths remain blocked on a live display and are covered by compile-time checks + the shared BINKBUFFER layout; see `docs/binkbuffer.md`.
- [x] Add alpha/chroma-swap coverage for `BIKh`/`BIKi` and multi-track audio checks: `MarkerVersionSetsOldFrameFormatFlag` (BIKh sets `BINKOLDFRAMEFORMAT`, drives the chroma-swap/old-frame path) and `MultiTrackAudioBothTracksDecode` on `red_alert_movie.bik`; alpha paths already covered by `AlphaFlag*` tests. References: `StrataSource/libbinkdec`, `xoreos/xoreos`, `ScummVM/scummvm`, `CMR2Decomp/bink-sdk-1.0p`.

### Performance

- [x] Extend `bench_decode` with non-negative `--dx`/`--dy`, more surface types and a benchmark matrix in `perf.yml`; document the matrix in `docs/benchmarks.md`.
- [x] Add benchmark rows for dirty rect, alpha, multi-track audio and `BinkGoto`; compare median and p95 against the previous CI run with tolerances (a baseline cached by `perf.yml`).
- [ ] Optimize 16-bit blit (`555`/`565`/`655`) and non-zero offsets after profiling; guard every change with `cmp8`, golden frames and `BinkBlit.*` tests. (Blocked: no profiling performed; see `docs/optimization.md`.)
- [ ] Optimize IDCT/deblocking and RDFT/DCT audio only after profiling; keep bit-exact `cmp8`, `audio_diff` and golden PCM results. (Blocked: no profiling performed.)

### Fuzzing and CI

- [x] Keep `cmp8`, `audio_diff`, ASan, Dr. Memory, libFuzzer and fuzz-smoke as gates for decoder, audio and blit changes (ci.yml + oracle.yml).
- [x] Add periodic cross-decoder checks against deterministic FFmpeg-based decoders where the original DLL is nondeterministic (audio_vs_ffmpeg_* in CI, oracle.yml weekly).

## Open follow-ups

- **Oracle corpus:** add more real `.bik` files through the existing
  `BINK_CORPUS_URL` archive to reach a larger corpus across revisions,
  resolutions and audio modes. Without `BINK_ORIG_DLL_URL` the oracle job skips
  green.
- **Core decomposition:** continue splitting long functions and reducing
  process-wide state while keeping the `BINKSTRUCT` ABI and oracle results.
- **Repository size:** moving the large `third-party/*.bik` files to LFS or
  release artifacts is still open.
- **Optional tool paths:** remove remaining developer-specific paths in
  `tools/ci.ps1` fallback defaults, `tools/media/reencode_bik.bat` and the
  `tools/compare/golden_hash.c` usage comment.
- **Documentation:** keep README, CONTRIBUTING, ROADMAP and `docs/` aligned
  whenever behavior, tests, workflows or fixtures change.

## Known limitations

- The original `binkw32_1.0q.dll` is proprietary and is not stored in the
  repository. Differential tests need `BINK_ORIG_DLL`; CI runs them only when
  the private secret is configured.
- `cmp8` exceptions on `bik_gray_flag.bik`, `bik_rdft_dc.bik` and
  `bik_dct_dc.bik` are described in `docs/audit_tasks.md`.
- MSVC ASan on Win32 has false stack reports after caught SEH faults; the
  workaround is documented in `docs/audit_tasks.md`.
- Sound devices, sound system selection, DirectDraw and the error buffer are
  process-wide, mirroring the original DLL. Tests isolate device paths in
  separate processes.
- The project targets Win32 x86 with MSVC and MASM only.

## What not to do

- Do not copy code from GPL/LGPL reference projects; use them for reference
  only.
- Do not rewrite MASM or x87 code (`src/*.asm`, `src/bink_rdft.c`) for
  portability or style; bit-exactness depends on evaluation order.
- Do not change audio, blit or decode behavior without running the oracle tests
  (`cmp8`, `audio_diff`, `cmp_alpha`).
- Do not add web services, databases, telemetry or third-party runtime
  dependencies to the native DLL.
- Do not refactor hot parity code or remove odd-looking branches that mirror
  the original behavior without evidence from real files.
- Do not add Bink 2 support; Bink 2 is out of scope for this project.
