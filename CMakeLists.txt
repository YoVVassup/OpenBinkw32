cmake_minimum_required(VERSION 3.28)
project(openbinkw32 LANGUAGES C CXX ASM_MASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ============================================================================
# openbinkw32.dll — Clean-room Bink 1.x video codec reimplementation
#
# A drop-in binkw32.dll replacement that reads and decodes Bink video files.
# Goal: minimal video defects, full API compatibility.
#
# Build:
#   cmake -B build -G "Visual Studio 18 2026" -A Win32
#   cmake --build build --config Release
# ============================================================================

# AddressSanitizer build: instruments memory accesses to catch OOB/use-after-free/UB.
# ASan is incompatible with /GL (whole-program optimization) and /LTCG, so those
# are dropped automatically when this is ON. Intended for test/debug builds only.
option(ENABLE_ASAN "Enable AddressSanitizer (MSVC /fsanitize=address)" OFF)

if(ENABLE_ASAN)
    # Global instrumentation for all targets (DLL, tests, tools).
    # Use CMAKE_C_FLAGS/CMAKE_CXX_FLAGS instead of add_compile_options with
    # generator expressions: MSBuild does not evaluate $<COMPILE_LANGUAGE:...>
    # correctly for MASM targets, passing the raw expression to ml.exe.
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /fsanitize=address /Zi")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /fsanitize=address /Zi")
    # ASan runtime is linked automatically from instrumented objects; passing
    # /fsanitize=address to the linker is not a recognized MSVC link option.
    add_link_options(/DEBUG)
    # Instrumented test/tool binaries use the dynamic CRT (gtest already does);
    # the shipped DLL keeps its own /MT property below.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

    # The instrumented binaries load clang_rt.asan_dynamic-<arch>.dll from the
    # compiler's bin directory. Copy it next to every test/tool executable so
    # CTest and direct runs work without touching PATH.
    get_filename_component(_asan_bin "${CMAKE_C_COMPILER}" DIRECTORY)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(BINK_ASAN_RUNTIME "${_asan_bin}/clang_rt.asan_dynamic-x86_64.dll")
    else()
        set(BINK_ASAN_RUNTIME "${_asan_bin}/clang_rt.asan_dynamic-i386.dll")
    endif()
    if(NOT EXISTS "${BINK_ASAN_RUNTIME}")
        message(WARNING "ASan runtime not found: ${BINK_ASAN_RUNTIME}")
    endif()
endif()

function(bink_copy_asan_runtime target)
    if(ENABLE_ASAN AND EXISTS "${BINK_ASAN_RUNTIME}")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${BINK_ASAN_RUNTIME}"
                "$<TARGET_FILE_DIR:${target}>/"
            COMMENT "Copying ASan runtime next to ${target}"
        )
    endif()
endfunction()

# UndefinedBehaviorSanitizer (clang only): catches signed overflow, null
# dereference, misaligned access and other UB. MSVC has no UBSan, so this
# option is only effective with a Clang toolset (-T ClangCL).
#
# Note: there is no UBSan CI job. The 32-bit Windows clang toolchain does not
# ship a ubsan standalone runtime (clang_rt.ubsan_standalone-i386.lib), and
# MSBuild's ClangCL toolset does not link it, so a 32-bit UBSan build fails
# at link time. Keep ENABLE_UBSAN for users who have the runtime; it is not
# exercised in CI.
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer (clang -fsanitize=undefined)" OFF)
if(ENABLE_UBSAN)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ENABLE_UBSAN requires a Clang toolset (-T ClangCL)")
    endif()
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=undefined -fno-sanitize-recover=undefined")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=undefined -fno-sanitize-recover=undefined")
    add_link_options(-fsanitize=undefined)
endif()

# rdft butterfly kernels: MASM transcriptions of orig binkw32 1.0q, needed
# because the x87 evaluation order (which intermediates stay unrounded) cannot
# be expressed in C. src/bink_rdft.c only declares them, so every target that
# compiles it needs exactly these objects - keep the list here, not per-target.
set(BINK_RDFT_ASM_SOURCES
    ${CMAKE_SOURCE_DIR}/src/cftb1st.asm
    ${CMAKE_SOURCE_DIR}/src/rftfsub.asm
    ${CMAKE_SOURCE_DIR}/src/rftbsub.asm
    ${CMAKE_SOURCE_DIR}/src/bitrv2.asm
    ${CMAKE_SOURCE_DIR}/src/cft_old.asm
)

