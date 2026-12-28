# openbinkw32

[English](README.md) | **Русский** | [中文](README.zh.md)

[![C11](https://img.shields.io/badge/C-11-blue.svg)]() [![MASM](https://img.shields.io/badge/Assembly-MASM-lightgrey.svg)]() [![CMake](https://img.shields.io/badge/CMake-3.28%2B-blue.svg)]() [![Windows](https://img.shields.io/badge/Windows-Win32%20x86-lightgrey.svg)]() [![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[![CI](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml)
[![Oracle differential tests](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml)
[![Fuzz campaign](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml)
[![Performance](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml)

Чистовая реимплементация `binkw32.dll` 1.0q (RAD Game Tools Bink Video) на C11
и MASM для Windows x86. Это drop-in замена: читает и декодирует Bink 1.x
`.bik` файлы, совпадает с оригинальной DLL по ABI (83 экспорта) и не тянет
сторонние runtime-библиотеки. Готовая DLL использует только системные DLL
Windows и статический CRT MSVC (`/MT`).

Это независимая реализация. Проект не аффилирован с RAD Game Tools и Epic
Games и не одобрен ими.

## Возможности

- Декодирование видео Bink 1.x: DCT/IDCT, motion vectors, Huffman/VLC
  битстримы, dirty rects, масштабирование, серый кадр и alpha-плоскости, фильтр
  деблокинга.
- Байт-в-байт YUV→RGB блит для поддерживаемых форматов и поверхностей, а также
  `BinkBuffer*` и fallback-пути DirectDraw/GDI.
- Аудио-декодер RDFT и DCT с бит-точным PCM, несколько аудиодорожек,
  отложенная запись звука, вывод через waveOut, DirectSound и Miles
  (`MSS32.DLL`).
- Поведение оригинальной 1.0q сохранено: пейсинг кадров, пропуск кадров,
  переход по ключевым кадрам (`BinkGoto`), строки ошибок и слоты
  summary/stat.
- В самой DLL нет внешних зависимостей. FFmpeg и GoogleTest нужны только для
  тестовых сверок; декодера FFmpeg в DLL нет.

Список экспортов — в `docs/abi.md`, устройство модулей — в
`docs/architecture.md`, краткая карта модулей — в `docs/MODULE_MAP.md`.

## Требования

- Windows, Visual Studio 2022 (MSVC 17) или новее, инструменты x86 (Win32) и
  MASM (`ml.exe`).
- CMake 3.28 или новее и конфигурация генератора `Win32`.
- Python 3 — опционально: нужен для генерации multi-track фикстуры в CTest.
- Опционально: `MSS32.DLL` для пути Miles; FFmpeg только для тестовых сверок
  звука и кадров; оригинальная `binkw32_1.0q.dll` для дифференциальных тестов
  (проприетарная, в репозиторий не входит).

## Сборка

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Результат:

- `build\bin\Release\binkw32.dll` — drop-in DLL.
- `build\bin\Release\binkw32.pdb` — отладочные символы к этой DLL.

Release остаётся оптимизированным (`/O2 /GL`, линковка `/LTCG`), но собирается
с символами (`/Zi` + `/DEBUG`, `/OPT:REF /OPT:ICF`), чтобы OpenCppCoverage и
отладчик видели функции и строки `src/`. В DLL записывается только имя
`binkw32.pdb` (`/PDBALTPATH`). Ресурс версии генерируется CMake из
`src/version_info.rc.in`; версия по умолчанию `1.0.0.0`, меняется через
`-DBINK_VERSION=a.b.c.d` (каждая часть ≤ 65535).

Основные опции CMake:

| Опция | По умолчанию | Назначение |
|---|---|---|
| `BUILD_TESTS` | `ON` | Собирать GTest-наборы и регистрировать CTest |
| `ENABLE_ASAN` | `OFF` | Сборка с MSVC AddressSanitizer |
| `BINK_VERSION` | `1.0.0.0` | Версия DLL в формате `a.b.c.d` |
| `BINK_ORIG_DLL` | пусто | Путь к оригинальной `binkw32_1.0q.dll` |
| `BINK_REQUIRE_ORIG_DLL` | `OFF` | Ошибка configure, если нет оригинальной DLL |
| `BINK_FFMPEG_EXE` / `BINK_FFMPEG_DIR` | автоопределение | FFmpeg для сверок |
| `BINK_REQUIRE_FFMPEG` | `OFF` | Ошибка configure, если нет FFmpeg |
| `BUILD_LIBFUZZER` | `OFF` | Собрать libFuzzer-харнесс для clang-cl |

## Установка

Замените оригинальную `binkw32.dll` в каталоге игры на эту `binkw32.dll`. DLL собрана со статическим CRT и не требует VCRUNTIME140 или
`api-ms-win-crt-*`. `binkw32.pdb` нужен только для читаемых crash dump и
покрытия (см. `docs/crash-dumps.md` про WER LocalDumps). Настройка и логирование работают через `binkw32.ini` рядом с DLL
(см. ниже).

## Тесты

Все тесты запускаются через CTest. При `BUILD_TESTS=ON` (по умолчанию) из
`build\`:

```powershell
ctest -C Release --output-on-failure
```

Есть шесть GTest-бинарников; каждый работает в отдельном процессе, потому что
waveOut, DirectSound, DirectDraw и звуковая система Bink — process-wide
переключатели:

| Бинарник | Что проверяет |
|---|---|
| `openbinkw32_tests` | 472 теста GTest (415 `TEST`, 57 `TEST_F`), исходники компилируются напрямую. Контейнер, битстрим, Huffman, VLC, видеодекодер, блит, RDFT, аудио, golden-кадры и PCM, конфиг, переключение масштаба. |
| `openbinkw32_apitests` | Публичный API через `LoadLibraryA` + `GetProcAddress`, экспорты, waveOut, Miles-загрузчик с фейковой `MSS32.DLL`. |
| `openbinkw32_realtests` | Живые DirectSound и DirectDraw; пропускаются, если устройств нет. |
| `openbinkw32_nolat` | Miles-загрузчик с `MSS32.DLL` без `_AIL_digital_latency@4`: fallback на 64 мс и скриптованные отказы `memAlloc`. |
| `openbinkw32_csrace` | Гонка первого обращения к аудио-критической секции (`BinkSetSoundOnOff` из нескольких потоков). |
| `openbinkw32_miles` | Реальный `.bik` через фейковую `MSS32.DLL`: PCM доходит до `_AIL_load_sample_buffer`, включая 8-битную дорожку. |

Два harness-инструмента тоже регистрируются в CTest, если есть фикстуры:

- `test_dll_api` загружает `binkw32.dll`, находит экспорты по имени и ординалу
  и открывает `.bik`.
- `test_bink_player` декодирует короткое окно кадров реального `.bik` через DLL.

Ещё CTest регистрирует проверки `audio_correctness` (дайджесты PCM через API и
внутренний путь), включая обе дорожки реальной фикстуры
`red_alert_movie.bik`, `audio_crosscheck_*` против golden PCM,
`make_audio_fixtures_*`, сгенерированную `multitrack_fixture` и
`audio_vs_ffmpeg_*`, когда есть FFmpeg. При наличии FFmpeg, Python 3,
закоммиченных тестовых роликов и `BINK_ORIG_DLL` CTest регистрирует 37
тестов; `audio_diff_yuri_movie` и `cmp8_goto_keyframe` — 2 теста, которым
нужна оригинальная DLL. Аудио-тесты
проверяют и публичный путь дорожки, и внутренний декодер, включая бит-точный
golden PCM и FNV-1a дайджесты для больших реальных файлов.

### AddressSanitizer

MSVC ASan (`/fsanitize=address`) собирается отдельно. Он ловит выходы за
границы, use-after-free и перекрывающиеся `memcpy`; `/GL` и `/LTCG` в такой
сборке отключаются, а рантайм ASan копируется рядом с бинарниками сам:

```powershell
cmake -B build-asan -G "Visual Studio 17 2022" -A Win32 -DENABLE_ASAN=ON
cmake --build build-asan --config Release
ctest --test-dir build-asan -C Release --output-on-failure `
  -R "^(openbinkw32_tests|openbinkw32_apitests|openbinkw32_realtests|openbinkw32_nolat|openbinkw32_csrace)$"
```

Под ASan два теста `HugeHeight*` пропускаются: 32-битный процесс не может
зарезервировать их многогигабайтную shadow-память. LeakSanitizer
(`detect_leaks`) не поддерживается MSVC ASan на Win32; утечки проверяют
счётчики аллокаций в тестах (`g_alloc_live`, `g_wave_alloc_live`) и CI job
`leak-check` под Dr. Memory (см. `docs/leak-check.md`).

Локальный скрипт `tools\ci.ps1` запускает Release-фазу и ASan-гейт:

```powershell
.\tools\ci.ps1 -SkipAsan                 # Release + полный CTest
.\tools\ci.ps1                          # Release + ASan
.\tools\ci.ps1 -Asan                     # только ASan-гейт
.\tools\ci.ps1 -Generator "Visual Studio 17 2022"
```

### Аудио и golden-проверки

`tools/compare/audio_correctness.c` проверяет декодер тремя способами:

- `--api` идёт через публичный API (`BinkOpenTrack` + `BinkGetTrackData`) и
  хэширует PCM, который получает приложение. Видит только дорожки с gate-битом
  `0x8000`, поэтому DCT-дорожки отклоняются.
- `--internal` читает аудио-пакеты из контейнера и вызывает внутренний декодер,
  хэшируя все декодированные сэмплы. Это единственный путь для DCT-дорожек.
- `--dump OUT.pcm` пишет interleaved s16le PCM (только с `--internal` и
  `--track N`).

Файлы `tests/golden/*.pcm` — эталонный вывод оригинальной DLL байт-в-байт (для
синтетических фикстур — из коэффициентов). `AudioGolden.*` сверяет
синтетические фикстуры; `AudioGoldenRealContent.*` пинят FNV-1a дайджест,
число сэмплов, rate, каналы и тип преобразования для `yuri_movie.bik`.

### Дифференциальные проверки с оригинальной DLL

`cmp8` сравнивает кадры, dirty rects и слоты статистики байт-в-байт с
оригинальной DLL 1.0q. На проходных фикстурах он должен печатать `checked 1657
combos, 0 failed` (448 статических, 600 multiframe, 609 frommem). `audio_diff`
сравнивает декодированный PCM по дорожкам и должен давать bit-exact результат.
`tools/compare/frame_dump.c` и `frame_oracle.py` сверяют кадры с FFmpeg.

Запуск:

```powershell
cmake --build build --config Release --target cmp8 audio_diff
.\build\Release\audio_diff.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
.\build\Release\cmp8.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
```

Известные исключения `cmp8` (`bik_gray_flag.bik`, `bik_rdft_dc.bik`,
`bik_dct_dc.bik`) описаны в `docs/audit_tasks.md`: оригинальная DLL читает
неинициализированную память или падает при probing, это не ошибки нашего
декодера. `tools/compare/run_corpus.sh` гоняет `cmp8` по каталогу файлов.
`tools/compare/make_multitrack_fixture.py` собирает 2-дорожечный файл из
`third-party/yuri_movie.bik`: реальная стерео-дорожка 48000 Гц и отдельная моно
44100 Гц RDFT-дорожка. `tests/multitrack_fixture.cmake` запускает генератор в
CTest и проверяет, что обе дорожки декодируются с разными метаданными и PCM.
`tests/fixtures/red_alert_movie.bik` — реальная 2-дорожечная запись `BIKi`
(2843 кадра, дорожки 48000 Гц стерео и 24000 Гц моно). `audio_internal_multitrack` и
`audio_api_multitrack` закрепляют обе дорожки, `MultiTrackRealFixture`
проверяет метаданные контейнера, а `MultiTrackSeekMatchesSequential` сверяет
видео и PCM обеих дорожек при переходах `BinkGoto` вперёд и назад с
последовательным декодированием.

## Workflow

| Workflow | Запуск | Что делает |
|---|---|---|
| `.github/workflows/ci.yml` | Push в `master`, pull request | Release-сборка с закреплённым FFmpeg 7.1 и полный CTest (`build-test`); Release ASan и тесты (`asan`); libFuzzer-прогон контейнера clang-cl (`libfuzzer`); Debug fuzz smoke на закоммиченных фикстурах (`fuzz-smoke`); проверка утечек при open/close под Dr. Memory (`leak-check`). |
| `.github/workflows/oracle.yml` | Push, PR, еженедельно в понедельник 03:00 UTC, вручную | При заданном `BINK_ORIG_DLL_URL` собирает `cmp8`/`audio_diff` и запускает три oracle-теста CTest на push/PR. По расписанию и вручную также гоняет `cmp8` и `audio_diff` по `third-party/*.bik`, `tests/fixtures/bik_alpha_real.bik`, `tests/fixtures/red_alert_movie.bik`, сгенерированной 2-track фикстуре и `.bik` из опционального zip-архива `BINK_CORPUS_URL`. Лог загружается артефактом `parity-results`. Без секрета job пропускается. |
| `.github/workflows/perf.yml` | Еженедельно в понедельник 03:00 UTC, вручную | Бенчмарк `bench_decode` на `third-party/yuri_movie.bik` (252 кадра, surface 10) с порогом 50 fps. |
| `.github/workflows/fuzz-campaign.yml` | Еженедельно в воскресенье 04:00 UTC, вручную | Release-сборка с ASan и длинная кампания: 2000 итераций контейнера, по 200000 итераций битстрима и Huffman, 50 итераций аудио-коэффициентов и 100 итераций аудио-декода. Лог пишется в `fuzz-logs/campaign.log` и загружается артефактом `fuzz-campaign`. |
| `.github/workflows/release.yml` | Вручную (`workflow_dispatch`) | Вход `tag` (обязательный) и `version` в формате `a.b.c.d` (по умолчанию из цифр тега, например `v1.2.3` → `1.2.3.0`). Собирает Win32 Release DLL, проверяет ресурс версии, считает SHA-256 для DLL и PDB, загружает артефакт `binkw32-<tag>` и публикует GitHub Release с `binkw32.dll`, `binkw32.pdb` и `checksums.txt`. |

Секреты и переменные для опциональных workflow:

- `BINK_ORIG_DLL_URL` — URL оригинальной DLL (для asset приватного релиза
  используйте API-ссылку на asset). Опционально: `BINK_ORIG_DLL_SHA256`,
  `BINK_ORIG_DLL_TOKEN` (по умолчанию `GITHUB_TOKEN`).
- `BINK_CORPUS_URL` — опциональный URL zip-архива с дополнительными `.bik`
  для еженедельного корпуса oracle. Опционально: `BINK_CORPUS_SHA256`,
  `BINK_CORPUS_TOKEN`.
- Переменная репозитория `FUZZ_ASAN` — значение `1` включает ASan в CI job
  `fuzz-smoke`.

Репозиторий публичный. Минуты GitHub Actions для публичных репозиториев
бесплатны в пределах опубликованных лимитов GitHub. Актуальные лимиты и
ставки — в документации GitHub по биллингу Actions.

## Конфигурация и логирование

`binkw32.ini` читается из папки рядом с DLL. Секция `[openbinkw32]`
поддерживает ключи:

| Ключ | По умолчанию | Примечание |
|---|---|---|
| `deblocking` | `0` | Ненулевое значение включает фильтр деблокинга. |
| `deblock_passes` | `2` | Ограничивается диапазоном 1–3. |
| `deblock_thresh` | `12` | Ограничивается диапазоном 4–20; больше — сильнее. |
| `blit_mode` | `10q` | `10q` — конверсия оригинальной 1.0q; `27g` — конверсия 2.7g с таблицами dither. |
| `simd` | `auto` | `auto`, `off`, `sse2`, `sse41` или `avx2`. |
| `log` | `0` | `1` включает `bink.log`; `BINK_LOG=1` тоже включает лог. |

Логирование по умолчанию выключено: оригинальная DLL лог не
пишет, а включение замедляет декод (~124 сайта `fprintf`). При включении
`bink.log` пишется рядом с EXE (fallback — рабочая директория).

## Производительность

`tools/bench/bench_decode.c` измеряет максимальную скорость декодирования (и
опционально блита) для любой сборки `binkw32`. Замеры на Intel Core i3-10100 /
Windows 10, MSVC 19.44 Release:

| Файл | openbinkw32 без блита | оригинал 1.0q без блита | openbinkw32 с блитом | оригинал 1.0q с блитом |
|---|---:|---:|---:|---:|
| `bik_gray_flag.bik` (1920x820) | 65.8 fps | 65.6 fps | 64.9 fps | 32.8 fps |
| `yuri_movie.bik` (1920x1080) | 75.6 fps | 75.8 fps | 74.6 fps | 39.7 fps |

Это ориентировочные цифры, а не бенчмарк-сьют; детали и команды
воспроизведения — в `docs/benchmarks.md`. CI-гейт требует не ниже 50 fps на
`yuri_movie.bik`.

## Структура проекта

```
include/                 Публичный API и заголовки модулей
src/                     Реализация DLL (C11 + MASM-ядра RDFT)
  binkw32.c              Остальной API и общее состояние
  bink_lifecycle.c       DllMain, BinkOpen/BinkOpenWithOptions, BinkClose
  bink_container.c       Заголовок .bik, таблица дорожек, FrameOffsets
  bink_video.c           Вход в кадр, плоскости, серый fallback
  bink_video_decoder.c   Видеодекодер: DCT/IDCT, motion, Huffman/VLC
  bink_blit.c            YUV→RGB блит, масштабирование, dither
  bink_deblock.c         Деблокинг
  bink_pacing.c          Пейсинг, пропуск кадров, таймер
  bink_audio.c           Аудиодекодер (DCT/RDFT)
  bink_audio_state.c     Состояние аудио-дорожек
  bink_audio_pending.c   Кольцевой буфер отложенного аудио
  bink_audio_device.c    Вывод waveOut, DirectSound, Miles
  bink_bitstream.c       Читатель битстрима
  bink_huffman.c         Декодирование Huffman
  bink_vlc.c             Variable-length codes
  bink_rdft.c            RDFT (MASM-ядра bitrv2, cftb1st, cft_old,
                         rftbsub, rftfsub)
  bink_ddraw.c           DirectDraw и BinkBuffer
  bink_thread.c          Фоновый IO-поток
  bink_cs.c              Аудио-критическая секция
  bink_timer.c           RADTimerRead
  bink_config.c          Чтение binkw32.ini
  bink_error.c           API ошибок
  bink_info.c            Summary/info API
  bink_memory.c          Аллокатор и логирование
  bink_stubs.c           Низкоуровневый API и заглушки
  exports.def            83 экспорта DLL
  version_info.rc.in     Шаблон ресурса версии (генерируется CMake)
tests/                   GTest-наборы, фикстуры, golden PCM, CTest-скрипты
tools/                   Harness, сравнение, фаззинг, бенчмарк, покрытие
third-party/             Необязательные игровые сэмплы (см. THIRD_PARTY_NOTICES.md)
docs/                    ABI, архитектура, карта модулей, clean-room,
                         бенчмарки, точность FPU, задачи аудита, проверка
                         утечек, crash-дампы
```

`third-party/yuri_movie.bik`
— предоставленный пользователем сэмпл. Права остаются у владельца.
См. `THIRD_PARTY_NOTICES.md`. Список сторонних материалов и метод чистой комнаты —
в `docs/clean-room.md`.

## Лицензия

MIT — см. `LICENSE`. Сторонние материалы сохраняют свои условия; подробности
и правила для контрибьюторов — в `docs/clean-room.md` и `CONTRIBUTING.md`.
