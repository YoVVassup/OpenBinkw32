# openbinkw32 — Roadmap

This file tracks the current state, completed work and open follow-ups. Update
the snapshot and the open items when work lands.

## Current snapshot (2026-12-30)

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
- The bitstream, audio coefficient and audio decode fuzz modes compare the
  inlined fast bit readers against the slow readers on the same input. The
  audio modes link a slow-bit-path copy from `tools/fuzz/audio_slow.c` and
  require identical return values, bitstream state, coefficients and PCM.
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
- `bink_decode_plane` loop and dirty-map cleanup (2026-12-30):
  - Removed redundant per-block flush/`seenNonSkip` work and reordered the
    SCALED test. Paired decode-only A/B gains were -2.3% yuri, -1.2%
    red_alert and -0.6% ra2; surface 10 (decode + 565 blit) kept -1.1% to
    -1.6% paired median.
  - Dirty-row dirty-map marking (row pointers `dirtyRow0`/`dirtyRow1` and
    `markCx`): paired A/B gains were -1.02% and -1.46% on two yuri runs,
    -1.20% red_alert and -1.11% ra2. Surface 10 (decode + 565 blit) kept the
    gain at -1.69% yuri, -0.59% red_alert and -2.14% ra2.
  - Rejected: per-block logging trims (+0.42% full / +0.67% narrow on yuri;
    +0.83% full on red_alert) and the unsigned range check (mixed: -0.94%
    yuri / +0.06% red_alert after dirty-row; earlier neutral +0.10% / -0.03%).
  - Correctness: `golden_hash` matched baseline on all six checked cases;
    focused dirty-rect and decode-plane tests ran 21 tests (20 passed, 1
    pre-existing skip). Details in `docs/benchmarks.md`.
- 565 blit row tail in AVX2 (2026-12-31): `blit_row_565_avx2` now handles a
  row tail with one overlapping 16-pixel AVX2 block at `outW - 16` instead of
  the scalar table (widths >= 16). Paired A/B on surface 10 (120 frames, 16
  pairs): `ra2.bik` median_ms -4.83% (12/16 wins), `red_alert_movie.bik`
  -1.64% (10/16 wins). All six golden hashes and `cmp8` (1657/0 on yuri and
  ra2) matched. Details in `docs/benchmarks.md`.
- Full-width SKIP run single memcpy (2026-12-31): `copy_skip_run` uses one
  `memcpy(dst, src, 8 * stride)` when `blocks * 8 == stride`. Retested on
  ra2 and red_alert surface 10, 32 pairs (120 frames): ra2 `median_ms` -2.24%
  (30/32 wins, wall -3.2 ms), red_alert paired median +0.09% (16/32 wins,
  wall -0.2 ms, unchanged). Golden hashes and `cmp8` (1657/0 on yuri and ra2)
  matched; full tests 393 ran (391 passed, 2 pre-existing skips). Kept on the
  ra2 win with no red_alert regression. Details in `docs/benchmarks.md`.
- DCT `bits == 0` specialization (2026-12-31): `read_dct_coeffs` now runs the
  `bits == 0` pass in a specialized inline helper with one-bit leaf/sign
  reads instead of variable shifts. Golden hashes, `cmp8` (1657/0 on yuri and
  ra2) and full tests (393 ran, 391 passed, 2 pre-existing skips) matched.
  Two paired A/B runs (surfaces 0/10, 120 frames) won on surfaces 0 for
  yuri (-1.91% / -1.34%), ra2 (-4.65% / -5.53%) and red_alert (-1.86% /
  -2.85%). yuri surface 10 confirmed at 300 frames: -1.37% paired median
  (14/20 wins). Details in `docs/benchmarks.md`.
- 16x16 dirty cell AVX2 path for 565 blit (2026-12-31):
  `blit_yuv_to_rgb565` calls `blit_cell16_565_avx2` for full 16x16 plain-565
  cells, keeping AVX2 constants across all 16 rows instead of per-row setup.
  Golden hashes, `cmp8` (1657/0 on yuri and ra2) and full tests (393 ran, 391
  passed, 2 pre-existing skips) matched. Paired A/B on surface 10, two
  20-pair runs: ra2 -9.58% / -10.69% (19/20, 14/20 wins), red_alert -7.50% /
  -10.61% (19/20, 18/20 wins). Kept. Details in `docs/benchmarks.md`.