set(SOURCES
    src/binkw32.c
    src/bink_container.c
    src/bink_video.c
    src/bink_audio.c
    src/bink_audio_pending.c
    src/bink_audio_device.c
    src/bink_audio_state.c
    src/bink_thread.c
    src/bink_ddraw.c
    src/bink_deblock.c
    src/bink_deblock_avx2.c
    src/bink_info.c
    src/bink_lifecycle.c
    src/bink_pacing.c
    src/bink_stubs.c
    src/bink_timer.c
    src/bink_error.c
    src/bink_memory.c
    src/bink_cs.c
    src/bink_rdft.c
    src/bink_rdft_orig.c
    ${BINK_RDFT_ASM_SOURCES}
    src/bink_blit.c
    src/bink_bitstream.c
    src/bink_huffman.c
    src/bink_video_decoder.c
    src/bink_vlc.c
    src/bink_config.c
)

# DLL version resource (a.b.c.d). Override with -DBINK_VERSION=... (release CI
# derives it from the release tag).
set(BINK_VERSION "0.0.2.0" CACHE STRING "binkw32.dll file/product version (a.b.c.d)")
if(NOT BINK_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "BINK_VERSION must be a.b.c.d (got '${BINK_VERSION}')")
endif()
string(REPLACE "." "," BINK_FILEVERSION "${BINK_VERSION}")
configure_file(src/version_info.rc.in "${CMAKE_BINARY_DIR}/version_info.rc" @ONLY)

add_library(openbinkw32 SHARED
    ${SOURCES}
    src/exports.def
    ${CMAKE_BINARY_DIR}/version_info.rc
)

target_include_directories(openbinkw32 PRIVATE include)
target_compile_definitions(openbinkw32 PRIVATE
    _CRT_SECURE_NO_WARNINGS
    OPENBINKW32_EXPORTS
    BINK_STATIC_BUILD
)
if(ENABLE_ASAN)
    target_compile_options(openbinkw32 PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- /fsanitize=address /Zi>)
    target_link_options(openbinkw32 PRIVATE /DEBUG)
else()
    # C/C++-only: masm.targets forwards AdditionalOptions to ml.exe, which has
    # no /W3, /WX- or /GL (A1013). /Zi is valid for both.
    target_compile_options(openbinkw32 PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- /GL> $<$<CONFIG:Release>:/Zi>)
    # LTO: lets MSVC inline the cross-TU hot chain
    # GET_HUFF -> bink_vlc_decode -> bink_bs_read_bit (called millions of times
    # per frame on bit-bound bundle/DCT reads).
    #
    # Release also carries symbols (/Zi + /DEBUG) on top of /GL + /LTCG: the
    # shipped DLL is the optimized one, and OpenCppCoverage can only map its
    # src/ lines back to source when binkw32.pdb exists beside it (see the PDB
    # copies in tests/CMakeLists.txt). The VS generator turns these two into
    # <DebugInformationFormat> and <GenerateDebugInformation> for the Release
    # group only, so codegen and every other configuration stay as they were;
    # optimization level stays /O2. Debug/RelWithDebInfo keep CMake's default
    # /Zi + /DEBUG (CMP0141 still OLD), the ASan branch sets its own.
    #
    # /DEBUG on its own restores the pre-/RELEASE /OPT defaults (NOREF, NOICF),
    # which would ship every unreferenced function (343 KB -> 662 KB), so the
    # /RELEASE folding is requested explicitly; the PDB still describes every
    # folded COMDAT. /PDBALTPATH keeps the build machine's absolute path out of
    # the shipped image: only the file name (OUTPUT_NAME below) is recorded, and
    # debuggers/OpenCppCoverage resolve it next to the loaded module. The name is
    # spelled out instead of link's %_PDB% macro because MSBuild doubles every
    # '%' on the way to link.exe (the image ended up with %%%binkw32.pdb%%%).
    set(BINK_RELEASE_DEBUG_LINK_FLAGS
        /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:binkw32.pdb)
    target_link_options(openbinkw32 PRIVATE /LTCG
        $<$<CONFIG:Release>:${BINK_RELEASE_DEBUG_LINK_FLAGS}>)
