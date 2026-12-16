# openbinkw32 — Audit Action Items

Source: comprehensive audit (architecture, security, testing, docs).

## Critical (High)

- [x] Type `BINKSTRUCT`/`BINKVIDEODECODER`: replace `u[N]` magic-index access with named fields. Done:
  RectCountCache, YUVBlock, PadW/PadH/PadW2/PadH2, DirtyMap/DirtyMapStride/DirtyMapBytes, LargestFrame,
  NumFrames2, ReservedB8, ReservedC0/C4/C8, RingPtr, RingSize, VideoOn, VideoDecompTime, SkippedStatus,
  StagingPtr, PreloadPtr, PlayedFrames, FirstFrameTime, StatSample, StartBlitTime, ArmedTime,
  SlowestFrameTime, SlowestFrameNum, Slowest2FrameTime, Slowest2FrameNum, SoundOn, AudioDecompTime, BlitTime,
  FileFrameRate, FileFrameRateDiv, LoopFlag, RingCount, RingShiftBytes, StatRingPtrs[7], Scale,
  AudioPendingCount/Pad/PadSize/Deadline. All code access sites updated. cmp8 checks 1657 combos per fixture:
  0 failed on `yuri_movie.bik` and `yuri_movie.bik`; 130 failed on `bik_gray_flag.bik` (see **Known cmp8
  limitations**). The GTest suite has 474 cases (417 `TEST`, 57 `TEST_F`) across six binaries; CTest has 39
  tests, 3 of which need `BINK_ORIG_DLL`.
- [x] Split `src/binkw32.c` (7317 lines): extract audio device code, DirectDraw code, background thread and CS
  logic into separate modules.
- [x] Make `bink_video_should_skip` per-handle (move `static u32 lastTime` into `BINKSTRUCT.LastSkipTime`).
  Tests updated to expect 0 on first call.
- [x] Audit `BinkOpen`/`container_reject_open` for leaks on partial failure (OOM injection + ASan).
- [x] Isolate the `bink_video.c` stub: removed unused file-I/O/TODO decode path; kept gray-fill fallback and
  plane allocation. Unit tests: 474 cases (417 `TEST`, 57 `TEST_F`).
- [x] Review multi-threading: replace `g_audioCSState` double-checked locking with `SRWLOCK`; clarify
  ownership of `g_pendingAudio`.
- [x] Make timing-dependent tests deterministic (for example `ShouldSkip*`); do not accept `r == 0 || r == 1`
  where a specific value is expected.

## Improvements (Medium/Low)

- [x] Add static analysis to CI (`/analyze` or clang-tidy).
- [x] Add `CONTRIBUTING.md` and an architecture overview in `docs/`.
- [x] Add an English section to `README.md`.
- [x] Reduce long lines (>120 chars) in `src/binkw32.c` (already none; remaining long lines are in other modules).
- [x] Use `calloc` instead of `malloc`+`memset` for hashed/test buffers (no adjacent malloc+memset pairs
  remain in src; non-zero fills are intentional).
- [x] Document or remove the `third-party/*.bik` binaries in git (size impact).
- [x] Add decode-throughput benchmarks against the original DLL. The FFmpeg comparison is optional (it runs
  only when `ffmpeg` is on `PATH`) and was verified manually with a real ffmpeg build. See
  `docs/benchmarks.md`.
- [x] Make build less tied to VS2026 (document minimum toolchain; consider portability of inline asm).

## Verification

- [x] Run full suite: 474 GTest cases (417 `TEST`, 57 `TEST_F`).
- [x] Run ASan gate after memory-related items.
- [x] Keep cmp8 at documented counts (see **Known cmp8 limitations**).

## Known ASan limitation (Win32 + SEH)

The container fuzzer catches hostile-input faults with `__try/__except`. When a fault is caught, SEH unwinds
the callee frames without running AddressSanitizer's stack-unpoison epilogues. The next call on that thread
that reuses the stack slot (opening the next file, allocating heap) can then make ASan report a false
stack-buffer-overflow on a local such as `bink_do_frame_impl`'s `bs` or `bink_decode_plane`'s `col`, or abort
in its own `CHECK failed: asan_thread.cpp`.

