# openbinkw32 — Audit Action Items

Source: comprehensive audit (architecture, security, testing, docs).

## Critical (High)

- [x] Type `BINKSTRUCT`/`BINKVIDEODECODER`: replace `u[N]` magic-index access with named fields. Done: RectCountCache, YUVBlock, PadW/PadH/PadW2/PadH2, DirtyMap/DirtyMapStride/DirtyMapBytes, LargestFrame, NumFrames2, ReservedB8, ReservedC0/C4/C8, RingPtr, RingSize, VideoOn, VideoDecompTime, SkippedStatus, StagingPtr, PreloadPtr, PlayedFrames, FirstFrameTime, StatSample, StartBlitTime, ArmedTime, SlowestFrameTime, SlowestFrameNum, Slowest2FrameTime, Slowest2FrameNum, SoundOn, AudioDecompTime, BlitTime, FileFrameRate, FileFrameRateDiv, LoopFlag, RingCount, RingShiftBytes, StatRingPtrs[7], Scale, AudioPendingCount/Pad/PadSize/Deadline. All code access sites updated; cmp8 1529/1529, 359/359 tests.
- [ ] Split `src/binkw32.c` (7317 lines): extract audio device code, DirectDraw code, background thread, and CS logic into separate modules.
- [x] Make `bink_video_should_skip` per-handle (move `static u32 lastTime` into `BINKSTRUCT.LastSkipTime`). Tests updated to expect 0 on first call.
- [ ] Audit `BinkOpen`/`container_reject_open` for leaks on partial failure (OOM injection + ASan).
- [x] Isolate the `bink_video.c` stub: removed unused file-I/O/TODO decode path; kept gray-fill fallback + plane allocation. Tests 360/360 pass.
- [ ] Review multi-threading: replace `g_audioCSState` double-checked locking with `InitOnceExecuteOnce`/`SRWLOCK`; clarify ownership of `g_pendingAudio`.
- [ ] Make timing-dependent tests deterministic (e.g. `ShouldSkip*`); do not accept `r == 0 || r == 1` where a specific value is expected.

## Improvements (Medium/Low)

- [ ] Add static analysis to CI (`/analyze` or clang-tidy).
- [ ] Add `CONTRIBUTING.md` and an architecture overview in `docs/`.
- [ ] Add an English section to `README.md`.
- [ ] Reduce long lines (>120 chars) in `src/binkw32.c`.
- [ ] Use `calloc` instead of `malloc`+`memset` for hashed/test buffers.
- [ ] Document or remove the `third-party/*.bik` binaries in git (size impact).
- [ ] Make build less tied to VS2026 (document minimum toolchain; consider portability of inline asm).

## Verification

- [ ] Run full suite (359 tests) after each item.
- [ ] Run ASan gate after memory-related items.
- [ ] Keep cmp8 at 1529/1529, 0 failed.

## Known ASan limitation (Win32 + SEH)

The container fuzzer catches hostile-input faults with `__try/__except`. When a
fault is caught, SEH unwinds the callee frames without running AddressSanitizer's
stack-unpoison epilogues. The next call on that thread that reuses the stack slot
(opening the next file, allocating heap) can then make ASan report a **false**
stack-buffer-overflow on a local such as `bink_do_frame_impl`'s `bs` or
`bink_decode_plane`'s `col`, or abort in its own
`CHECK failed: asan_thread.cpp`.

To keep a run alive, the ASan build of `--fuzz-container` runs each mutant in a
child process (`--fuzz-container-one`). After a caught fault the child calls
the documented `__asan_handle_no_return()` hook to clear the stale shadow, then
returns the exception code as its exit status. No undocumented ntdll call is
needed. A child may abort with an AddressSanitizer report; the
parent captures its stderr and labels that run `ASAN` (keeping `<mutant>.err`),
separate from `CRASH` and `TIMEOUT`. Inspect the kept `.err`: a faulting PC
inside Windows with a far-out local offset is the false report, while a heap
error in our own `.c` files is a real bug. The in-process decoder path (other
fuzz modes) is unaffected. Signs that a report is false:

- the faulting PC is inside Windows (`CreateFileW`, `RtlAllocateHeap`,
  `_asan_wrap_memset`), never in openbinkw32 code;
- the reported offset is far outside the named local (e.g. `col[2]` at +1104);
- the input already raised a real SEH fault, so a stack unwound non-locally.

Real decoder bugs (for example a plane OOB after the front-padding work) show as a
`heap-buffer-overflow` in our own `.c` files, which this limitation does not mask.
`--fuzz-container` exits nonzero when a child's `SUMMARY` names one of our own
`.c` files; a report whose `SUMMARY` names a Windows module or a `CHECK failed`
in `asan_thread.cpp` stays green.
Do not call `__asan_handle_no_return` from the `__except` block: in this MSVC ASan
runtime it trips the same `asan_thread.cpp` CHECK.