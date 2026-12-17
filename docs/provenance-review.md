# Clean-room provenance review

Reviewed: 2026-12-17.

This document records how openbinkw32 was produced and what material it
contains. It supplements `docs/clean-room.md` and `THIRD_PARTY_NOTICES.md`.
It is an engineering record, not a legal opinion.

## Scope

Reviewed:

- Public headers and format descriptions used as specifications.
- Reference projects listed in `docs/clean-room.md` and `Agent.md`.
- The original `binkw32_1.0q.dll` used as a black-box test oracle.
- Assembly and inline-assembly sources: `src/*.asm`, the `__asm` blocks in
  `src/bink_rdft.c`, and the `__asm` block in `src/bink_lifecycle.c`.
- Comparison and test tools in `tools/compare/` and `tools/cmp_insns.py`.

Not reviewed:

- Third-party binary fixtures and game samples listed in
  `THIRD_PARTY_NOTICES.md` (their rights stay with their owners).
- The FFmpeg executable used only as an external test oracle.
- Legal questions about reverse engineering or interoperability law.

## Definitions used here

- **Source code:** human-written source files from another project.
- **Binary observation:** disassembly, debugging, output comparison and
  behavior probing of the compiled original DLL.
- **Transcription:** an `.asm` file that reproduces the instruction sequence
  observed in the original DLL, with symbols and comments added.
- **Reimplementation:** new C code that reproduces observed behavior without
  copying the original instruction sequence.

## Sources and method

1. The public API and the Bink 1 container format were taken from public Bink
   SDK headers, public format documentation and the public behavior of the
   DLL.
2. The original DLL is proprietary and is not stored in this repository.
   Tests that need it read its location from `BINK_ORIG_DLL`.
3. Observable behavior was determined by differential testing:
   `cmp8`, `audio_diff`, `cmp_alpha`, `yuv_diff`, `golden_hash`,
   `frame_dump`, `tools/fuzz/` and the golden tests in `tests/`.
4. Reference projects (xoreos, ScummVM, libbink, binkdec, bink-decoder,
   unbikit, Libs-binkw32.dll, FFmpeg-derived implementations, and others
   recorded in `docs/clean-room.md`) were read for ideas and table checking
   only. Most carry GPL/LGPL terms. No source code from them was copied.
5. For the RDFT parity path, the original DLL was disassembled with
   `dumpbin /disasm`. The resulting instruction sequences were transcribed
   into MASM so that x87 evaluation order and rounding match the DLL. This
   was done because a compiler-generated C version produced 1-ULP audio
   differences.

## Inventory of binary-derived code

| File | Origin | How it was produced | Character |
|---|---|---|---|
| `src/bitrv2.asm` | orig `bitrv2` at `0x10024770` | Hand transcription of the disassembly | Instruction-sequence transcription |
| `src/cftb1st.asm` | orig `cftb1st` at `0x10025970` | Hand transcription of the disassembly | Instruction-sequence transcription |
| `src/cft_old.asm` | orig `cftfsub`/`cftbsub` graph, range `0x10024510`-`0x10028710` | Generated from `dumpbin /disasm` text, then edited for symbols | Instruction-sequence transcription |
| `src/rftfsub.asm` | orig `rftfsub` at `0x10028710` | Hand transcription, with comments on the x87 stack model | Instruction-sequence transcription |
| `src/rftbsub.asm` | orig `rftbsub` at `0x100287D0` | Hand transcription, with comments on the x87 stack model | Instruction-sequence transcription |
| `src/bink_rdft.c` | orig `bink_rdft` at `0x100241E0`: butterfly `__asm` blocks at `0x1002429B`-`0x100242A8` and `0x100242B6`-`0x100242CA`; `makewt` at `0x10024320` (`__asm` blocks at `0x10024361`-`0x1002436B`, `0x10024378`-`0x10024386`, `0x10024389`-`0x1002439B`, `0x100243AE`-`0x100243DF`, `0x1002440B`-`0x10024419`, `0x1002441D`-`0x10024429`); `makect` at `0x10024480` (`__asm` blocks at `0x100244B7`-`0x100244CF` and `0x100244DB`-`0x10024505`) | New C with small `__asm` blocks for x87 ops | Reimplementation; 10 `__asm` blocks transcribe original instruction sequences |
| `src/bink_lifecycle.c` | orig `1000877E`-`100087A9`, including the `mul`/`div` at `1000879C`-`100087A9` | New C with one `__asm` block | Reimplementation of one x86 overflow behavior |