- Rejected experiments (2026-12-31), all bit-exact, none kept; details in
  `docs/benchmarks.md` (`Rejected experiments (2026-12-31)`):
  - 64-bit bitstream reader (`BINKBITSTREAM.bits`, `BinkHuffAcc.bits`,
    `_dctBits`, 8-byte refills): slower in every paired A/B run on yuri 252
    surface 0 (6 pairs); the 2026-12-24 whole-stream attempt was also +8.0%
    wall. The 32-bit accumulator stays. A two-level Huffman LUT is not needed
    because every tree has `maxbits <= 7`.
  - Local bundle pointers in `bink_decode_plane` (inline u8/s8/s16 reads
    instead of `get_value(dec, ...)`): golden hashes and `cmp8` matched.
    Paired A/B (16 pairs, surfaces 0/10): yuri surface 10 +1.26% (6/16 wins),
    ra2 +1.05% / +0.21% (4/16, 5/16), red_alert +0.37% / -0.65% with wall
    +1.3 / +2.2 ms. No stable win; reverted.
  - PGO (`/GENPROFILE` + `/USEPROFILE`): 440/440 functions optimized, golden
    hashes and `cmp8` (1657 combos) matched. Trained on yuri surface 0 only:
    +0.060 ms `median_ms` (16 pairs), `AGGRESSIVE` +0.053 ms (8 pairs). Trained
    on yuri, ra2 and red_alert surfaces 0/3/10: yuri surface 0 +0.122 ms
    (2/12 wins), ra2 surface 0 +0.020 ms (1/12 wins), ra2 surface 10 -0.009 ms
    (no wall change). The same multi-file profile with
    `/USEPROFILE:AGGRESSIVE`: yuri surface 0 +0.284 ms (0/12 wins), ra2
    surface 0 +0.025 ms (3/12 wins), ra2 surface 10 +0.010 ms (5/12 wins).
    No consistent gain; PGO (including aggressive) is not used and
    `CMakeLists.txt` is unchanged.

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


## Оптимизация и улучшение качества (новая дорожная карта, 2026-12-28)

Сводный инженерный разбор, объединяющий советы Gemini, Qwen и правки автора.
Все численные оценки — ориентировочные, их нужно подтвердить профилировщиком
на реальных файлах.

### 0. Архитектурный принцип: два режима через `binkw32.ini`

| Режим | Назначение | Требование |
|---|---|---|
| `strict_1.0q` (по умолчанию) | Бит-точное совпадение с оригинальной `binkw32.dll` 1.0q | Проходит `cmp8` и `audio_diff` без единого байта расхождения |
| `enhanced` (опционально) | Ускорение и/или улучшение картинки | Не обязан быть bit-exact, но не должен ломать API |

Правило: всё, что меняет хотя бы один бит выхода, — только в `enhanced` и только по явному флагу.
Всё, что ускоряет без изменения выхода (LUT, SIMD с идентичным округлением, PGO,
многопоточность с детерминированной сборкой), — можно и в `strict`, но каждый такой
путь обязан проверяться `cmp8`/`audio_diff` в CI.

### 1. Профилирование — до любых оптимизаций

- Прогнать `yuri_movie.bik` (1080p) **и** реальные ролики RA2/YR (640×480, 800×600)
  через VTune / VS CPU Usage / Superluminal.
- Отдельно замерить распределение времени: `bink_huffman`, `bink_video_decoder`
  (IDCT vs motion vs SKIP/FILL/PATTERN), `bink_blit`, `bink_rdft`.
- Добавить микро-бенчмарки на Google Benchmark для отдельных функций (blit, IDCT,
  Huffman) с фиксацией разрешения и SIMD-уровня.
- Профилировать **оба** разрешения: на 640×480 доля накладных расходов на кадр
  (заголовок, таблицы, вызовы API) выше, а доля пиксельной работы ниже.

### 2. Оптимизация производительности

#### 2.1. Двухуровневый LUT Хаффмана + 64-битный bitstream reader

**Проверено 2026-12-31, отклонено, не повторять без новых данных**
(подробности в `docs/benchmarks.md`, `Rejected experiments (2026-12-31)`).

- Primary-таблица на 8–9 бит (`peek_bits(8)` → один доступ в плоскую таблицу
  256/512 записей `{symbol, code_len}`).
