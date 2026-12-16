# openbinkw32

Чистовая реимплементация `binkw32.dll` 1.0q (RAD Game Tools Bink Video) на C11.
Drop-in замена: читает и декодирует Bink-видео, совместима по API с оригинальной
DLL, без внешних зависимостей (только KERNEL32/USER32/WINMM/GDI32).

## English

openbinkw32 is a clean-room reimplementation of `binkw32.dll` 1.0q (RAD Game Tools
Bink Video) in C11. It is a drop-in replacement: it reads and decodes Bink video,
matches the original DLL API, and has no external dependencies (only
KERNEL32/USER32/WINMM/GDI32).

Build with Visual Studio 2022 (MSVC 17) or later and CMake 3.28+:

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Run all tests:

```powershell
cd build
ctest -C Release --output-on-failure
```

## Сборка

Требуется Visual Studio 2022 (MSVC 17) или новее, компонент C/C++, и CMake ≥ 3.28.

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Результат: `build\bin\Release\binkw32.dll` и `build\bin\Release\binkw32.pdb`.
Release остаётся оптимизированным (`/O2 /GL`, линковка `/LTCG`), но собирается с
символами (`/Zi` + `/DEBUG`): без `binkw32.pdb` рядом с DLL OpenCppCoverage не
разложит строки по `src/`, а отладчик не покажет имена функций. Дед-стрип при
этом сохранён (`/OPT:REF` + `/OPT:ICF`), а в саму DLL записывается только имя
`binkw32.pdb` (`/PDBALTPATH`), без абсолютного пути сборки.

## Тестирование

Восемь независимых бинарников (каждый — отдельный процесс, потому что
устройства waveOut/DirectSound/DirectDraw и sound-драйвер Bink —
process-wide одноразовые переключатели):

| Бинарник | Что проверяет |
|---|---|
| `openbinkw32_tests` | Unit-тесты. Исходники компилируются напрямую, без DLL. Внутренние алгоритмы: контейнер, blit, bitstream, Huffman, RDFT, VLC, декодер видео. |
| `openbinkw32_apitests` | API через `LoadLibraryA` + `GetProcAddress`. Экспорты DLL, waveOut-вывод, Miles-загрузчик (fake MSS32.DLL). |
| `openbinkw32_realtests` | DirectSound / DirectDraw на живом оборудовании. Пропускаются на WDDM/виртуалках без устройств. |
| `openbinkw32_nolat` | Miles-загрузчик против `MSS32.DLL` без `_AIL_digital_latency@4`: fallback на 64-мс заглушку и скриптованные отказы `memAlloc`. Своя копия DLL и свой `MSS32.DLL`. |
| `openbinkw32_csrace` | Гонка первого обращения к аудио-CS: K потоков одновременно вызывают `BinkSetSoundOnOff(b, 0)`. |
| `openbinkw32_miles` | Miles-вывод: реальный `.bik` через fake MSS32.DLL — декодированный PCM доходит до `_AIL_load_sample_buffer` без искажений, в том числе для 8-битной дорожки (масштабирование s16-кольца в u8). Свой процесс: sound-драйвер ставится один раз на процесс. |
| `test_dll_api` | Смоук загрузчика: `LoadLibraryA("binkw32.dll")`, резолв экспортов по имени и ординалу, открытие файла. |
| `test_bink_player` | Декодирование реального `.bik` через DLL, покадровый прогон. |

Запуск всех через CTest:

```powershell
cd build
ctest -C Release --output-on-failure
```

### AddressSanitizer

Отдельная сборка с MSVC ASan (`/fsanitize=address`) ловит выходы за границы,
use-after-free и перекрывающиеся `memcpy`. ASan несовместим с `/GL`/`/LTCG`
(в этой сборке они отключаются); рантайм ASan копируется рядом с тестовыми
бинарниками автоматически:

```powershell
cmake -B build-asan -G "Visual Studio 17 2022" -A Win32 -DENABLE_ASAN=ON
cmake --build build-asan --config Release
cd build-asan
ctest -C Release --output-on-failure -R "^(openbinkw32_tests|openbinkw32_apitests|openbinkw32_realtests|openbinkw32_nolat|openbinkw32_csrace)$"
```

Два теста `HugeHeight*` пропускаются под ASan: 32-битный процесс не может
зарезервировать shadow-память под их многогигабайтные запросы.

Поиск утечек (LSan, `detect_leaks`) не поддерживается MSVC ASan на Win32:
рантайм печатает `detect_leaks is not supported on this platform`. Поэтому
`ASAN_OPTIONS` не задаёт `detect_leaks`, а утечки ловят счётчики аллокаций
в тестах (`g_alloc_live` в `test_bink_container.cpp`, `g_wave_alloc_live` в
`test_audio_output.cpp`).

Обычный прогон `tools\ci.ps1` теперь выполняет обе фазы — Release + полный
ctest и ASan + все тестовые бинарники (unit, API, real-file, no-latency, CS-race;
только `test_bink_player` и `test_dll_api` остаются вне гейта), — поэтому
регрессии памяти ловятся автоматически:

```powershell
.\tools\ci.ps1            # Release-тесты + ASan-гейт
.\tools\ci.ps1 -SkipAsan  # только Release (быстрый локальный прогон)
.\tools\ci.ps1 -Asan      # только ASan-гейт
```