endif()
# Audio must match orig's x87 float semantics (binkw32 1.0q era). MSVC's
# default for Win32 is /arch:SSE2, which rounds every float operation to
# single precision, while orig kept 80-bit intermediates and rounded only
# at stores — that ~1 ULP drift is enough to flip RDFT output across the
# .5 boundary of the float->s16 quantisation (acrc mismatch).
set_source_files_properties(
    src/bink_rdft.c
    src/bink_audio.c
    tools/fuzz/audio_slow.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:MSVC>:/arch:IA32>;$<$<C_COMPILER_ID:Clang>:-msse>"
)
# AVX2 intrinsics need the matching target feature under clang-cl; MSVC
# allows them without it, but setting it explicitly is harmless.
set_source_files_properties(
    src/bink_blit.c
    src/bink_video_decoder.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:Clang>:-mavx2>;$<$<C_COMPILER_ID:MSVC>:/arch:AVX2>"
)
target_link_libraries(openbinkw32 PRIVATE kernel32 user32 winmm)
target_compile_options(openbinkw32 PRIVATE /W4 /we4013 /analyze)
# MASM object files lack SAFESEH handlers; disable SAFESEH for the 32-bit
# DLL to avoid LNK2026/LNK1281 in Debug builds.
target_link_options(openbinkw32 PRIVATE /SAFESEH:NO)