- Для кодов длиннее 8 бит — переход во вторичную подтаблицу.
- 64-битный аккумулятор `uint64_t bitbuf` с подгрузкой 32 бит только при
  `bits_left < 32` (branchless на 32-битном x86).

Ожидаемый эффект: **20–40% ускорения чистого декодирования**. Алгоритм декодирования
не меняется, меняется только способ чтения битов. Обязательная проверка через `cmp8`.

Результат: двухуровневый LUT не нужен — у всех деревьев Bink `maxbits <= 7`,
текущий LUT на 7 бит уже окончательный. 64-битный читатель (2026-12-24 и
2026-12-31) бит-точен, но медленнее: +8.0% wall на yuri surface 0 в первом
варианте и медленнее в каждой паре во втором (6 пар, yuri 252 surface 0).
32-битный аккумулятор оставлен.

#### 2.2. PGO (Profile-Guided Optimization)

**Проверено 2026-12-31, отклонено, не повторять без новых данных**
(подробности в `docs/benchmarks.md`, `Rejected experiments (2026-12-31)`).

- `/GL` + `/LTCG:PGINSTRUMENT` → прогон тестов и реальных видео →
  `/LTCG:PGOPTIMIZE`.
- В CI: отдельная сборка с PGO, прогон `cmp8`/`audio_diff`.
- Профиль должен сниматься на репрезентативном наборе (1080p + 640×480 + разные
  ревизии `BIKf`–`BIKk`).

Ожидаемый эффект: **5–15%**. PGO-бинарник надо обязательно проверять через `cmp8` —
агрессивная перестановка ветвей или векторизация цикла компилятором иногда меняет
порядок FP-округлений.

Результат: `/GENPROFILE` + `/USEPROFILE` применил профиль к 440/440 функциям
(100% инструкций), `golden_hash` и `cmp8` (1657 комбинаций) совпали. Обучение
только на yuri surface 0: +0.060 ms `median_ms` (16 пар), `AGGRESSIVE` +0.053 ms
(8 пар). Обучение на yuri, ra2 и red_alert (surface 0/3/10): yuri surface 0
+0.122 ms (2/12 побед), ra2 surface 0 +0.020 ms (1/12), ra2 surface 10 -0.009 ms
(без изменения wall). Тот же профиль с `/USEPROFILE:AGGRESSIVE`: yuri surface 0
+0.284 ms (0/12 побед), ra2 surface 0 +0.025 ms (3/12), ra2 surface 10 +0.010 ms
(5/12). Устойчивого выигрыша нет; PGO (включая aggressive) не используется,
`CMakeLists.txt` не менялся.

#### 2.3. SIMD для IDCT 8×8 и режимов блоков (FILL / PATTERN / RUN / MOTION)

- IDCT 8×8: SSE2 (`_mm_madd_epi16` / `pmaddwd`) и AVX2.
- FILL: `_mm_set1_epi8` + `_mm256_storeu_si256`.
- PATTERN: разворачивание 8-битной маски через `pshufb` (SSSE3) или LUT.
- RUN: заполнение через SIMD-цикл.
- MOTION с усреднением половинных пикселей: `pavgb` (SSE2) /
  `_mm256_avg_epu8` (AVX2).

Ожидаемый эффект: **2–4× на IDCT-части** (15–25% общего ускорения);
**4–8× на FILL/PATTERN/RUN/MOTION**.

Риски:
- Для `strict_1.0q` SIMD-реализация IDCT обязана повторять точные сдвиги и
  округления оригинала.
- Выровненные загрузки (`load_si256`) только для внутренних буферов, которые мы
  сами аллоцируем (`alignas(32)` / `_mm_malloc`). Входные буферы из
  `BinkCopyToBuffer` принадлежат игре — для них только `loadu`.
- Проверка `OSXSAVE`/`XGETBV` для AVX2 (иначе `#UD` на старых ОС).
- Для новых путей (деблокинг, дизеринг, билинейный апскейл) bit-exact не
  требуется — SIMD можно писать свободно.

#### 2.4. Zero-copy для SKIP через in-place декодирование

Декодировать кадр в тот же буфер, где лежит предыдущий кадр. Для SKIP-блоков
`memcpy` не нужен. В статичных сценах (брифинги с говорящими головами в RA2)
доля SKIP достигает **60–80%**.

Ожидаемый эффект: **10–30% на статичных сценах**.