Или по отдельности (из `build\tests\Release\`):

```powershell
.\openbinkw32_tests.exe
.\openbinkw32_apitests.exe
.\openbinkw32_realtests.exe
```

Игрок:

```powershell
cd build\Release
.\test_bink_player.exe "E:\Git\openbinkw32\third-party\ra2mdre00.bik" 120
```

### Аудио: golden PCM и audio_correctness

`tools/compare/audio_correctness.c` — утилита для проверки аудио-декодера:

- `--api` — ходит через публичный API (`BinkOpenTrack` + `BinkGetTrackData`),
  хэширует PCM, который получает приложение. Видит только треки, проходящие
  gate `0x8000` (DCT-треки отклоняются).
- `--internal` — читает аудио-пакеты из контейнера напрямую и гонит их
  через `bink_audio_*`, хэширует все декодированные сэмплы. Единственный путь
  для DCT-треков.
- `--dump OUT.pcm` — записывает сырой interleaved s16le поток (только с
  `--internal` и `--track N`).

Закоммиченные golden PCM-файлы (`tests/golden/*.pcm`) — эталонный вывод
оригинальной DLL, проверенный `audio_diff` (bit-exact). C++-тесты
`AudioGolden.*` в `openbinkw32_tests` сверяют декодер с ними байт-в-байт.

Для реальных роликов PCM слишком большой (~21 МБ на `ra2mdre00.bik`), поэтому
`AudioGoldenRealContent.*` пинят FNV-1a дайджест, число сэмплов, rate, число
каналов и тип трека вместо самих файлов. Дайджест покрывает каждый сэмпл —
сверка остаётся бит-в-бит, без допуска. Значения сняты `audio_correctness
--internal` и подтверждены `audio_diff` против orig 1.0q
(10 522 260 + 740 880 сэмплов, bit-exact).

```powershell
cmake --build build --config Release --target openbinkw32_tests
cd build\tests\Release
.\openbinkw32_tests.exe --gtest_filter="AudioGolden*"
```

### CI (GitHub Actions)

Workflow `.github/workflows/ci.yml` запускает три джобы:

- **build-test** (windows-2022): сборка Release, полный `ctest` (включая
  golden PCM-тесты и audio_diff при наличии orig DLL).
- **asan** (windows-2022): сборка Release с `/fsanitize=address`, запуск
  unit + API + Miles + CS-race + test_dll_api + test_bink_player под ASan.
- **fuzz-smoke**: сборка Debug, фаззинг-смоук на закоммиченных фикстурах,
  проверка `audio_correctness` на всех committed `.bik`.

> **Примечание:** `cmp8` и `audio_diff` требуют оригинальную `binkw32_1.0q.dll`
> (проприетарная), поэтому в публичном CI пропускаются. Локально запускаются
> при наличии DLL по стандартным путям или через `BINK_ORIG_DLL`.
>
> Для приватного CI есть отдельный workflow `.github/workflows/oracle.yml`:
> разместите DLL в asset приватного релиза этого репозитория и задайте
> секрет `BINK_ORIG_DLL_URL` — API-ссылку на asset
> (`https://api.github.com/repos/<owner>/<repo>/releases/assets/<id>`;
> для приватного релиза обычная ссылка `/releases/download/...` даёт 404).
> Необязательный секрет `BINK_ORIG_DLL_SHA256` проверяет хеш DLL. Токен
> `BINK_ORIG_DLL_TOKEN` нужен только для внешнего URL; по умолчанию берётся
> `GITHUB_TOKEN`. Тогда job `oracle-diff` скачивает DLL, собирает `cmp8` и
> `audio_diff` и запускает `audio_diff_ra2mdre00`, `audio_diff_s04yr` и
> `cmp8_goto_keyframe` с `-DBINK_REQUIRE_ORIG_DLL=ON`. Без
> `BINK_ORIG_DLL_URL` job пропускается. Локально: `-DBINK_ORIG_DLL=<path>
> -DBINK_REQUIRE_ORIG_DLL=ON`.
>
> Раз в неделю (и вручную через `workflow_dispatch`) workflow также гоняет
> `cmp8` и `audio_diff` по всему корпусу: закоммиченные `third-party/*.bik`
> и `bik_alpha_real.bik`, сгенерированный multi-track файл
> (`tools/compare/make_multitrack_fixture.py`: реальная стерео-дорожка 22050 Гц
> из `s04yr-0.bik` и отдельная моно 44100 Гц RDFT-дорожка) плюс `.bik` из zip-архива по секрету
> `BINK_CORPUS_URL` (необязательные `BINK_CORPUS_SHA256` и
> `BINK_CORPUS_TOKEN`, по умолчанию `GITHUB_TOKEN`). Лог сохраняется
> артефактом `parity-results`.

Раз в неделю, по воскресеньям в 04:00 UTC (и вручную через `workflow_dispatch`),
workflow `.github/workflows/fuzz-campaign.yml` собирает `fuzz` с ASan в Release
и запускает длинную fuzz-кампанию: `--fuzz-container` — 2000 итераций,
`--fuzz-bits` и `--fuzz-huffman` — по 200000, `--fuzz-audio-coeffs` — 50,
`--fuzz-audio-decode` — 100. Полный лог пишется в `fuzz-logs/campaign.log`
и загружается артефактом `fuzz-campaign`.

### Релиз DLL

Релиз запускается вручную в GitHub Actions: **Actions → Release → Run workflow**.
Вход `tag` (обязательный) задаёт тег будущего релиза, например `v1.0.0`.
Вход `version` (необязательный) задаёт версию DLL в формате `a.b.c.d`.
Без него версия берётся из цифр тега: `v1.2.3` даёт `1.2.3.0`.
Каждая часть версии должна быть не больше 65535.

Workflow собирает `openbinkw32` (Win32, Release, статический CRT), проверяет
версию в ресурсе DLL и падает при расхождении. В артефакт `binkw32-<tag>`
и в GitHub Release входят:

- `binkw32.dll` — собранная DLL;
- `binkw32.pdb` — отладочные символы к этой DLL;
- `checksums.txt` — SHA-256 для DLL и PDB.

### Сравнение с оригиналом (cmp8)

`tools/compare/` содержит утилиты для байт-в-байт сверки с orig 1.0q
(`E:\` или `I:\Git\Proxy_Bink32w\Real\binkw32_1.0q.dll` — берётся первый
существующий; другой путь — через `-OrigDll`/`BINK_ORIG_DLL`). На проходных
фикстурах ключевой прогон — 1657 проверок: 448 статических (8 open ×
[6 surface × 8 copy + YV12 × 8]), 600 multiframe (300 goto-кадров ×
[rects + байт-в-байт]) и 609 frommem (300 кадров × [rects + байт-в-байт] +
9 stat-слотов):

```
video 800x600  buf 1664x2464
multiframe: 300 goto frames checked, 0 bad
frommem: 300 goto frames + 9 stat slots checked, 0 bad

checked 1657 combos, 0 failed
```

Регрессия: на проходных фикстурах **cmp8 должен давать 1657/1657,
0 failed.** Известные исключения (`bik_gray_flag.bik`, `bik_rdft_dc.bik`)
описаны в `docs/audit_tasks.md`, раздел **Known cmp8 limitations**.

### Дифференциальный оракул против FFmpeg (frame_oracle)

`tools/compare/frame_dump.c` и `tools/compare/frame_oracle.py` сверяют наш
декодер с FFmpeg покадрово по CRC на закоммиченных фикстурах
(`third-party/ra2mdre00.bik`, `third-party/s04yr-0.bik`).

Сборка `frame_dump` (обычная конфигурация, без FFmpeg):

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release --target frame_dump
```

Запуск (требуется `ffmpeg.exe`; путь через `--ffmpeg` или переменную `FFMPEG`):

```powershell
$env:FFMPEG = "C:\path\to\ffmpeg.exe"
python tools\compare\frame_oracle.py build\Release\binkw32.dll `
    third-party\s04yr-0.bik build\Release\frame_dump.exe
```

Ожидаемый результат — `checked N frames, 0 mismatches`. Временные файлы
удаляются автоматически (сохранить — `--keep-temp`); ограничить число кадров —
`--max-frames N`.

## Логирование

По умолчанию лог выключен (оригинал не пишет лог-файл; наши ~124 сайта
`fprintf` дали бы ~752K строк и замедлили декод в 4–14 раз).

Включить переменной окружения:

```powershell
$env:BINK_LOG = "1"
```

Пишет `bink.log` рядом с запускаемым EXE (fallback — рабочая директория).

## Конфигурация (`binkw32.ini`)

Файл рядом с DLL. Секция `[openbinkw32]`:

| Ключ | По умолч. | Описание |
|---|---|---|
| `deblocking` | `0` | Фильтр деблокинга: 0=выкл, 1=вкл (иногда ухудшает banding) |
| `deblock_passes` | `2` | Число проходов деблокинга (1–3) |
| `deblock_thresh` | `12` | Порог деблокинга (4–20, выше = сильнее) |
| `use_ffmpeg` | `1` | Использовать FFmpeg-декодер (если собран с `USE_FFMPEG`) |
| `format` | `auto` | `auto` — определять по заголовку, `bink` — только Bink |
| `blit_mode` | `10q` | Конверсия YUV→RGB: `10q` (binkw32 1.0q) или `27g` (2.7g + dither) |

## Структура проекта

```
include/            Публичные заголовки (binkw32.h — структуры, флаги, константы)
                    и модульные заголовки bink_*.h
src/                Реализация
  binkw32.c         Остальной API и общее состояние
  bink_lifecycle.c  DllMain, BinkOpen/BinkOpenWithOptions, BinkClose
  bink_container.c  Парсер заголовка Bink (.bik), треки, FrameOffsets
  bink_video.c      Вход в декодирование кадра, YUV-плоскости, серый кадр
  bink_video_decoder.c  Декодер видео: DCT/IDCT, motion vectors, Huffman/VLC
  bink_blit.c       Конверсия YUV→RGB, масштабирование, dither
  bink_deblock.c    Деблокинг
  bink_pacing.c     Пейсинг, пропуск кадров, таймер
  bink_audio.c      Декодер аудио: DCT/RDFT, бандлы, квантизация
  bink_audio_state.c    Состояние аудио-дорожек
  bink_audio_pending.c  Отложенный аудио-вывод (кольцевой буфер)
  bink_audio_device.c   Вывод звука: waveOut, DirectSound, Miles
  bink_bitstream.c  Потоковый читатель бит
  bink_huffman.c    Huffman-деревья
  bink_vlc.c        Variable-length codes
  bink_rdft.c       Real discrete Fourier transform (аудио)
  bink_rdft_orig.c  Оригинальный RDFT (справочный)
  bitrv2.asm, cftb1st.asm, cft_old.asm, rftbsub.asm, rftfsub.asm
                    MASM-ядра RDFT
  bink_ddraw.c      DirectDraw и BinkBuffer
  bink_thread.c     Фоновый поток
  bink_cs.c         Критические секции (аудио)
  bink_timer.c      RADTimerRead
  bink_config.c     Чтение binkw32.ini
  bink_ffmpeg.c     Опциональный путь через FFmpeg (USE_FFMPEG)
  bink_error.c      Ошибки
  bink_info.c       Информация о файле
  bink_memory.c     Аллокатор и логирование
  bink_stubs.c      Заглушки и низкоуровневый API
  exports.def       Экспорты DLL
  version_info.rc.in Шаблон ресурса версии (генерируется CMake)
tests/              GTest-сьюты + fake_mss32.c (Miles-фикстура)
  fixtures/         .bik-фикстуры (включая malformed и alpha)
  golden/           Эталонные PCM (оригинальная DLL bit-exact; синтетические — из коэффициентов)
  test_audio_golden.cpp  Сверка декодера с golden PCM
tools/
  harness/          test_bink_player, test_dll_api
  compare/          audio_correctness (--api/--internal/--dump), make_audio_fixtures,
                    make_multitrack_fixture.py,
                    audio_diff, audio_crosscheck, cmp8, cmp_alpha, yuv_diff,
                    frame_dump, frame_oracle.py, run_corpus.sh, golden_hash,
                    ffmpeg_crosscheck.cmake, dct_vs_ffmpeg.ps1
  bench/            bench_decode.c, run_bench.sh
  fuzz/             container_fuzz.c
  coverage/         run_legs.py, union.py, classify.py (эталон в reference.json)
  media/            reencode_bik.bat
third-party/        Тестовые .bik файлы (ra2mdre00.bik, s04yr-0.bik — в git)

### Большие тестовые файлы

`third-party/ra2mdre00.bik` (65 597 004 байт, 62,6 МиБ) и
`third-party/s04yr-0.bik` (3 970 748 байт, 3,8 МиБ) лежат в git напрямую, без
Git LFS. На них опираются golden-тесты, `cmp8` и `audio_diff`, а стабильного
внешнего URL для скачивания нет. Из-за них `.git` занимает около 113 МиБ.
История не переписывалась: полный перенос в LFS или удаление из истории
требует force-push и ломает существующие клоны. Не добавляйте новые большие
`.bik` без обсуждения.
docs/               Документация (abi.md, MODULE_MAP.md, benchmarks.md,
                    fpu-precision.md, audit_tasks.md)
```

## Лицензия и происхождение кода

Проект распространяется по лицензии 0BSD (`LICENSE`). Метод чистой комнаты,
список сторонних материалов (Ooura FFT, встроенный логотип Bink, тестовые
`.bik`, опциональный FFmpeg) и правила для контрибьюторов описаны в
`docs/clean-room.md`.

## Зависимости

- **GoogleTest** — подтягивается автоматически через CMake `FetchContent` (v1.15.2).
- **MSS32.DLL** — опционально; без неё аудио-вывод идёт через waveOut/DirectSound.

## Установка

Скопируйте `binkw32.dll` в каталог игры рядом с оригинальным `binkw32.dll`
(или вместо него). DLL собрана со статическим CRT (`/MT`) — не требует
VCRUNTIME140 / api-ms-win-crt-*.