Key finding: the five `src/*.asm` files are direct transcriptions of
instruction sequences observed in the original binary. They are not
independent rewrites of the algorithm. The C files are reimplementations.
The original source code was never available and no source code was copied,
but the MASM files do reproduce compiled code from the DLL.

With `--bytes`, the four hand-transcribed MASM files are byte-identical to
the original after masking relocations and direct branch/call displacements
(ranges stop at the function's `ret`, excluding trailing padding).
`cft_old.asm` is the exception: it has 121 shorter `[esp]` encodings.

The Ooura FFT algorithm itself comes from Takuya Ooura's public FFT package
(see `docs/clean-room.md`). The original DLL used that algorithm; our MASM
files reproduce the particular compiled form present in the 1.0q DLL.

## Evidence in the repository

- File headers record original addresses, calling conventions and known
  relocation differences.
- `tools/dumpbin_to_masm.py` regenerates `src/cft_old.asm` from
  `dumpbin /disasm` output. A local regeneration from the 1.0q DLL matches
  the committed file byte-for-byte (4714 lines, 4542 instructions).
- `tools/cmp_insns.py` compares disassembly text of our `.obj` against a
  range of the original DLL. Calls and jumps are normalized to mnemonics.
  It finds `dumpbin` through `DUMPBIN`, `PATH`, or Visual Studio detection.
  The current local run on `cft_old.obj` gives `ours=4542 orig=4542`,
  `mismatching instructions: 0`, exit code 0.
- With `--bytes`, the same run reports 121 byte mismatches after masking
  relocations and direct branch/call displacements. All are shorter `[esp]`
  encodings, not different instructions.
- Golden frame and audio tests pin observable output:
  `tests/test_golden_frames.cpp`, `tests/golden/*.pcm` and the
  `audio_vs_ffmpeg_*` CTest checks.
- The original DLL is not in git or CI artifacts. Oracle workflows download
  it only inside the job from a private secret.
- Third-party fixtures and reference projects are listed in
  `THIRD_PARTY_NOTICES.md` and `docs/clean-room.md`.

## Limitations and open items

- Regeneration of `src/cft_old.asm` uses `dumpbin /disasm` output from a
  user-supplied copy of the original DLL. CI now regenerates it and fails if
  the result differs from the committed file.
- `tools/cmp_insns.py` has an optional `--bytes` mode. That mode masks
  relocations and direct branch/call displacements, so it still reports
  encoding differences such as the shorter `[esp]` form.
- There is no per-commit provenance log or signed statement from
  contributors. The rule against copying code is stated in
  `docs/clean-room.md` and `CONTRIBUTING.md` only.
- The review does not decide whether instruction-sequence transcription of
  the binary is acceptable in every jurisdiction. That question belongs to
  legal counsel. The project discloses the transcription so downstream users
  can make their own decision.
- The original DLL remains the test oracle, so its use is inherently tied to
  private copies supplied by the user or CI secrets.

## Recommended review procedure

1. Read `docs/clean-room.md`, `THIRD_PARTY_NOTICES.md` and this file.
2. Inspect the headers of `src/*.asm` and the `__asm` blocks in
   `src/bink_rdft.c` and `src/bink_lifecycle.c`.
3. If a copy of the original DLL is available, regenerate `src/cft_old.asm`
   with `tools/dumpbin_to_masm.py` and compare it with the tracked file. Run
   `tools/cmp_insns.py` against a local build to check the instruction ranges.
4. Run the oracle tests (`cmp8`, `audio_diff`, golden tests) and confirm no
   third-party source files were added.
5. Re-run this review when a new `src/*.asm` file, inline-asm block or
   binary-derived fixture is added.

## Sign-off

Prepared by the maintainers as part of the clean-room audit. No external
legal review has been performed. Date of this revision: 2026-12-17.