Риски:
- Конфликт с двойной буферизацией: при `prev` и `cur` — разных буферах
  zero-copy не работает. In-place меняет семантику (нельзя сохранить
  предыдущий кадр для других целей).
- Проверить, не полагается ли API на сохранность предыдущего кадра.

Условие: только если профиль показывает, что `memcpy` SKIP-блоков заметен.

#### 2.5. Многопоточное декодирование полос (slice decoding)

Резать кадр на горизонтальные полосы, декодировать IDCT параллельно в пуле
потоков, собирать результат в **детерминированном** порядке (тогда bit-exact
сохраняется тривиально). `binko` для Bink 2 использует именно async slice
decoding.

Ожидаемый эффект: **почти линейное масштабирование до 4 ядер** на 1080p
(2–3× на 4-ядерном CPU), но **только выше порога по размеру кадра**. На 640×480
накладные расходы на синхронизацию могут съесть выигрыш.

Риски:
- Накладные расходы на синхронизацию на маленьких разрешениях — нужен порог
  (например, включать только при ширине > 1024).
- Пул потоков надо интегрировать с существующим `bink_thread.c`.
- Потребление памяти растёт на число потоков × размер полосы.

#### 2.6. Branchless bitstream reader (без 64-битного аккумулятора)

Как минимум убрать проверки на каждом чтении, оставив одну проверку
`bits_left < 32` на подгрузку. Часть п. 2.1, но отдельно: даже без LUT
Хаффмана даёт **5–10%**.

#### 2.7. Кэш-локальность: SoA, prefetch — осторожно

- **SoA vs AoS:** для таблиц VLC/Huffman, которые читаются последовательно и
  малы (влезают в L1), перестройка в SoA может не дать ничего или навредить.
  SoA имеет смысл для векторов движения или коэффициентов, обрабатываемых
  векторно. Применять точечно, после профилирования.
- **Prefetch (`_mm_prefetch`):** на современных CPU аппаратный prefetcher часто
  уже справляется с последовательным доступом к макроблокам, а ручной prefetch
  может навредить. Только после VTune по счётчикам L1/L2 miss.

Ожидаемый эффект: от **0% до 10%**, сильно зависит от контента и CPU. Не в
приоритете.

#### 2.8. Векторизация аудио RDFT/DCT (x87 → SSE) — проверить до начала

Gemini предлагал перенести бабочки БПФ с x87 на SSE «с сохранением идентичного
округления». x87 работает с 80-битным расширенным форматом внутри, SSE — с
32-битным float. Если оригинальный MASM-код использует x87 в extended
precision, SSE-версия не сможет дать побитово идентичный результат.

Что делать сначала: проверить, в каком формате работает оригинальный MASM-код
(x87 extended / float32 / double). Если float32 — SSE безопасен. Если x87
extended — оптимизация возможна **только в `enhanced` режиме**.

Ожидаемый эффект: **5–15% на аудио-части**, что в общем времени декодирования
видео обычно **1–3%**. Не в приоритете.

#### 2.9. Фоновый пайплайнинг во время `BinkWait()` — с оговорками

Пока игра ждёт (`BinkWait()` возвращает 1), декодировать следующий кадр
заранее в фоновом потоке. Тогда `BinkDoFrame()` — мгновенное переключение
указателя.

Ожидаемый эффект: **до 20–30% на геймплее**, если игра действительно простаивает
в `BinkWait()`.

Риски:
- Между кадрами игра может вызывать `BinkSetVolume`, `BinkSetPan`,
  `BinkSetSoundTrack`, `BinkGoto` (seek). Если кадр предсказан заранее, а игра
  сделала `BinkGoto` — предсказанный кадр надо выбросить.
- Флаг «no async» в `BinkOpen` явно запрещает асинхронность — его надо уважать.
- `BinkWait()` у некоторых игр используется как backpressure — агрессивное
  декодирование вперёд вырастет потребление памяти.
- Нужна аккуратная машина состояний и отслеживание всех мутирующих вызовов.

Условие: только если профиль показывает, что игра реально простаивает в
`BinkWait()`. Для RA2/YR это надо проверить отдельно.

#### 2.10. Ускорение деблокинга через AVX2

Обрабатывать несколько границ макроблоков параллельно через AVX2.

Ожидаемый эффект: **2–4× на деблокинге**, но сам деблокинг — не всегда включён.

Дополнение (см. п. 3.4): деблокинг надо **отключать при низком квантователе** —
там нечего сглаживать, а время тратится. Это дешевле и безопаснее, чем ускорять
его AVX2.