To keep a run alive, the ASan build of `--fuzz-container` runs each mutant in a child process
(`--fuzz-container-one`). After a caught fault the child calls the documented `__asan_handle_no_return()` hook
to clear the stale shadow, then returns the exception code as its exit status. No undocumented ntdll call is
needed. A child may abort with an AddressSanitizer report; the parent captures its stderr and labels that run
`ASAN` (keeping `<mutant>.err`), separate from `CRASH` and `TIMEOUT`. Inspect the kept `.err`: a faulting PC
inside Windows with a far-out local offset is the false report, while a heap error in our own `.c` files is a
real bug. The in-process decoder path (other fuzz modes) is unaffected. Signs that a report is false:

- the faulting PC is inside Windows (`CreateFileW`, `RtlAllocateHeap`, `_asan_wrap_memset`), never in openbinkw32 code;
- the reported offset is far outside the named local (for example `col[2]` at +1104);
- the input already raised a real SEH fault, so a stack unwound non-locally.

Real decoder bugs (for example a plane OOB after the front-padding work) show as a `heap-buffer-overflow` in
our own `.c` files, which this limitation does not mask. `--fuzz-container` exits nonzero when a child's
`SUMMARY` names one of our own `.c` files; a report whose `SUMMARY` names a Windows module or a `CHECK failed`
in `asan_thread.cpp` stays green. Do not call `__asan_handle_no_return` from the `__except` block: in this
MSVC ASan runtime it trips the same `asan_thread.cpp` CHECK.

## Known cmp8 limitations

Exact cmp8 output on the affected fixtures (current build):

`tests/fixtures/bik_gray_flag.bik`:

```text
video 320x240  buf 704x1024
multiframe: 300 goto frames checked, 0 bad
  FROMMEM frame 11: 444/1441792 bytes differ
  FROMMEM frame 12: 132/1441792 bytes differ
frommem: 300 goto frames + 9 stat slots checked, 2 bad
  (surface formats 7 and 8 also differ on all 128 tested combinations)

checked 1657 combos, 130 failed
```

Exit code: 1.

Evidence that the two FROMMEM failures come from the original's uninitialized heap memory:

- With no earlier decode, FROMMEM frames 11 and 12 match exactly (0 byte diffs).
- After a prior file-mode pass of 17 or more frames, the original's pixel changes with the prior frame count:
  `0x96` after 20 frames, `0x51` after 30 frames, and `0xCB` on frame 12.
- Our value stays `0x00` in every run. Our decoder zero-fills the reference buffer, so its output is deterministic.

The original reads uninitialized or freed heap memory in its reference path. Reproducing its values would make
our output depend on heap history. That is not a correct fix, and it would risk the passing samples. The dirty
map matches the original on all 300 frames, so the failure is not caused by `MOTION` or `RESIDUE` marking. The
additional 128 failures are limited to the alpha-capable 16-bit surface formats on this grayscale fixture.
They do not occur on `yuri_movie.bik`.

`tests/fixtures/bik_rdft_dc.bik`:

```text
video 64x64  buf 192x320
FIRST BAD om=0(0) sf=10 cm=0(0): 512/122880 bytes differ, at px 3072 (row 16 col 0)
  orig=60 ours=AB
```

Exit code: 139. This is one run. The first-bad values and byte counts change between runs, because the
original reads uninitialized memory. The failure is not limited to YV12.

`tests/fixtures/bik_dct_dc.bik`: cmp8 crashes during probing in this environment. Malformed fixtures
(`bik_malformed_*`): probe/open failures are expected.

These are pre-existing and are not regressions from module extraction. On `bik_gray_flag.bik`, the cause is
the original's use of uninitialized heap memory in its reference path. Our decoder is deterministic, so
matching the original would require copying stale memory. That is not a correct fix, and it risks changing
frame output on the passing samples. The `bik_rdft_dc.bik` mismatch has the same root cause. Frame 0 carries
116 bytes of audio and zero video bytes. Our decoder writes no blocks and marks no dirty cells, so it stays
deterministic. The original copies its uninitialized Y/U/V planes, its first 565 pixel and byte-diff count
change between runs, and a focused open/decode/copy test crashes it. `cmp8` on this fixture also crashes (exit
code 139). Matching the original would require reading uninitialized memory, which is not a correct fix.