set_target_properties(openbinkw32 PROPERTIES
    OUTPUT_NAME "binkw32"
    MODULE_PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    # Static CRT (/MT) for the shipped DLL only: matches orig binkw32 1.0q
    # (depends on nothing but KERNEL32/USER32/WINMM/GDI32 — no VCRUNTIME140,
    # no api-ms-win-crt-*, no msvcrt.dll). Tests keep the default /MD because
    # gtest_force_shared_crt is ON. Target-scoped so it never leaks into the
    # test/tool targets linked against GTest.
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

# Tests
option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Player tool
# Release carries /Zi + /DEBUG here too, Release-only: these flags cover the
# harness' own code, while src/ attribution for the player run comes through the
# copied binkw32.pdb (see the POST_BUILD copy below). /DEBUG also restores the
# old /OPT:NOREF, /OPT:NOICF defaults, so the /RELEASE folding is requested
# explicitly.
add_executable(test_bink_player tools/harness/test_bink_player.cpp)
target_link_libraries(test_bink_player PRIVATE kernel32 user32)
target_compile_options(test_bink_player PRIVATE $<$<CONFIG:Release>:/Zi>)
target_link_options(test_bink_player PRIVATE
    $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)

# Quick DLL test
add_executable(test_dll_api tools/harness/test_dll_api.cpp)
target_link_libraries(test_dll_api PRIVATE kernel32)

# Open/close workload for external leak detectors (Dr. Memory). Run through
# tools/check_drmemory.py, see docs/leak-check.md. Loads binkw32.dll itself,
# so it needs the freshly built DLL next to it (copy loop below).
add_executable(bink_leak_check tools/harness/bink_leak_check.c)
target_compile_options(bink_leak_check PRIVATE /W3 /WX-)
target_link_libraries(bink_leak_check PRIVATE kernel32)
add_dependencies(bink_leak_check openbinkw32)

# Byte-exact comparison harness vs the orig 1.0q DLL (64 flag/format combos).
# Needs the proprietary orig DLL at runtime: pass its path as argv[3] or set
# BINK_ORIG_DLL. Built unconditionally so `cmake --build` always provides it.
add_executable(cmp8 tools/compare/cmp8.c)
target_link_libraries(cmp8 PRIVATE kernel32)
add_executable(binkbuffer_check tools/compare/binkbuffer_check.c)
target_link_libraries(binkbuffer_check PRIVATE kernel32 user32 gdi32)

# Decode-throughput benchmark: same loop for ours, the orig 1.0q DLL, or any
# other binkw32 build. Usage: bench_decode <dll> <file.bik> [frames] [surface].
add_executable(bench_decode tools/bench/bench_decode.c)
target_link_libraries(bench_decode PRIVATE kernel32)

# Allocation profile: counts, sizes, lifetimes and peak live memory during
# open/decode/close through the RADSetMemory hook.
# Usage: alloc_profile <dll> <file.bik> [frames].
add_executable(alloc_profile tools/bench/alloc_profile.c)
target_compile_options(alloc_profile PRIVATE /W3 /WX-)
target_link_libraries(alloc_profile PRIVATE kernel32)

# Hot-path microbenchmarks: deblock_plane (Y/U/V 1080p), bink_audio_decode
# on real packets, and the DLL public audio path. Links the sources directly,
# like the audio tools.
# Usage: bench_hotpaths <file.bik> <binkw32.dll>.
add_executable(bench_hotpaths tools/bench/bench_hotpaths.c ${SOURCES})
target_include_directories(bench_hotpaths PRIVATE include)
target_compile_definitions(bench_hotpaths PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
)
target_compile_options(bench_hotpaths PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- >)
target_link_libraries(bench_hotpaths PRIVATE kernel32 user32 winmm)
target_link_options(bench_hotpaths PRIVATE /SAFESEH:NO)

# Re-derives the hashes asserted by tests/test_golden_frames.cpp from any
# binkw32 build (ours, or the orig 1.0q DLL) so a decode change can be checked
# against the reference: golden_hash <dll> <file.bik> [surface], one decode per
# process (the orig DLL carries state between decodes in a process).
add_executable(golden_hash tools/compare/golden_hash.c)
target_link_libraries(golden_hash PRIVATE kernel32)

# Bit-exact audio comparison between two binkw32 DLLs (ours vs orig 1.0q).
# Usage: audio_diff <our.dll> <file.bik> [orig.dll]. Needs the proprietary
# orig DLL at runtime: pass its path as argv[3] or set BINK_ORIG_DLL.
add_executable(audio_diff tools/compare/audio_diff.c tools/audio_walk.c ${SOURCES})
target_include_directories(audio_diff PRIVATE include tools)
target_compile_definitions(audio_diff PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
)
target_link_libraries(audio_diff PRIVATE kernel32 user32 winmm)
target_link_options(audio_diff PRIVATE /SAFESEH:NO)

# Independent audio cross-check: our full accumulator vs any raw s16le PCM
# dump (another decoder, an older build). Usage:
#   audio_crosscheck <file.bik> --ref-pcm <file.pcm> [--ref-channels N]
#                    [--track N]
# A raw PCM file carries no channel count, so the tool refuses to compare when
# --ref-channels (default 1) disagrees with our layout.
add_executable(audio_crosscheck tools/compare/audio_crosscheck.c
               tools/audio_walk.c ${SOURCES})
target_include_directories(audio_crosscheck PRIVATE include tools)
target_compile_definitions(audio_crosscheck PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
)
target_compile_options(audio_crosscheck PRIVATE $<$<COMPILE_LANGUAGE:C>:/W3 /WX- >)
target_link_libraries(audio_crosscheck PRIVATE kernel32 user32 winmm)
target_link_options(audio_crosscheck PRIVATE /SAFESEH:NO)

# Differential fuzzer: our DLL vs orig 1.0q on mutated (damaged) inputs.
# Child mode runs one API sequence under an exception filter; campaign mode
# mutates corpus files with a seeded PRNG and diffs the result lines.
# --decode-audio links the library sources and the same container walk as
# audio_correctness (tools/audio_walk.c), so ASan instruments the packet
# parsing and bink_audio_decode themselves rather than a loaded DLL.
add_executable(fuzz tools/fuzz/fuzz.c tools/fuzz/decode_only.c
                    tools/fuzz/audio_only.c tools/fuzz/audio_decode_fuzz.c
                    tools/fuzz/container_fuzz.c tools/fuzz/bits_fuzz.c
                    tools/fuzz/coeffs_fuzz.c tools/fuzz/audio_slow.c
                    tools/audio_walk.c ${SOURCES})
target_include_directories(fuzz PRIVATE include tools)
target_compile_definitions(fuzz PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
    $<$<BOOL:${ENABLE_ASAN}>:BINK_ASAN=1>
)
target_compile_options(fuzz PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- >)
target_link_libraries(fuzz PRIVATE kernel32 user32 winmm)
target_link_options(fuzz PRIVATE /SAFESEH:NO)
bink_copy_asan_runtime(fuzz)

# libFuzzer harness for the container parser. Only usable with clang-cl
# (-fsanitize=fuzzer); MSVC builds skip it.
option(BUILD_LIBFUZZER "Build libFuzzer harnesses (requires clang)" OFF)
if(BUILD_LIBFUZZER AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    add_executable(container_libfuzzer tools/fuzz/container_libfuzzer.c ${SOURCES})
    target_include_directories(container_libfuzzer PRIVATE include tools)
    target_compile_definitions(container_libfuzzer PRIVATE
        _CRT_SECURE_NO_WARNINGS
        BINK_STATIC_BUILD
    )
    target_compile_options(container_libfuzzer PRIVATE
        -fsanitize=fuzzer,address -g)
    target_link_options(container_libfuzzer PRIVATE
        -fsanitize=fuzzer,address)
endif()

# Audio-correctness tool. Links the sources directly (like the unit tests), so
# --internal can drive bink_audio_* on tracks the public BinkOpenTrack gate
# rejects: that gate requires flags bit 15 (0x8000) and every DCT track (0x1000)
# lacks it, so no DCT PCM is reachable through the DLL API even though BinkOpen
# already builds a decoder for the track. --internal also writes the raw
# interleaved s16le stream (--dump) for the FFmpeg comparison in
# tools/compare/dct_vs_ffmpeg.ps1; it replaced the old dct_pcm_dump tool.
add_executable(audio_correctness tools/compare/audio_correctness.c
               tools/audio_walk.c ${SOURCES})
target_include_directories(audio_correctness PRIVATE include tools)
target_compile_definitions(audio_correctness PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
)
target_compile_options(audio_correctness PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- >)
target_link_libraries(audio_correctness PRIVATE kernel32 user32 winmm)
target_link_options(audio_correctness PRIVATE /SAFESEH:NO)
# Rebuilds tests/fixtures/bik_{dct,rdft}_dc.bik — the committed synthetic audio
# fixtures — from the block/container layout documented in its header. CTest
# runs it with --check against each committed file, so the binaries stay
# auditable.
add_executable(make_audio_fixtures tools/compare/make_audio_fixtures.c)
target_compile_options(make_audio_fixtures PRIVATE /W3 /WX-)

# Standalone seek check on a real multi-track .bik. Links the sources directly
# (like audio_correctness) so it runs without the full GTest suite, and pins
# the seek result by hash.
add_executable(seek_correctness tools/compare/seek_correctness.c ${SOURCES})
target_include_directories(seek_correctness PRIVATE include tools)
target_compile_definitions(seek_correctness PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
)
target_compile_options(seek_correctness PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX- >)
target_link_libraries(seek_correctness PRIVATE kernel32 user32 winmm)
target_link_options(seek_correctness PRIVATE /SAFESEH:NO)

# Dumps our decoded frames as raw YV12 for differential comparison vs FFmpeg.
add_executable(frame_dump tools/compare/frame_dump.c)
target_link_libraries(frame_dump PRIVATE kernel32)

# Manual diagnostic: dump frame N decoded YUV from BOTH our and original DLL,
# diff them, report first differing 8x8 block. Not a ctest entry.
add_executable(yuv_diff tools/compare/yuv_diff.c)
target_link_libraries(yuv_diff PRIVATE kernel32)

# These tools live in ${CMAKE_BINARY_DIR}/<Config>/ and LoadLibraryA("binkw32.dll")
# from their own directory, so they need the freshly built DLL next to them.
# The PDB travels with it (via copy_if_exists.cmake, same as the test targets):
# a coverage run over the harness can only map the DLL's src/ lines back to
# source when binkw32.pdb sits beside the loaded module.
foreach(tool test_bink_player test_dll_api bink_leak_check fuzz)
    add_custom_command(TARGET ${tool} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:openbinkw32>
            $<TARGET_FILE_DIR:${tool}>/binkw32.dll
        COMMAND ${CMAKE_COMMAND}
            "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
            "-DDST=$<TARGET_FILE_DIR:${tool}>/binkw32.pdb"
            -P ${CMAKE_SOURCE_DIR}/tests/copy_if_exists.cmake
        COMMENT "Copying binkw32.dll (+pdb) next to ${tool}"
    )
endforeach()

add_custom_command(TARGET frame_dump POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:frame_dump>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:frame_dump>/binkw32.pdb"
        -P ${CMAKE_SOURCE_DIR}/tests/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) next to frame_dump"
)

add_custom_command(TARGET yuv_diff POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:yuv_diff>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:yuv_diff>/binkw32.pdb"
        -P ${CMAKE_SOURCE_DIR}/tests/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) next to yuv_diff"
)

