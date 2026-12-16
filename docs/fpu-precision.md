# FPU Control Word and Floating-Point Precision

## Summary

The original `binkw32.dll` 1.0q was compiled with MSVC in the late 1990s/early 2000s,
when the default x87 FPU control word was **0x37F** (extended precision, 80-bit
intermediates). Modern MSVC defaults to **`/arch:SSE2`**, which rounds every
floating-point operation to single precision (32-bit). This ~1 ULP difference is
enough to flip RDFT output across the 0.5 boundary of the float→s16 quantisation,
causing CRC mismatches.

## The Problem

### Original DLL (0x37F control word)

- x87 FPU uses 80-bit extended precision for intermediate calculations
- Rounding occurs only at stores (when writing to `float` memory)
- `cosf`, `sinf`, `pow`, `sqrt` produce 80-bit intermediates that feed into
  subsequent operations with full precision

### Modern MSVC (/arch:SSE2, default)

- SSE2 rounds every operation to 32-bit single precision
- Intermediate results lose precision at each step
- Accumulated drift can flip the final .5 boundary in float→s16 conversion

### Impact

The RDFT (Real Discrete Fourier Transform) in `src/bink_rdft.c` and the audio
decoder in `src/bink_audio.c` are sensitive to this precision difference.
A single ULP change in the transform output can change the rounded s16 value
by 1, causing a CRC mismatch in `audio_diff`.

## Solution: /arch:IA32

The fix is to compile `src/bink_rdft.c` and `src/bink_audio.c` with `/arch:IA32`,
which forces MSVC to use x87 instructions with 80-bit extended precision
intermediates, matching the original DLL's behavior. The test build also
compiles `src/bink_audio_pending.c` with `/arch:IA32`.

In `CMakeLists.txt`:

```cmake
set_source_files_properties(
    src/bink_rdft.c
    src/bink_audio.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:MSVC>:/arch:IA32>;$<$<C_COMPILER_ID:Clang>:-msse>"
)
```

And in `tests/CMakeLists.txt`:

```cmake
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio_pending.c
    PROPERTIES COMPILE_OPTIONS "/arch:IA32"
)
```

## Functions Requiring 80-bit Precision

### Critical (must use /arch:IA32)

| Function | File | Why |
|---|---|---|
| `bink_rdft()` | `src/bink_rdft.c` | Real DFT transform. Inline asm uses x87 instructions. Accumulated rounding in butterfly operations affects all output samples. |
| `makewt()` | `src/bink_rdft.c` | Computes twiddle factors (cos/sin). Precision affects every subsequent butterfly. |
| `makect()` | `src/bink_rdft.c` | Computes cosine table for RDFT. Precision affects rftfsub/rftbsub. |
| `bink_audio_init()` | `src/bink_audio.c` | Computes `root`, `quantTable` and band boundaries. `BAND_STEP` is `0.066399999f` (float constant `0x3D87FCB9`), cast to double in the `pow` loops. |
| `bink_audio_decode()` | `src/bink_audio.c` | DCT/RDFT audio decoding. Uses `sqrt()`, `pow()`, `cosf()` and `sinf()`. The `root` factor (`2.0/sqrt(frameLen)`) and quantization table (`pow(10, i * 0.0664)`) must match the original DLL. |

### Tolerant (32-bit is fine)

| Function | File | Why |
|---|---|---|
| `bink_blit_*()` | `src/bink_blit.c` | YUV to RGB conversion. Uses integer arithmetic and lookup tables. No floating-point accumulation. |
| `bink_container_*()` | `src/bink_container.c` | Container parsing. Pure integer and bitwise operations. |
| `bink_huffman_*()` | `src/bink_huffman.c` | Huffman decoding. Integer and bitwise. |
| `bink_vlc_*()` | `src/bink_vlc.c` | Variable-length codes. Integer and bitwise. |
| `bink_bitstream_*()` | `src/bink_bitstream.c` | Bit reading. Integer and bitwise. |