### 3. Улучшение качества изображения

Все пункты этого раздела — **только в `enhanced` режиме**, по явному флагу в
`binkw32.ini`, выключены по умолчанию.

#### 3.1. Билинейный chroma upsampling (4:2:0 → 4:4:4)

В 1.0q плоскости U и V имеют разрешение в 2 раза меньше по ширине и высоте, и
при конвертации в RGB они дублируются nearest-neighbor (блок 2×2 пикселя
получает одинаковый цвет). На контрастных красных/синих объектах (лазеры,
интерфейс в RA2/YR) это даёт «лесенки» (chroma aliasing).

Билинейная интерполяция хромы **перед** преобразованием в RGB. Яркостный канал Y
не трогать — чёткость текста и мелких деталей сохраняется на 100%.

Ожидаемый эффект: заметное визуальное улучшение на цветных контурах; почти
бесплатно.

#### 3.2. Исправление цветовой матрицы BT.601 (а не только диапазона)

Исследование FFNx и issue mpv#18388 показали, что Bink 1 (ревизии `BIKf`/`BIKg`,
вероятно и `BIKh`/`BIKi`) **перепутывает местами пары констант в матрице
BT.601**, плюс использует диапазон Y 16–234 вместо 16–235. Современные плееры
на FFmpeg показывают из-за этого неверные цвета, тогда как оригинальная
`binkw32.dll` «ошибается» так же, как энкодер, и ошибки компенсируются.

Опция `color_matrix = bt601_corrected`, которая включает **обе** правки:
- исправленную матрицу (транспонированные коэффициенты);
- растяжение `219/218` для Y.

Важно: Gemini назвал это «color_range = full», но это только половина проблемы.
Если просто растянуть диапазон без исправления матрицы, цвета станут «менее
серыми», но всё равно неправильными. Правильная опция должна включать **и**
матрицу, **и** диапазон.

Ожидаемый эффект: **радикальное улучшение цветопередачи** — глубокий чёрный,
правильные оттенки. Бесплатно (константы в таблице/SIMD).

#### 3.3. Ordered dithering (Байер 8×8) для RGB565/RGB555

RA2/YR рендерят в 16 бит (RGB565/RGB555). Без дизеринга тёмные градиенты в
роликах распадаются на грубые полосы (color banding).

Упорядоченный дизеринг с матрицей Байера 8×8 (или 4×4), векторизованный через
AVX2: добавление матрицы к 8 пикселям одновременно перед сдвигом.

Ожидаемый эффект: заметное улучшение на градиентах (небо, тёмные сцены); несколько
инструкций на пиксель.

Уточнение по Qwen: он упомянул «режим 27g» и «таблицы дизеринга из 2.7g». Надо
проверить, что уже реализовано в 27g-режиме блиттера — возможно, дизеринг там
уже есть.

#### 3.4. Адаптивный деблокинг + пропуск RAW/PATTERN + порог по квантователю

Bink 1 активно использует IDCT 8×8 на низком битрейте, что создаёт сетку на
границах блоков и «звон» (ringing) вокруг резких краёв. Но фиксированные пороги
сглаживают и то, что сглаживать нельзя — логотипы и шрифты, закодированные как
RAW/PATTERN.

- **Пропуск RAW/PATTERN блоков** — не сглаживать их границы.
- **Привязка силы деблокинга к квантователю блока** — если битстрим Bink 1
  содержит информацию о квантовании, использовать её для динамического изменения
  порога. Сильно сжатые блоки фильтруются сильнее, детализированные (низкий QP)
  — нет.
- **Порог по квантователю для включения/выключения:** при низком квантователе
  (высокое качество исходника) деблокинг отключать полностью.
- **Лёгкий деринг (deringing)** — пороговый фильтр внутри 8×8 блоков с высоким
  квантователем (москитный шум вокруг резких краёв).

Ожидаемый эффект: улучшение на низкобитрейтных роликах, сохранение чёткости на
титрах и логотипах, экономия времени за счёт отключения при высоком качестве.

Важно: если в битстриме Bink 1 **нет** информации о квантовании на блок (надо
проверить!), адаптивность придётся эмулировать по косвенным признакам.

#### 3.5. Билинейный/бикубический апскейл (как опция)

Опция `scale_mode = bilinear` (или `bicubic`) в `binkw32.ini`, реализованная на
AVX2.

