# openbinkw32

[English](README.md) | [Русский](README.ru.md) | **中文**

[![C11](https://img.shields.io/badge/C-11-blue.svg)]() [![MASM](https://img.shields.io/badge/Assembly-MASM-lightgrey.svg)]() [![CMake](https://img.shields.io/badge/CMake-3.28%2B-blue.svg)]() [![Windows](https://img.shields.io/badge/Windows-Win32%20x86-lightgrey.svg)]() [![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[![CI](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/ci.yml)
[![Oracle differential tests](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/oracle.yml)
[![Fuzz campaign](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/fuzz-campaign.yml)
[![Performance](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml/badge.svg?branch=master)](https://github.com/YoVVassup/OpenBinkw32/actions/workflows/perf.yml)

用 C11 和 MASM 为 Windows x86 编写的 `binkw32.dll` 1.0q（RAD Game Tools Bink Video）干净室再实现。它是可直接替换的 DLL：读取并解码 Bink 1.x `.bik` 文件，匹配原始 DLL 的 ABI（83 个导出），且不链接第三方运行时库。发布的 DLL 只使用 Windows 系统 DLL 和静态 MSVC CRT（`/MT`）。

这是一个独立实现，与 RAD Game Tools 或 Epic Games 无关联，也未获得其认可。

## 特性

- Bink 1.x 视频解码：DCT/IDCT、运动向量、Huffman/VLC 位流、dirty rectangles、缩放、灰度和 alpha 平面、去块滤波器。
- 支持的像素格式和表面的字节级精确 YUV→RGB blit，以及 `BinkBuffer*` 和 DirectDraw/GDI fallback。
- RDFT 和 DCT 音频解码，输出字节级精确 PCM；支持多条音频轨道、延迟音频写入，以及 waveOut、DirectSound 和 Miles（`MSS32.DLL`）输出。
- 保留原始 1.0q 行为：帧 pacing、帧跳过、按关键帧跳转（`BinkGoto`）、错误字符串和 summary/stat 槽位。
- DLL 本身没有外部依赖。FFmpeg 和 GoogleTest 仅用于测试交叉验证；DLL 中没有 FFmpeg 解码器。

导出列表见 `docs/abi.md`，模块布局见 `docs/architecture.md`，单行模块地图见 `docs/MODULE_MAP.md`。

## 要求

- Windows，Visual Studio 2022（MSVC 17）或更新版本，x86（Win32）工具集和 MASM（`ml.exe`）。
- CMake 3.28 或更新版本，以及 `Win32` 生成器配置。
- Python 3 为可选项：用于 CTest 生成多轨道 fixture。
- 可选：Miles 音频路径需要 `MSS32.DLL`；FFmpeg 仅用于音频和帧的测试交叉验证；差分测试需要原始 `binkw32_1.0q.dll`（专有软件，不包含在仓库中）。

## 构建

```powershell
cmake -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

输出：

- `build\bin\Release\binkw32.dll` — 可直接替换的 DLL。
- `build\bin\Release\binkw32.pdb` — 与该 DLL 匹配的调试符号。

Release 保留 `/O2 /GL` 和 `/LTCG`，同时也生成符号（`/Zi` + `/DEBUG`、`/OPT:REF /OPT:ICF`），以便 OpenCppCoverage 和调试器解析函数与 `src/` 行号。DLL 中只存储文件名 `binkw32.pdb`（`/PDBALTPATH`）。版本资源由 CMake 从 `src/version_info.rc.in` 生成；默认版本是 `1.0.0.0`，可用 `-DBINK_VERSION=a.b.c.d` 修改（每部分必须 ≤ 65535）。

主要 CMake 选项：

| 选项 | 默认值 | 用途 |
|---|---|---|
| `BUILD_TESTS` | `ON` | 构建 GTest 套件并注册 CTest 测试 |
| `ENABLE_ASAN` | `OFF` | 使用 MSVC AddressSanitizer 构建 |
| `BINK_VERSION` | `1.0.0.0` | `a.b.c.d` 形式的 DLL 文件/产品版本 |
| `BINK_ORIG_DLL` | 空 | 原始 `binkw32_1.0q.dll` 的路径 |
| `BINK_REQUIRE_ORIG_DLL` | `OFF` | 缺少原始 DLL 时 configure 失败 |
| `BINK_FFMPEG_EXE` / `BINK_FFMPEG_DIR` | 自动检测 | 交叉验证用的 FFmpeg 可执行文件 |
| `BINK_REQUIRE_FFMPEG` | `OFF` | 缺少 FFmpeg 时 configure 失败 |
| `BUILD_LIBFUZZER` | `OFF` | 构建 clang-cl libFuzzer 容器 harness |

## 安装

用此 `binkw32.dll` 替换游戏目录中的原始 `binkw32.dll`。DLL 使用静态 CRT，不需要 VCRUNTIME140 或 `api-ms-win-crt-*`。如果需要可读的 crash dump 或覆盖率归属，也请复制 `binkw32.pdb`（WER LocalDumps 见 `docs/crash-dumps.md`）。可选配置和日志通过 DLL 旁的 `binkw32.ini` 完成（见下文）。

## 测试

CTest 驱动所有测试。在 `build\` 中、`BUILD_TESTS=ON`（默认）时：

```powershell
ctest -C Release --output-on-failure
```

有六个 GTest 可执行文件；每个在独立进程中运行，因为 waveOut、DirectSound、DirectDraw 和 Bink 声音系统是进程级状态：

| 二进制 | 覆盖内容 |
|---|---|
| `openbinkw32_tests` | 472 个 GTest 用例（415 个 `TEST`，57 个 `TEST_F`），直接从源码编译。容器、位流、Huffman、VLC、视频解码器、blit、RDFT、音频、golden 帧/PCM、配置和缩放切换测试。 |
| `openbinkw32_apitests` | 通过 `LoadLibraryA` + `GetProcAddress` 调用公开 API、导出、waveOut 输出、使用伪造 `MSS32.DLL` 的 Miles 加载器。 |
| `openbinkw32_realtests` | 真实 DirectSound 和 DirectDraw 设备；无可用设备时跳过。 |
| `openbinkw32_nolat` | 对没有 `_AIL_digital_latency@4` 的 `MSS32.DLL` 运行 Miles 加载器：64 ms fallback 和脚本化的 `memAlloc` 失败。 |
| `openbinkw32_csrace` | 音频临界区的首次访问竞争（多线程 `BinkSetSoundOnOff`）。 |
| `openbinkw32_miles` | 通过伪造 `MSS32.DLL` 运行真实 `.bik`：解码后的 PCM 到达 `_AIL_load_sample_buffer`，包括 8 位轨道。 |

还有两个 harness 工具在 fixture 存在时注册到 CTest：

- `test_dll_api` 加载 `binkw32.dll`，按名称和序号解析导出，并打开 `.bik` 文件。
- `test_bink_player` 通过 DLL 解码真实 `.bik` 的短帧窗口。

CTest 还注册 `audio_correctness` 检查（API 和内部 PCM 摘要），包括真实 fixture `red_alert_movie.bik` 的两条轨道、`audio_crosscheck_*` 对 golden PCM 的检查、`make_audio_fixtures_*` 生成器检查、生成的 `multitrack_fixture` 检查，以及 FFmpeg 可用时的 `audio_vs_ffmpeg_*` 检查。在 FFmpeg、Python 3、提交的测试影片和 `BINK_ORIG_DLL` 都可用时，CTest 注册 37 个测试；`audio_diff_yuri_movie` 和 `cmp8_goto_keyframe` 是 2 个需要原始 DLL 的测试。音频检查验证公开轨道路径和内部解码器路径，包括字节级精确 golden PCM 以及大真实文件的 FNV-1a 摘要。

### AddressSanitizer

MSVC ASan（`/fsanitize=address`）支持单独构建。它捕获越界访问、use-after-free 和重叠 `memcpy`；该构建禁用 `/GL` 和 `/LTCG`，并自动把 ASan runtime 复制到测试可执行文件旁：

```powershell
cmake -B build-asan -G "Visual Studio 17 2022" -A Win32 -DENABLE_ASAN=ON
cmake --build build-asan --config Release
ctest --test-dir build-asan -C Release --output-on-failure `
  -R "^(openbinkw32_tests|openbinkw32_apitests|openbinkw32_realtests|openbinkw32_nolat|openbinkw32_csrace)$"
```

在 ASan 下，两个 `HugeHeight*` 测试会跳过，因为 32 位进程无法保留其多 GB 的 shadow 内存。LeakSanitizer（`detect_leaks`）不被 Win32 上的 MSVC ASan 支持；泄漏通过测试中的分配计数器（`g_alloc_live`、`g_wave_alloc_live`）和 Dr. Memory 的 `leak-check` CI job 检查（见 `docs/leak-check.md`）。

`tools\ci.ps1` 在本地运行 Release 阶段和 ASan 门禁：

```powershell
.\tools\ci.ps1 -SkipAsan                 # Release + 完整 CTest
.\tools\ci.ps1                          # Release + ASan
.\tools\ci.ps1 -Asan                     # 仅 ASan 门禁
.\tools\ci.ps1 -Generator "Visual Studio 17 2022"
```

### 音频和 golden 检查

`tools/compare/audio_correctness.c` 以三种方式检查解码器：

- `--api` 走公开 API（`BinkOpenTrack` + `BinkGetTrackData`）并哈希应用程序收到的 PCM。它只看到通过 `0x8000` open gate 的轨道，因此 DCT 轨道会被拒绝。
- `--internal` 读取容器音频包并直接调用内部解码器，哈希所有解码后的样本。这是 DCT 轨道的唯一路径。
- `--dump OUT.pcm` 写入 interleaved s16le PCM（仅与 `--internal` 和 `--track N` 一起使用）。

提交的 `tests/golden/*.pcm` 是原始 DLL 的字节级精确参考输出（合成 fixture 来自系数）。`AudioGolden.*` 验证合成 fixture；`AudioGoldenRealContent.*` 固定 `yuri_movie.bik` 的 FNV-1a 摘要、样本数、采样率、声道数和变换类型。

### 与原始 DLL 的差分检查

`cmp8` 与原始 1.0q DLL 逐字节比较帧、dirty rects 和统计槽位。在可通过的 fixture 上它应打印 `checked 1657 combos, 0 failed`（448 个静态、600 个多帧、609 个 from-memory）。`audio_diff` 逐轨道比较解码后的 PCM，应报告 bit-exact 输出。`tools/compare/frame_dump.c` 和 `frame_oracle.py` 与 FFmpeg 比较帧。

用法：

```powershell
cmake --build build --config Release --target cmp8 audio_diff
.\build\Release\audio_diff.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
.\build\Release\cmp8.exe .\build\bin\Release\binkw32.dll `
    third-party\yuri_movie.bik $env:BINK_ORIG_DLL
```

`docs/audit_tasks.md` 记录了已知的 `cmp8` 例外（`bik_gray_flag.bik`、`bik_rdft_dc.bik`、`bik_dct_dc.bik`）；它们来自原始 DLL 读取未初始化内存或 probing 时崩溃，不是我们解码器的错误。`tools/compare/run_corpus.sh` 对目录中的文件运行 `cmp8`。`tools/compare/make_multitrack_fixture.py` 从 `third-party/yuri_movie.bik` 构建 2 轨道文件：真实的 48000 Hz 立体声轨道，加上独立的 44100 Hz 单声道 RDFT 轨道。`tests/multitrack_fixture.cmake` 在 CTest 中运行生成器，并检查两条轨道是否以不同元数据和 PCM 解码。`tests/fixtures/red_alert_movie.bik` 是真实的 2 轨道 `BIKi` 录制（2843 帧，48000 Hz 立体声和 24000 Hz 单声道轨道）。`audio_internal_multitrack` 和 `audio_api_multitrack` 固定两条轨道，`MultiTrackRealFixture` 检查容器元数据，`MultiTrackSeekMatchesSequential` 检查向前和向后 `BinkGoto` 跳转后的视频及两条轨道的 PCM 是否与顺序解码一致。

## 工作流

| 工作流 | 触发 | 作用 |
|---|---|---|
| `.github/workflows/ci.yml` | push 到 `master`、pull request | 使用固定的 FFmpeg 7.1 构建 Release 并运行完整 CTest（`build-test`）；Release ASan 构建和测试（`asan`）；clang-cl libFuzzer 容器运行（`libfuzzer`）；提交的 fixture 上的 Debug fuzz smoke（`fuzz-smoke`）；Dr. Memory open/close 泄漏检查（`leak-check`）。 |
| `.github/workflows/oracle.yml` | Push、PR、每周一 03:00 UTC、手动 | 在设置 `BINK_ORIG_DLL_URL` 时构建 `cmp8`/`audio_diff`，并在 push/PR 上运行三个 oracle CTest 测试。在计划和手动运行中，还对 `third-party/*.bik`、`tests/fixtures/bik_alpha_real.bik`、`tests/fixtures/red_alert_movie.bik`、生成的 2 轨道 fixture，以及 `BINK_CORPUS_URL` 提供的可选 zip 中的 `.bik` 运行 `cmp8` 和 `audio_diff`。日志作为 `parity-results` 上传。没有 secret 时跳过并保持绿色。 |
| `.github/workflows/perf.yml` | 每周一 03:00 UTC、手动 | 在 `third-party/yuri_movie.bik` 上对 `bench_decode` 做基准（252 帧，surface 10），低于 50 fps 失败。 |
| `.github/workflows/fuzz-campaign.yml` | 每周日 04:00 UTC、手动 | 构建带 ASan 的 Release，并运行 2000 次容器迭代、200000 次位流迭代、200000 次 Huffman 迭代、50 次音频系数迭代和 100 次音频解码迭代。日志写入 `fuzz-logs/campaign.log` 并作为 `fuzz-campaign` 上传。 |
| `.github/workflows/release.yml` | 手动 `workflow_dispatch` | 必填输入 `tag`，可选 `version` 为 `a.b.c.d` 形式（默认从 tag 数字派生，例如 `v1.2.3` → `1.2.3.0`）。构建 Win32 Release DLL，检查版本资源，计算 DLL 和 PDB 的 SHA-256，上传 `binkw32-<tag>` artifact，并发布包含 `binkw32.dll`、`binkw32.pdb` 和 `checksums.txt` 的 GitHub Release。 |

可选 workflow 的 secrets 和 variables：

- `BINK_ORIG_DLL_URL` — 原始 DLL 的 URL（私有 release asset 请使用 API asset URL）。可选：`BINK_ORIG_DLL_SHA256`、`BINK_ORIG_DLL_TOKEN`（默认 `GITHUB_TOKEN`）。
- `BINK_CORPUS_URL` — 可选的 zip 归档 URL，提供额外 `.bik` 用于每周 oracle corpus。可选：`BINK_CORPUS_SHA256`、`BINK_CORPUS_TOKEN`。
- 仓库变量 `FUZZ_ASAN` — 设为 `1` 时，CI 的 `fuzz-smoke` job 使用 ASan 构建。

仓库是公开的。公开仓库的 GitHub Actions 使用量在 GitHub 公布的限额内免费。当前限制和费率见 GitHub Actions 计费文档。

## 配置和日志

`binkw32.ini` 从 DLL 所在目录读取。`[openbinkw32]` 节支持：

| 键 | 默认值 | 说明 |
|---|---|---|
| `deblocking` | `0` | 非零启用去块滤波器。 |
| `deblock_passes` | `2` | 限制在 1–3。 |
| `deblock_thresh` | `12` | 限制在 4–20；越大越强。 |
| `blit_mode` | `10q` | `10q` = 原始 1.0q 转换；`27g` = 带 dither 表的 2.7g 转换。 |
| `simd` | `auto` | `auto`、`off`、`sse2`、`sse41` 或 `avx2`。 |
| `log` | `0` | `1` 启用 `bink.log`；`BINK_LOG=1` 也启用日志。 |

默认关闭日志：原始 DLL 不写日志，而启用日志会拖慢解码（约 124 个 `fprintf` 调用点）。启用后，`bink.log` 写在 EXE 旁（fallback 为工作目录）。

## 性能

`tools/bench/bench_decode.c` 测量任意 `binkw32` 构建的最大解码速度（以及可选 blit）吞吐。Intel Core i3-10100 / Windows 10、MSVC 19.44 Release 下的数据：

| 文件 | openbinkw32 无 blit | 原始 1.0q 无 blit | openbinkw32 带 blit | 原始 1.0q 带 blit |
|---|---:|---:|---:|---:|
| `bik_gray_flag.bik` (1920x820) | 65.8 fps | 65.6 fps | 64.9 fps | 32.8 fps |
| `yuri_movie.bik` (1920x1080) | 75.6 fps | 75.8 fps | 74.6 fps | 39.7 fps |

这些是参考值，不是 benchmark suite；细节和复现命令见 `docs/benchmarks.md`。CI 性能门禁要求 `yuri_movie.bik` 至少 50 fps。

## 项目结构

```
include/                 公开 API 和模块头文件
src/                     DLL 实现（C11 + MASM RDFT 内核）
  binkw32.c              其余 API 和共享状态
  bink_lifecycle.c       DllMain、BinkOpen/BinkOpenWithOptions、BinkClose
  bink_container.c       .bik 头、轨道表和 FrameOffsets
  bink_video.c           帧入口、平面、灰度 fallback
  bink_video_decoder.c   视频解码器：DCT/IDCT、motion、Huffman/VLC
  bink_blit.c            YUV→RGB blit、缩放、dither
  bink_deblock.c         去块滤波器
  bink_pacing.c          pacing、帧跳过、计时器
  bink_audio.c           音频解码器（DCT/RDFT）
  bink_audio_state.c     音频轨道状态
  bink_audio_pending.c   延迟音频环形缓冲
  bink_audio_device.c     waveOut、DirectSound、Miles 输出
  bink_bitstream.c       位流读取器
  bink_huffman.c         Huffman 解码
  bink_vlc.c             Variable-length codes
  bink_rdft.c            RDFT（MASM 内核 bitrv2、cftb1st、cft_old、
                         rftbsub、rftfsub）
  bink_ddraw.c           DirectDraw 和 BinkBuffer
  bink_thread.c          后台 IO 线程
  bink_cs.c              音频临界区
  bink_timer.c           RADTimerRead
  bink_config.c          binkw32.ini 读取器
  bink_error.c           错误 API
  bink_info.c            Summary/info API
  bink_memory.c          分配器和日志
  bink_stubs.c           低层 API 和 stub
  exports.def            83 个 DLL 导出
  version_info.rc.in     版本资源模板（CMake 生成）
tests/                   GTest 套件、fixture、golden PCM、CTest 脚本
tools/                   harness、比较、fuzzing、benchmark、coverage 工具
third-party/             可选游戏样本（见 THIRD_PARTY_NOTICES.md）
docs/                    ABI、架构、模块地图、clean-room、benchmark、
                         FPU 精度、审计任务、泄漏检查、崩溃转储
```

`third-party/yuri_movie.bik` 是用户提供的样本。权利仍归其所有者。详见 `THIRD_PARTY_NOTICES.md`。第三方材料列表和 clean-room 方法见 `docs/clean-room.md`。

## 许可证

MIT — 见 `LICENSE`。第三方材料保留各自条款；详情和贡献规则见 `docs/clean-room.md` 和 `CONTRIBUTING.md`。