# CTest registrations for the harness tools. Both need a real .bik to open;
# third-party/ holds the checked-in fixtures (gitignored binary deps).
if(BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
    # Smoke: load the DLL, resolve exports by name + ordinal, open a file.
    add_test(NAME test_dll_api
        COMMAND test_dll_api "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
    # Decode a short frame window through the DLL (30 frames, no bench/tail).
    add_test(NAME test_bink_player
        COMMAND test_bink_player "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik" 5 30)
endif()

if(BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/ra2.bik")
    add_test(NAME test_dll_api_ra2
        COMMAND test_dll_api "${CMAKE_SOURCE_DIR}/tests/fixtures/ra2.bik")
    add_test(NAME test_bink_player_ra2
        COMMAND test_bink_player "${CMAKE_SOURCE_DIR}/tests/fixtures/ra2.bik" 5 30)
    add_test(NAME audio_internal_ra2
        COMMAND audio_correctness --internal
            "${CMAKE_SOURCE_DIR}/tests/fixtures/ra2.bik" 7374E864)
    add_test(NAME audio_api_ra2
        COMMAND audio_correctness --api
            "${CMAKE_SOURCE_DIR}/tests/fixtures/ra2.bik" FDB84D70)
endif()

# Bit-exact PCM audio differential testing: our DLL vs the original 1.0q DLL.
set(BINK_ORIG_DLL "" CACHE FILEPATH "Path to the original binkw32_1.0q.dll")
if(NOT BINK_ORIG_DLL)
    foreach(_cand
            "$ENV{BINK_ORIG_DLL}")
        if(_cand AND EXISTS "${_cand}")
            set(BINK_ORIG_DLL "${_cand}" CACHE FILEPATH "Path to the original binkw32_1.0q.dll" FORCE)
            break()
        endif()
    endforeach()
endif()

option(BINK_REQUIRE_ORIG_DLL
    "Fail the configure step when the original binkw32_1.0q.dll is missing"
    OFF)
if(BINK_REQUIRE_ORIG_DLL AND NOT EXISTS "${BINK_ORIG_DLL}")
    message(FATAL_ERROR
        "BINK_REQUIRE_ORIG_DLL=ON but the original binkw32_1.0q.dll was not found; pass -DBINK_ORIG_DLL or set BINK_ORIG_DLL")
endif()

if(BUILD_TESTS AND EXISTS "${BINK_ORIG_DLL}")
    if(EXISTS "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
        add_test(NAME audio_diff_yuri_movie
            COMMAND audio_diff
                "$<TARGET_FILE:openbinkw32>"
                "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik"
                "${BINK_ORIG_DLL}")
        set_tests_properties(audio_diff_yuri_movie PROPERTIES
            TIMEOUT 300)
    endif()
    # Differential: BinkGoto (to keyframe) vs original DLL, byte-exact frames.
    if(EXISTS "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
        add_test(NAME cmp8_goto_keyframe
            COMMAND cmp8
                "$<TARGET_FILE:openbinkw32>"
                "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik"
                "${BINK_ORIG_DLL}")
        set_tests_properties(cmp8_goto_keyframe PROPERTIES
            TIMEOUT 300)
    endif()
endif()

# Exercise audio_crosscheck itself: our accumulator on committed fixtures vs
# the committed mono golden PCM (RDFT, DCT, and the stereo->mono gate case).
# Any sample difference exits nonzero.
if(BUILD_TESTS)
    foreach(_name bik_dct_dc bik_rdft_dc bik_dct_stereo_dc
                  bik_rdft_stereo_dc)
        if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik"
           AND EXISTS "${CMAKE_SOURCE_DIR}/tests/golden/${_name}_track0.pcm")
            # The stereo fixtures are the ones that can catch a channel swap.
            if(_name MATCHES "stereo")
                set(_ch 2)
            else()
                set(_ch 1)
            endif()
            add_test(NAME audio_crosscheck_${_name}
                COMMAND audio_crosscheck
                    "${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik"
                    --ref-pcm "${CMAKE_SOURCE_DIR}/tests/golden/${_name}_track0.pcm"
                    --ref-channels ${_ch})
        endif()
    endforeach()

    # The synthetic fixtures must stay identical to their generator.
    foreach(_name bik_dct_dc bik_rdft_dc bik_dct_stereo_dc bik_rdft_stereo_dc)
        if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik")
            add_test(NAME make_audio_fixtures_${_name}
                COMMAND make_audio_fixtures --check
                    "${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik")
        endif()
    endforeach()


    # Generated 2-track fixture (real stereo 22050 Hz track + mono 44100 Hz
    # RDFT track): both tracks must decode with distinct metadata and PCM.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(NOT Python3_Interpreter_FOUND)
        message(STATUS "multitrack_fixture test skipped: Python 3 interpreter not found")
    elseif(NOT EXISTS "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
        message(STATUS "multitrack_fixture test skipped: third-party/yuri_movie.bik is missing")
    else()
        add_test(NAME multitrack_fixture
            COMMAND ${CMAKE_COMMAND}
                "-DPYTHON=${Python3_EXECUTABLE}"
                "-DSCRIPT=${CMAKE_SOURCE_DIR}/tools/compare/make_multitrack_fixture.py"
                "-DSOURCE=${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik"
                "-DOUTPUT=${CMAKE_BINARY_DIR}/multitrack_fixture.bik"
                "-DTOOL=$<TARGET_FILE:audio_correctness>"
                -P "${CMAKE_SOURCE_DIR}/tests/multitrack_fixture.cmake")
        set_tests_properties(multitrack_fixture PROPERTIES TIMEOUT 120)
    endif()

endif()

# Second audio oracle: FFmpeg decodes the same bitstream independently, so a
# match here checks our audio path, not just our own tool. FFmpeg's binkaudio
# computes in single precision, so a small |delta| is expected.
# ffmpeg used as an independent audio reference. Set -DBINK_FFMPEG_EXE to the
# executable, or -DBINK_FFMPEG_DIR to the directory that holds ffmpeg.exe
# (<dir>/ffmpeg.exe or <dir>/bin/ffmpeg.exe). Empty = auto-detect (cache, env,
# well-known paths, then PATH).
set(BINK_FFMPEG_EXE "" CACHE FILEPATH
    "ffmpeg executable used as an independent audio reference (empty = auto-detect)")
set(BINK_FFMPEG_DIR "" CACHE PATH
    "Directory containing ffmpeg.exe (empty = auto-detect)")
option(BINK_REQUIRE_FFMPEG
    "Fail the configure step when ffmpeg is missing"
    OFF)
# Resolve <dir>/ffmpeg.exe or <dir>/bin/ffmpeg.exe into outvar (empty if none).
function(_bink_ffmpeg_from_dir dir outvar)
    set(${outvar} "" PARENT_SCOPE)
    if(NOT "${dir}" STREQUAL "")
        foreach(_sub "/ffmpeg.exe" "/bin/ffmpeg.exe")
            if(EXISTS "${dir}${_sub}")
                set(${outvar} "${dir}${_sub}" PARENT_SCOPE)
                return()
            endif()
        endforeach()
    endif()
endfunction()
# -DBINK_FFMPEG_EXE may name a directory; a stale cached path is re-detected.
if(BINK_FFMPEG_EXE AND IS_DIRECTORY "${BINK_FFMPEG_EXE}")
    _bink_ffmpeg_from_dir("${BINK_FFMPEG_EXE}" _found)
    set(BINK_FFMPEG_EXE "${_found}" CACHE FILEPATH
        "ffmpeg executable used as an independent audio reference" FORCE)
endif()
if(BINK_FFMPEG_EXE AND NOT EXISTS "${BINK_FFMPEG_EXE}")
    set(BINK_FFMPEG_EXE "" CACHE FILEPATH
        "ffmpeg executable used as an independent audio reference (empty = auto-detect)" FORCE)
endif()
if(NOT BINK_FFMPEG_EXE)
    foreach(_dir "${BINK_FFMPEG_DIR}" "$ENV{BINK_FFMPEG_DIR}")
        _bink_ffmpeg_from_dir("${_dir}" _found)
        if(_found)
            set(BINK_FFMPEG_EXE "${_found}" CACHE FILEPATH
                "ffmpeg used as an independent audio reference" FORCE)
            break()
        endif()
    endforeach()
endif()
if(NOT BINK_FFMPEG_EXE)
    set(_cand "$ENV{BINK_FFMPEG_EXE}")
    if(_cand AND IS_DIRECTORY "${_cand}")
        _bink_ffmpeg_from_dir("${_cand}" _found)
    elseif(_cand AND EXISTS "${_cand}")
        set(_found "${_cand}")
    else()
        set(_found "")
    endif()
    if(_found)
        set(BINK_FFMPEG_EXE "${_found}" CACHE FILEPATH
            "ffmpeg used as an independent audio reference" FORCE)
    endif()
endif()
if(NOT BINK_FFMPEG_EXE)
    find_program(_ffmpeg_on_path NAMES ffmpeg ffmpeg.exe)
    if(_ffmpeg_on_path)
        set(BINK_FFMPEG_EXE "${_ffmpeg_on_path}" CACHE FILEPATH
            "ffmpeg used as an independent audio reference" FORCE)
    endif()
endif()
# CI sets this so the audio_vs_ffmpeg tests cannot be skipped silently.
if(BINK_REQUIRE_FFMPEG AND NOT BINK_FFMPEG_EXE)
    message(FATAL_ERROR
        "BINK_REQUIRE_FFMPEG=ON but ffmpeg was not found: install it, put it on "
        "PATH, or set -DBINK_FFMPEG_EXE or -DBINK_FFMPEG_DIR")
endif()

if(BUILD_TESTS AND BINK_FFMPEG_EXE)
    # Tolerances are measured against the pinned ffmpeg 7.1 in CI: the synthetic
    # constant fixtures decode bit-exact, real audio reaches 2 (bik_dct_real
    # currently differs by at most 1).
    foreach(_name bik_dct_dc bik_rdft_dc bik_dct_stereo_dc
                  bik_rdft_stereo_dc bik_dct_real)
        if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik")
            if(_name MATCHES "stereo" OR _name STREQUAL "bik_dct_real")
                set(_channels 2)
            else()
                set(_channels 1)
            endif()
            if(_name STREQUAL "bik_gray_flag" OR _name STREQUAL "bik_dct_real")
                set(_tolerance 2)   # whole budget: a larger delta is a regression
            else()
                set(_tolerance 0)   # bit-exact
            endif()
            add_test(NAME audio_vs_ffmpeg_${_name}
                COMMAND ${CMAKE_COMMAND}
                    -DFFMPEG=${BINK_FFMPEG_EXE}
                    -DTOOL=$<TARGET_FILE:audio_crosscheck>
                    -DBIK=${CMAKE_SOURCE_DIR}/tests/fixtures/${_name}.bik
                    -DTRACK=0 -DCHANNELS=${_channels} -DTOLERANCE=${_tolerance}
                    -DOUTDIR=${CMAKE_BINARY_DIR}/ffmpeg_crosscheck
                    -P ${CMAKE_SOURCE_DIR}/tools/compare/ffmpeg_crosscheck.cmake)
        endif()
    endforeach()
endif()


add_executable(cmp_alpha tools/compare/cmp_alpha.c)
target_include_directories(cmp_alpha PRIVATE include)
target_link_libraries(cmp_alpha PRIVATE kernel32)

# Google Benchmark microbenchmarks (blit, IDCT, Huffman).
# Off by default: the target fetches google/benchmark with FetchContent.
option(BINK_BUILD_MICROBENCH "Build Google Benchmark microbenchmarks" OFF)
if(BINK_BUILD_MICROBENCH)
    include(FetchContent)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        google_benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG v1.9.1
    )
    FetchContent_MakeAvailable(google_benchmark)
    add_executable(bench_micro tools/bench/bench_micro.cpp ${SOURCES})
    target_include_directories(bench_micro PRIVATE include)
    target_compile_definitions(bench_micro PRIVATE
        _CRT_SECURE_NO_WARNINGS
        BINK_STATIC_BUILD
    )
    target_compile_options(bench_micro PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W3 /WX->)
    target_link_libraries(bench_micro PRIVATE benchmark::benchmark kernel32 user32 winmm)
    target_link_options(bench_micro PRIVATE /SAFESEH:NO)
endif()