В `Proxy_Bink32w` nearest-neighbor выбран осознанно (скорость + предсказуемость,
потом DirectDraw всё равно интерполирует). Для OpenBinkw32, который сам выводит
кадр, билинейный вариант имеет смысл — но только как опция, не по умолчанию.

#### 3.6. Дебандинг (debanding)

Мягкий deband с порогами (в open-source обсуждались параметры вроде порог 0.012 /
range 32 / blur) для градиентов.

Не в приоритете — дизеринг обычно даёт больший эффект при меньшей сложности.

### 4. Инструменты и защита от регрессий

| Инструмент | Назначение | Когда использовать |
|---|---|---|
| VTune / VS CPU Usage / Superluminal | Профилирование горячих путей, L1/L2 miss, false sharing | Этап 0 |
| Google Benchmark | Микро-замеры отдельных функций (blit, IDCT, Huffman) | После каждого этапа |
| `cmp8` / `audio_diff` | Bit-exact проверка против оригинальной 1.0q DLL | В CI после каждого изменения в `strict`-пути |
| PGO-профиль | Обучение компилятора на репрезентативном наборе | Отдельная сборка в CI |
| CPU-счётчики (perf / VTune) | Проверка эффекта prefetch и SoA | Только если эти оптимизации планируются |

Oracle-тесты требуют оригинальную `binkw32_1.0q.dll`, поэтому внешним участникам
сложно воспроизвести полную проверку в CI. Стоит предусмотреть «минимальный» путь
проверки без секретов (сравнение с зафиксированными golden-хэшами кадров и PCM).

### 5. Приоритетный план с ожидаемыми эффектами

| # | Шаг | Ожидаемый эффект | Риск для bit-exact | Сложность |
|---|---|---|---|---|
| 0 | Профилирование (1080p + 640×480) | 0% (но предотвращает недели работы не туда) | нет | низкая |
| 1 | Двухуровневый LUT Хаффмана + 64-битный bitstream reader | **20–40%** decode | нет (по построению) | средняя |
| 2 | PGO + проверка через `cmp8` | **5–15%** | низкий (проверяется тестами) | низкая |
| 3 | Проверка x87 vs float32 в аудио | 0% (решение о будущем) | нет | низкая |
| 4 | SIMD IDCT + FILL/PATTERN/RUN/MOTION (SSE2/AVX2) | **15–25%** общего | **средний** (для IDCT в `strict` — только с проверкой) | высокая |
| 5 | Zero-copy SKIP через in-place декодирование | **10–30%** на статичных сценах | нет (данные не меняются) | средняя (архитектурное решение) |
| 6 | Многопоточное декодирование полос (с порогом) | **2–3×** на 1080p, ~0 на 640×480 | нет (детерминированная сборка) | высокая |
| 7 | Опциональные улучшения картинки в `binkw32.ini` | визуальный эффект | нет (только `enhanced`) | средняя |
| 8 | Google Benchmark + защита от регрессий | 0% | нет | низкая |

Порядок: сначала бесплатные по bit-exact и самые крупные резервы (LUT Хаффмана,
PGO), потом SIMD, потом архитектурные изменения, потом визуальные улучшения.

### 6. Что НЕ делать / спорные советы

- «4K-видео» — не про Bink 1. Максимум HD (1080p). Оптимизировать под 4K
  бессмысленно.
- «Переписать MASM на интринсики — компилятор лучше» — спорно. MASM оставить
  эталоном для `strict`; интринсики — для **новых** путей (деблокинг, дизеринг,
  апскейл), где bit-exact не требуется. Для IDCT в `strict` — только с проверкой
  через `cmp8`.
- «Motion compensation — самая частая операция» — проверить профилировщиком. Для
  RA2 доминируют SKIP/FILL, а не motion.
- «SoA даст 10–15%» — цифра с потолка, применять точечно после профилирования.
- «Prefetch в циклах» — только после VTune по счётчикам L1/L2 miss, иначе можно
  навредить.
- «Color_range = full» — только половина проблемы. Нужна **и** исправленная матрица
  BT.601, **и** растяжение диапазона.
- «Перенести RDFT с x87 на SSE» — сначала проверить формат оригинала (x87
  extended / float32 / double). Если extended — только `enhanced`.
- «Дизеринг для 27g» — уточнить, что уже реализовано в 27g-режиме, чтобы не
  предлагать сделанное.