### Borderline (works, but precision matters for bit-exactness)

| Function | File | Notes |
|---|---|---|
| `bink_video_decoder_*()` | `src/bink_video_decoder.c` | DCT/IDCT uses float, but quantization is coarse enough that 32-bit vs 80-bit rarely flips output. Known mismatches are listed in `docs/audit_tasks.md`. |

## MSVC-Specific Observations

### 1. `fstp dword ptr [ptr_var]` does not dereference pointer variables

MSVC inline asm does not dereference pointer variables in `fstp`/`fld` memory
operands. The store silently goes to the wrong address.

Fix: load the pointer into a register first:

```asm
mov   eax, dword ptr [ptr_var]
fstp  dword ptr [eax]
```

### 2. Pointer arithmetic in memory operands is rejected

`fstp dword ptr [w + 8]` is rejected or miscompiled by MSVC inline asm.

Fix:

```asm
mov   eax, dword ptr [w]
add   eax, 8
fstp  dword ptr [eax]
```

### 3. `fdivr` with memory operands produces incorrect results

`fdivr dword ptr [half_f]` produces incorrect results in some MSVC versions.

Fix: use register-based division:

```asm
fld   dword ptr [half_f]
fld   dword ptr [wk1r]
fdivp st(1), st(0)
fstp  dword ptr [eax]
```

### 4. Function parameters cannot be dereferenced directly

`mov eax, dword ptr [a]` where `a` is a function parameter does not work
in MSVC inline asm. Always copy to a local first:

```c
float* ap = a;
__asm { mov eax, dword ptr [ap] ... }
```

### 5. 80-bit extended precision is the default for /arch:IA32

When compiling with `/arch:IA32`, all x87 operations use 80-bit extended
precision by default. No explicit FPU control word manipulation is needed.
The original DLL (compiled in the 1.0q era) also used this default.

### 6. `fdivr qword ptr [half_d]` works with double operands

Register-based division with `qword` (double) operands works correctly:

```asm
fdivr qword ptr [half_d]
```

## Cross-Platform Port Notes

For a cross-platform port (for example to GCC/Clang on Linux or macOS), the
following considerations apply:

1. **GCC/Clang default FPU behavior:** on x86, GCC defaults to 80-bit
   extended precision for x87, matching MSVC's `/arch:IA32`. On x86-64, SSE2
   is used by default, which rounds to 32-bit. Use `-mfpmath=387` or
   `-mno-sse` to force x87 on x86-64.
2. **`long double`:** on x86 Linux, `long double` is 80-bit extended. On
   Windows with MSVC, `long double` is 64-bit.
3. **`pow`/`sqrt` precision:** the C standard library's `pow`/`sqrt` may
   produce slightly different results across platforms. The original DLL used
   MSVC's CRT. For bit-exactness, consider using the same CRT or implementing
   the math functions.
4. **Inline asm portability:** MSVC inline asm (`__asm {}`) is not supported
   by GCC/Clang. The rdft kernels in `src/bink_rdft.c` use MASM (`.asm`
   files), which are Windows-only. A cross-platform port would need to rewrite
   these in C or use GCC inline asm.
5. **FPU control word:** on Linux, the default FPU control word is 0x37F
   (extended precision), matching the original DLL. On Windows with
   `/arch:SSE2`, the control word is 0x27F.

## References

- `CMakeLists.txt`: `/arch:IA32` setting for `src/bink_rdft.c` and
  `src/bink_audio.c`.
- `tests/CMakeLists.txt`: the same setting, plus `src/bink_audio_pending.c`.
- `src/bink_audio.c`: `bink_audio_init()` and `bink_audio_decode()`.
- `src/bink_rdft.c`: `bink_rdft()`, `makewt()` and `makect()`.
- `src/*.asm`: MASM rdft kernels (`bitrv2`, `cftb1st`, `cft_old`,
  `rftfsub`, `rftbsub`).
- `docs/audit_tasks.md`: known `cmp8` limitations.