### 7. Итоговая рекомендация

Начните с **шагов 0–2** (профилирование → LUT Хаффмана → PGO). Это даёт
**25–50% ускорения декодирования** при **нулевом риске для bit-exact** и не
требует переписывания существующих MASM-ядер. После этого профилировщик покажет,
стоит ли идти в SIMD IDCT (шаг 4), in-place SKIP (шаг 5) и многопоточность
(шаг 6) — или резерв уже исчерпан.

Визуальные улучшения (шаг 7) можно делать параллельно, они не конфликтуют с
оптимизациями и не влияют на `strict`-режим. Самое заметное из них —
**исправленная матрица BT.601 + диапазон** (п. 3.2), затем **билинейный chroma
upsampling** (п. 3.1) и **дизеринг для 16-бит** (п. 3.3).

### Статус шага 0 (2026-12-29)

- Профилирование выполнено через WPR/xperf (VTune в окружении не установлен):
  результаты и разбивка по `bink_huffman`, `bink_video_decoder`, `bink_blit`,
  `bink_rdft` — в `docs/benchmarks.md`, раздел "Step 0 profile and
  microbenchmarks (2026-12-29)".
- Сняты `yuri_movie.bik` (1920x1080), `ra2.bik` (540x960) и
  `red_alert_movie.bik` (1278x720), surface 0 и 10.
- Реальных роликов RA2/YR 640x480 и 800x600 в репозитории нет. Нужно добавить
  их в корпус и перезапустить `tools/prof/run_profile.sh`.
- Добавлены Google Benchmark микро-бенчмарки для blit, IDCT и Huffman:
  `tools/bench/bench_micro.cpp`, CMake-опция `-DBINK_BUILD_MICROBENCH=ON`.
- Скрипты профилирования: `tools/prof/run_profile.sh` и
  `tools/prof/summarize_xperf.py`.

### Статус шага 1 (2026-12-29, частично)

- Начато с `read_dct_coeffs` и `bink_decode_plane`. Подробности и замеры —
  в `docs/benchmarks.md`, раздел "Step 1 decode hot-path optimization
  (2026-12-29)".
- Ускорены пути чтения битов: `bink_bs_read_bits` читает аккумулятор
  чанками, `DCT_BIT`/`DCT_BITS` и `bs_getbit`/`bs_getbits` сами добирают
  32-битное слово из буфера без вызова. Это дало -2.9% (yuri 1080p,
  decode-only), -4.4% (red_alert), -3.7% (ra2); бит-в-бит совпадает.
- `bink_decode_plane`: SSE2-заливка FILL/16x16, SSE2-копирование RAW, без
  лишнего memset `ublock`, вынос границ плоскости и dirty-map из цикла,
  логирование только при включённом логе.
- 64-битный аккумулятор и двухуровневый LUT Хаффмана не понадобились:
  первый уже был отклонён (+8% на yuri), второй не нужен при `maxbits <= 7`
  и готовом совмещённом LUT.
- Встроенный быстрый путь Хаффмана в `read_colors`/`read_patterns` с локальным
  аккумулятором проверен и отклонён: выигрыша нет (yuri decode-only -0.13%,
  yuri с блитом -0.50%, red_alert -0.47%, ra2 +0.10% против предыдущей
  сборки шага 1) и он дублирует логику добора битов. Код убран; гейт
  лог-проверок `bink_bs_bits_left` на `g_binkLog` оставлен.
- Обход дерева `read_dct_coeffs` перестроен: флаги 4 коэффициентов и листья
  читаются одним окном без ветвления по флагу, при пересечении границы
  аккумулятора добор 4 байт встроен и даёт то же состояние, что эталонные
  `read_bit`/`read_bits`; хвост и ошибка идут по старому пути. Бит-в-бит
  совпадает; замер против предыдущей сборки шага 1: red_alert -3.23%,
  ra2 -3.49%, yuri decode-only -0.73%.
- Локальный аккумулятор и встроенный быстрый путь Хаффмана применены к
  `read_motion_values` и `read_block_types` (включая добор 4 байт при
  пересечении границы аккумулятора и безветвевое чтение знака для ненулевых
  значений в motion). Бит-в-бит совпадает; полный набор тестов 393 (391
  passed, 2 skip). Замер против предыдущей сборки шага 1: yuri decode-only
  -1.43%, red_alert -0.64%, ra2 -0.41%; yuri с блитом +0.04% (в пределах шума).
- Локальный аккумулятор в `read_runs` проверен и отклонён как нейтральный
  (yuri +0.11% / -0.41% на 14/20 парах, red_alert -0.85% / -0.12% на 14/24
  парах, ra2 -0.21%; знак менялся между прогонами). `read_channel_coeffs`
  (аудио) и `read_dcs` не используют Хаффман-код (только фиксированные
  битовые поля), поэтому быстрый путь там неприменим.
- Попытка оптимизации skip-run `memcpy` и IDCT-ядер (шаг 1): в
  `copy_skip_blocks` скан 8 байт за шаг (хвост побайтово), в
  `copy_skip_run` один `memcpy` для 8 строк при равенстве stride и width,
  в IDCT AVX2 `temp[64]` выровнен на 32 байта и используются aligned
  load/store. Бит-в-бит совпадает. Замер против предыдущей сборки шага 1:
  ra2 -4.79%, yuri decode-only -0.57%, red_alert -0.33% (в пределах шума).
- Остаётся: ветвление присутствия узла, 4-позиционный `switch (mode)` и
  скан нулевых слотов в `read_dct_coeffs`. SIMD IDCT (шаг 4) остаётся
  отдельным направлением. `read_runs`, `read_colors`/`read_patterns` быстрый
  путь отклонён как нейтральный.
- Отложенный буфер указателей SKIP-блоков (выделение при инициализации
  декодера, отложенный `copy_skip_blocks`/`copy_block8` до первого
  не-SKIP-блока и подмена указателей плоскостей для кадров из одних SKIP)
  проверен и откачен: парные замеры (8 прогонов, yuri/red_alert/ra2,
  поверхности 0 и 10) не дали ясного выигрыша (pending медленнее на yuri
  поверхность 0 на +21% и на ra2 поверхность 10 на +4%). Оставлен
  непосредственный путь `copy_skip_blocks`/`copy_block8`; поля pending,
  выделение и освобождение удалены.

- Профилирование `yuri_movie.bik` и `ra2.bik` через `bench_hotpaths`: самый
  большой изолированный горячий путь — `bink_audio_decode` (154.348 ms/pass
  для yuri, 22.093 ms/pass для ra2), против 0.980/0.878 ms/frame у
  deblocking. Добавлены локальные inlined fast path `audio_bs_read_bits` и
  `audio_bs_read_bit` в `get_float` и `read_channel_coeffs` с fallback на
  медленный путь; бит-в-бит совпадает. Замер `bench_hotpaths`: yuri
  154.348 -> 116.356 ms/pass (-24.6%), ra2 22.093 -> 19.937 ms/pass
  (-9.8%). Проверки: `AudioGolden` 3 passed, полный набор 393 (391 passed,
  2 skip), `golden_hash` не изменился. Pinned A/B `bench_decode --tracks`
  (10 пар, один CPU, высокий приоритет): yuri -1.80%, ra2 0.00%.

- Отклонённый подход для аудио: чтение `width + 1` бит за один вызов
  (`coeff` + знак) в `read_channel_coeffs`. Он неверен, потому что знак
  читается только при `coeff != 0`; при `coeff == 0` лишний бит съедался.
  Оставлен вариант с отдельным чтением `width` бит и знака только для
  ненулевого коэффициента.

- Общий inlined fast path чтения битов вынесен в
  `include/bink_bitstream.h` (`bink_bs_read_bits_fast`,
  `bink_bs_read_bit_fast`) и подключён во всех вызовах `src/` (аудио,
  Хаффман, DCT/residue, обёртки bitstream); медленные функции оставлены
  fallback. Размер Win32 Release DLL: 343552 -> 345600 байт (+0.60%).
  Pinned A/B против сборки с аудио-локальным fast path: ra2 surface 10
  -2.05%, ra2 surface 0 -1.76%, yuri surface 10 -2.07%. Аудио-выигрыш
  сохранён (`bench_hotpaths` yuri 113-115 ms/pass, ra2 19.8-20.2 ms/pass).
  Тесты: 393 (391 passed, 2 skip); `golden_hash` ra2 surface 10, 60 кадров
  `0xDEEAA4E0B786AC54` совпадает. Подробности — в `docs/benchmarks.md`,
  раздел "Step 1 continuation: shared bitstream fast path (2026-12-30)".
