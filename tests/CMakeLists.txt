cmake_minimum_required(VERSION 3.28)
project(openbinkw32_tests LANGUAGES C CXX)

include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()

# Match the top-level target's float/AVX compile flags for the sources that
# need them (clang-cl requires explicit target features).
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:MSVC>:/arch:IA32>;$<$<C_COMPILER_ID:Clang>:-msse2>"
)
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_blit.c
    ${CMAKE_SOURCE_DIR}/src/bink_video_decoder.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:Clang>:-mavx2>;$<$<C_COMPILER_ID:MSVC>:/arch:AVX2>"
)

# Release builds of the test binaries carry /Zi + /DEBUG, Release-only, exactly
# like openbinkw32 in the top-level CMakeLists. For openbinkw32_tests this PDB
# is what maps the src/ lines back to source (src/*.c is compiled into the
# exe); for openbinkw32_apitests the src/ lines are mapped through the copied
# binkw32.pdb, and these flags only cover the test harness code. Release is the
# configuration the coverage audit runs against, so without symbols the unit and
# API legs instrument the process but attribute almost nothing. The /RELEASE
# /OPT folding is requested explicitly because /DEBUG on its own restores the
# old /OPT:NOREF, /OPT:NOICF defaults.
function(bink_release_symbols target)
    target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(${target} PRIVATE
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
endfunction()

# =============================================================================
# Target 1: Unit tests — compile source files directly, no DLL linkage
#
# These tests test internal implementation details by calling functions
# compiled directly into the test executable.
# =============================================================================

set(UNIT_TEST_SOURCES
    test_bink_container.cpp
    test_bink_blit.cpp
    test_golden_frames.cpp
    test_bitstream.cpp
    test_bitstream_property.cpp    test_huffman.cpp
    test_video_decoder.cpp
    test_rdft.cpp
    test_audio.cpp
    test_audio_walk.cpp
    test_audio_golden.cpp
    test_vlc.cpp
    test_config.cpp
    test_video.cpp
    test_util.cpp
    test_scale_switch.cpp
)

set(UNIT_TEST_IMPL_SOURCES
    ${CMAKE_SOURCE_DIR}/src/bink_container.c
    ${CMAKE_SOURCE_DIR}/src/bink_video.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio_pending.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio_device.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio_state.c
    ${CMAKE_SOURCE_DIR}/src/bink_thread.c
    ${CMAKE_SOURCE_DIR}/src/bink_ddraw.c
    ${CMAKE_SOURCE_DIR}/src/bink_deblock.c
    ${CMAKE_SOURCE_DIR}/src/bink_deblock_avx2.c
    ${CMAKE_SOURCE_DIR}/src/bink_info.c
    ${CMAKE_SOURCE_DIR}/src/bink_lifecycle.c
    ${CMAKE_SOURCE_DIR}/src/bink_pacing.c
    ${CMAKE_SOURCE_DIR}/src/bink_stubs.c
    ${CMAKE_SOURCE_DIR}/src/bink_timer.c
    ${CMAKE_SOURCE_DIR}/src/bink_error.c
    ${CMAKE_SOURCE_DIR}/src/bink_memory.c
    ${CMAKE_SOURCE_DIR}/src/bink_cs.c
         ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
     ${CMAKE_SOURCE_DIR}/src/bink_rdft_orig.c
     # MASM rdft kernels, shared with the DLL target (defined in the top-level
    # CMakeLists): bink_rdft.c only declares them, so the tests need the same
    # objects the DLL gets.
    ${BINK_RDFT_ASM_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/bink_blit.c
    ${CMAKE_SOURCE_DIR}/src/bink_bitstream.c
    ${CMAKE_SOURCE_DIR}/src/bink_huffman.c
    ${CMAKE_SOURCE_DIR}/src/bink_video_decoder.c
    ${CMAKE_SOURCE_DIR}/src/bink_vlc.c
    ${CMAKE_SOURCE_DIR}/src/bink_config.c
    ${CMAKE_SOURCE_DIR}/src/binkw32.c
    ${CMAKE_SOURCE_DIR}/tools/audio_walk.c
)

add_executable(openbinkw32_tests
    ${UNIT_TEST_SOURCES}
    ${UNIT_TEST_IMPL_SOURCES}
)

target_include_directories(openbinkw32_tests PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/tools)
target_compile_definitions(openbinkw32_tests PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
    $<$<BOOL:${ENABLE_ASAN}>:BINK_ASAN=1>
    # Container/media fixtures used by the unit tests. Baked in at
    # configure time so tests don't hardcode a drive letter.
    "BINK_TEST_FIXTURE_DIR=\"${CMAKE_SOURCE_DIR}/tests/fixtures\""
    "BINK_TEST_GOLDEN_DIR=\"${CMAKE_SOURCE_DIR}/tests/golden\""
    # Real-content .bik fixtures. They are too big for raw PCM goldens, so
    # test_audio_golden.cpp pins their audio by digest instead.
    "BINK_TEST_THIRD_PARTY_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
target_compile_options(openbinkw32_tests PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /we4013 /analyze>)
# Match the DLL: audio sources keep orig's x87 float semantics (see top-level
# CMakeLists) so unit tests and the shipped DLL agree bit-for-bit.
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio_pending.c
    PROPERTIES COMPILE_OPTIONS "/arch:IA32"
)
target_link_libraries(openbinkw32_tests PRIVATE GTest::gtest_main kernel32 user32 winmm)
target_link_options(openbinkw32_tests PRIVATE /SAFESEH:NO)
bink_release_symbols(openbinkw32_tests)

bink_copy_asan_runtime(openbinkw32_tests)
add_test(NAME openbinkw32_tests COMMAND openbinkw32_tests)

# =============================================================================
# Target 2: API tests — link against DLL, test exported functions
#
# These tests load binkw32.dll via LoadLibraryA + GetProcAddress to verify
# that all exported functions exist and behave correctly through the DLL API.
# =============================================================================

set(API_TEST_SOURCES
    test_stubs.cpp
    test_exports.cpp
    test_audio_output.cpp
)

add_executable(openbinkw32_apitests
    ${API_TEST_SOURCES}
)

target_include_directories(openbinkw32_apitests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_apitests PRIVATE
    _CRT_SECURE_NO_WARNINGS
    # Location of the real .bik fixtures the API tests need. Baked in at
    # configure time so tests don't hardcode a drive letter; the tests skip
    # gracefully when a fixture is genuinely absent.
    "BINK_TEST_DATA_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
# winmm: test_audio_output.cpp opens the device, polls waveOutGetPosition and
# checks waveOutGetNumDevs; the volume pair is read from the DLL's import.
target_link_libraries(openbinkw32_apitests PRIVATE GTest::gtest_main openbinkw32 kernel32 user32 winmm)
bink_release_symbols(openbinkw32_apitests)

bink_copy_asan_runtime(openbinkw32_apitests)
add_test(NAME openbinkw32_apitests COMMAND openbinkw32_apitests)

# Copy DLL to API test directory so LoadLibraryA("binkw32.dll") works.
# The PDB travels with it: OpenCppCoverage (and any debugger) can only map
# DLL lines back to sources when binkw32.pdb sits next to binkw32.dll (Release
# carries /Zi + /DEBUG too, see the openbinkw32 flags in the top-level
# CMakeLists). The copy still goes through copy_if_exists.cmake so a
# configuration that ever drops debug info cannot fail the build over it.
add_custom_command(TARGET openbinkw32_apitests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_apitests>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_apitests>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to API test directory"
)

# =============================================================================
# Target 3: fake MSS32.DLL — Miles loader fixture for the API tests
#
# BinkOpenMiles (orig 10028F90) resolves 23 stdcall _AIL_* entry points out
# of MSS32.DLL by decorated name; tests/fake_mss32.c implements the whole set
# over a queryable state block so test_audio_output.cpp can drive the loader,
# the Miles DEVOPEN and every vtable slot without a real Miles install. The
# output name MSS32 + the default ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>
# location put it next to the API test exe, where LoadLibraryA's
# application-directory-first search picks it up ahead of any system Miles.
# =============================================================================
add_library(fake_mss32 SHARED fake_mss32.c)
set_target_properties(fake_mss32 PROPERTIES OUTPUT_NAME MSS32)
target_compile_options(fake_mss32 PRIVATE /W3 /WX-)
add_dependencies(openbinkw32_apitests fake_mss32)

# =============================================================================
# Target 4: real-device tests — DirectSound + DirectDraw on live hardware
#
# Separate binary on purpose. Installing a Bink sound driver is a process-wide
# one-way switch (orig 10007E50), and openbinkw32_apitests already latches
# waveOut in test_audio_output.cpp. Running these here gives a clean process,
# so BinkOpenDirectSound can actually own the device. DirectDraw is likewise
# process-wide (g_ddraw/g_primary stay latched for the life of the process).
#
# This is the only binary that reaches the ~1400 presentation/audio lines the
# unit suites cannot: bink_ds_devopen / ds_apply_settings / ds_* and the whole
# dd_* + BinkBuffer* family.
# =============================================================================
add_executable(openbinkw32_realtests test_real_device.cpp)
target_include_directories(openbinkw32_realtests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_realtests PRIVATE
    _CRT_SECURE_NO_WARNINGS
    "BINK_TEST_DATA_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
# gdi32: MakeHiddenWindow uses GetStockObject for the class background brush.
# dsound/ddraw are deliberately NOT linked - the probes resolve
# DirectSoundCreate/DirectDrawCreate through GetProcAddress so a missing
# device degrades to a skip instead of a load failure.
target_link_libraries(openbinkw32_realtests PRIVATE GTest::gtest_main openbinkw32 kernel32 user32 gdi32)

bink_copy_asan_runtime(openbinkw32_realtests)
add_test(NAME openbinkw32_realtests COMMAND openbinkw32_realtests)

# Same DLL+PDB placement as the API tests, for the same coverage reason.
add_custom_command(TARGET openbinkw32_realtests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_realtests>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_realtests>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to real-device test directory"
)

# =============================================================================
# Target 5: no-latency Miles fixture — MSS32.DLL WITHOUT _AIL_digital_latency@4
#
# binkw32 latches g_mssModule and every resolved _AIL_* entry point for the
# life of the process (binkw32.c:1603-1665), so a binary that already drove
# the full fake MSS32 (the API tests) can never observe the missing-export
# fallback. This tiny binary runs in its own process with its own MSS32 build
# (fake_mss32.c minus the latency export) to reach binkw32.c:1663-1664 and
# the 64ms stub (1535-1538, called through DEVOPEN's digLatency call at 1574).
# binkw32.dll + PDB are copied next to the exe: the loader must pick THIS
# dll up, and OpenCppCoverage needs the PDB beside the loaded module.
# =============================================================================
add_executable(openbinkw32_nolat test_miles_nolat.cpp)
target_include_directories(openbinkw32_nolat PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_nolat PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(openbinkw32_nolat PRIVATE /W3 /WX-)
target_link_libraries(openbinkw32_nolat PRIVATE GTest::gtest_main kernel32 user32)
set_target_properties(openbinkw32_nolat PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_CURRENT_BINARY_DIR}/nolat
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_CURRENT_BINARY_DIR}/nolat
)
add_custom_command(TARGET openbinkw32_nolat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_nolat>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_nolat>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to no-latency test directory"
)

add_library(fake_mss32_nolat SHARED fake_mss32.c)
set_target_properties(fake_mss32_nolat PROPERTIES
    OUTPUT_NAME MSS32
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_CURRENT_BINARY_DIR}/nolat
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_CURRENT_BINARY_DIR}/nolat
    # Keep the import library (.lib/.exp) and PDB out of tests/Release: the
    # shared fake_mss32 target writes MSS32.lib/.exp there too, and a parallel
    # build races on the same file (LNK1104).
    ARCHIVE_OUTPUT_DIRECTORY_RELEASE ${CMAKE_CURRENT_BINARY_DIR}/nolat
    ARCHIVE_OUTPUT_DIRECTORY_DEBUG ${CMAKE_CURRENT_BINARY_DIR}/nolat
    PDB_OUTPUT_DIRECTORY_RELEASE ${CMAKE_CURRENT_BINARY_DIR}/nolat
    PDB_OUTPUT_DIRECTORY_DEBUG ${CMAKE_CURRENT_BINARY_DIR}/nolat
)
target_compile_definitions(fake_mss32_nolat PRIVATE FAKE_MSS_NO_LATENCY)
target_compile_options(fake_mss32_nolat PRIVATE /W3 /WX-)
add_dependencies(openbinkw32_nolat fake_mss32_nolat)

bink_copy_asan_runtime(openbinkw32_nolat)
add_test(NAME openbinkw32_nolat COMMAND openbinkw32_nolat)

# =============================================================================
# Target 6: audio-CS first-touch race — binkw32.c:72 wait branch
#
# g_audioCSState latches at 2 for the life of the process (nothing ever
# resets the CRITICAL_SECTION), so the else at binkw32.c:71-72 is reachable
# exactly once: the first-ever audio_cs_enter, and only if a second thread
# loses the 0->1 CAS while the winner is inside InitializeCriticalSection.
# Every other binary reaches that first touch single-threaded (its first
# audio call runs alone), so this one pre-spins K workers on a go flag and
# releases them together onto BinkSetSoundOnOff -> output_close -> :179.
# Own process, own DLL copy: the CS state has to start at 0, and the PDB
# next to the DLL is what lets OpenCppCoverage map :72 back to source.
# =============================================================================
add_executable(openbinkw32_csrace test_cs_race.cpp)
target_include_directories(openbinkw32_csrace PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_csrace PRIVATE
    _CRT_SECURE_NO_WARNINGS
    "BINK_TEST_DATA_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
target_compile_options(openbinkw32_csrace PRIVATE /W3 /WX-)
# winmm: the waveOutGetNumDevs probe; dsound is deliberately not linked.
target_link_libraries(openbinkw32_csrace PRIVATE
    GTest::gtest_main openbinkw32 kernel32 user32 winmm
)
add_custom_command(TARGET openbinkw32_csrace POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_csrace>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_csrace>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to CS-race test directory"
)

bink_copy_asan_runtime(openbinkw32_csrace)
add_test(NAME openbinkw32_csrace COMMAND openbinkw32_csrace)

# =============================================================================
# Target 7: Miles decode path — a real movie through the fake MSS32 fixture
#
# The pending ring between BinkDoFrame and the audio device is shared by
# waveOut / DirectSound / Miles, but only one sound system can ever be
# installed per process: BinkSetSoundSystem refuses a different func once a
# handle has opened a device (orig 10007E50, and the open count never comes
# back down). The unit and API binaries both open a device, so the Miles feed
# path gets its own process — this one installs BinkOpenMiles over the fake
# MSS32.DLL (built next to it by target 3) and replays the fake's record of
# the PCM _AIL_load_sample_buffer was handed against the decoded frame.
# =============================================================================
add_executable(openbinkw32_miles test_miles_audio.cpp)
target_include_directories(openbinkw32_miles PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_miles PRIVATE
    _CRT_SECURE_NO_WARNINGS
    "BINK_TEST_DATA_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
target_compile_options(openbinkw32_miles PRIVATE /W3 /WX-)
target_link_libraries(openbinkw32_miles PRIVATE
    GTest::gtest_main openbinkw32 kernel32 user32
)
# MSS32.DLL is the shared fake fixture built for target 3.
add_dependencies(openbinkw32_miles fake_mss32)
bink_copy_asan_runtime(openbinkw32_miles)
add_test(NAME openbinkw32_miles COMMAND openbinkw32_miles)

# Same DLL+PDB placement as the other binaries, for the same coverage reason.
add_custom_command(TARGET openbinkw32_miles POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_miles>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_miles>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to Miles test directory"
)

# ============================================================================
# Target 8: audio correctness — per-track PCM digests from the committed
# fixture
#
# audio_correctness is built from the library sources (CMakeLists.txt), so
# both lines run in-process and pin the decoded PCM, not just "it did not
# crash". --api hashes the per-frame slice BinkGetTrackData hands an
# application; --internal walks the container's audio packets itself and
# hashes every sample they decode, which is the only path a DCT track can
# take (the public gate rejects flags bit 0x1000).
#
# The CRCs below were captured from the committed fixture and are expected to
# be reproduced bit-for-bit on every build: a change in either path shows up
# as a mismatch instead of a silently different soundtrack.
# ============================================================================


# Synthetic legs. tools/compare/make_audio_fixtures.c builds and documents
# both containers from one DC-only block, so each digest means "every sample
# is this constant" rather than "this is what the decoder produced once":
#   bik_dct_dc.bik  - DCT track -> 16384 (samples=1920)
#   bik_rdft_dc.bik - RDFT track -> 12288 (samples=1920)
# The *_fixture tests re-derive each file and compare it byte for byte, so the
# committed binaries cannot drift from their generator.
add_test(NAME audio_internal_dct COMMAND audio_correctness --internal
    "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_dct_dc.bik" 74E0A9C5)
add_test(NAME audio_dct_fixture COMMAND make_audio_fixtures --check
    "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_dct_dc.bik")
add_test(NAME audio_internal_rdft_dc COMMAND audio_correctness --internal
    "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_rdft_dc.bik" A3C2A9C5)

add_test(NAME audio_rdft_fixture COMMAND make_audio_fixtures --check
    "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_rdft_dc.bik")

# Real-content audio pins (only when the (gitignored) third-party files are
# present). --internal walks the container's audio packets; --api exercises
# the application-visible track path.
if(EXISTS "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik")
    add_test(NAME audio_internal_yuri_movie COMMAND audio_correctness --internal
        "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik" 6B015DC5)
    add_test(NAME audio_api_yuri_movie COMMAND audio_correctness --api
        "${CMAKE_SOURCE_DIR}/third-party/yuri_movie.bik" 0F60C498)
endif()
# Real DCT audio: audio-only BIKi from the first 55 packets of the FFmpeg FATE
# binkaudio_dct.bik sample (44000 Hz stereo); PCM is within +-1 sample of FFmpeg.
if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_dct_real.bik")
    add_test(NAME audio_internal_dct_real COMMAND audio_correctness --internal
        "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_dct_real.bik" 3C85F30E)
endif()

# Real 2-track BIKi recording (2843 frames, 48000 Hz stereo and 24000 Hz mono tracks).
# Digests were confirmed bit-exact against the original 1.0q DLL by audio_diff.
if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/red_alert_movie.bik")
    add_test(NAME audio_internal_multitrack COMMAND audio_correctness --internal
        "${CMAKE_SOURCE_DIR}/tests/fixtures/red_alert_movie.bik" 35D6A97D D7B6B8A2)
    add_test(NAME audio_api_multitrack COMMAND audio_correctness --api
        "${CMAKE_SOURCE_DIR}/tests/fixtures/red_alert_movie.bik" 1E8FF047 A0D396A2)
    add_test(NAME seek_multitrack
        COMMAND $<TARGET_FILE:seek_correctness>
            "${CMAKE_SOURCE_DIR}/tests/fixtures/red_alert_movie.bik" 2C569A5B)
endif()

set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_deblock_avx2.c
    PROPERTIES COMPILE_OPTIONS "$<$<C_COMPILER_ID:Clang>:-mavx2>;$<$<C_COMPILER_ID:MSVC>:/arch:AVX2>"
)

# =============================================================================
# Target 9: full-DLL SIMD parity — loads the built DLL once per simd= tier in
# a fresh temp folder with its own binkw32.ini, then compares frame hashes.
# =============================================================================
add_executable(openbinkw32_simdtest test_simd_parity.cpp)
target_include_directories(openbinkw32_simdtest PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_simdtest PRIVATE
    _CRT_SECURE_NO_WARNINGS
    "BINK_TEST_FIXTURE_DIR=\"${CMAKE_SOURCE_DIR}/tests/fixtures\""
    "BINK_TEST_THIRD_PARTY_DIR=\"${CMAKE_SOURCE_DIR}/third-party\""
)
target_compile_options(openbinkw32_simdtest PRIVATE /W3 /WX-)
target_link_libraries(openbinkw32_simdtest PRIVATE GTest::gtest_main kernel32)
add_dependencies(openbinkw32_simdtest openbinkw32)
bink_release_symbols(openbinkw32_simdtest)
bink_copy_asan_runtime(openbinkw32_simdtest)
add_test(NAME openbinkw32_simdtest COMMAND openbinkw32_simdtest)
add_custom_command(TARGET openbinkw32_simdtest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_simdtest>/binkw32.dll
    COMMAND ${CMAKE_COMMAND}
        "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
        "-DDST=$<TARGET_FILE_DIR:openbinkw32_simdtest>/binkw32.pdb"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
    COMMENT "Copying binkw32.dll (+pdb) to SIMD parity test directory"
)

# =============================================================================
# bench_decode copy-failure check — fake DLL whose BinkCopyToBuffer returns 1
#
# BinkCopyToBuffer returns non-zero when a frame is skipped and no blit
# happens. bench_decode must print an error and exit non-zero in that case, so
# the perf matrix step cannot accept a skipped frame as a valid result.
# =============================================================================
add_library(bench_decode_fail_dll SHARED bench_decode_fail_dll.c bench_decode_fail_dll.def)
set_target_properties(bench_decode_fail_dll PROPERTIES OUTPUT_NAME bench_decode_fail)
target_compile_options(bench_decode_fail_dll PRIVATE /W3 /WX-)
if(EXISTS "${CMAKE_SOURCE_DIR}/tests/fixtures/bik_alpha_real.bik")
    add_test(NAME bench_decode_copy_failure
        COMMAND ${CMAKE_COMMAND}
            "-DEXE=$<TARGET_FILE:bench_decode>"
            "-DDLL=$<TARGET_FILE:bench_decode_fail_dll>"
            "-DFILE=${CMAKE_SOURCE_DIR}/tests/fixtures/bik_alpha_real.bik"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_bench_decode_fail.cmake")
endif()

# ============================================================================
# Ordinal-import smoke test (MSVC lib.exe path) — links against an import
# library built with NONAME (ordinal) entries generated from src/exports.def.
# The def is generated at configure time (strip leading underscore, add NONAME)
# so it cannot drift from src/exports.def.
# ============================================================================
if(EXISTS "${CMAKE_SOURCE_DIR}/src/exports.def")
    set(ORDINAL_DEF "${CMAKE_CURRENT_BINARY_DIR}/ordinal_import.def")
    file(READ "${CMAKE_SOURCE_DIR}/src/exports.def" _ord_def)
    string(APPEND _ord_def "\n")
    string(REGEX REPLACE "    _([A-Za-z])" "    \\1" _ord_def "${_ord_def}")
    string(REGEX REPLACE "@([0-9]+)\r?\n" "@\\1 NONAME\n" _ord_def "${_ord_def}")
    file(WRITE "${ORDINAL_DEF}" "${_ord_def}")

    set(ORDINAL_LIB "${CMAKE_CURRENT_BINARY_DIR}/ordinal_import.lib")
    add_custom_target(ordinal_import_lib
        COMMAND ${CMAKE_AR} /DEF:${ORDINAL_DEF} /OUT:${ORDINAL_LIB} /MACHINE:X86
        BYPRODUCTS "${ORDINAL_LIB}"
        DEPENDS "${CMAKE_SOURCE_DIR}/src/exports.def"
        COMMENT "Building ordinal (NONAME) import library"
        VERBATIM
    )

    add_executable(ordinal_import_test ordinal_import_main.c)
    target_include_directories(ordinal_import_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(ordinal_import_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(ordinal_import_test PRIVATE "${ORDINAL_LIB}" kernel32 user32)
    add_dependencies(ordinal_import_test ordinal_import_lib openbinkw32)
    bink_copy_asan_runtime(ordinal_import_test)

    add_test(NAME ordinal_import_test COMMAND ordinal_import_test)

    add_custom_command(TARGET ordinal_import_test POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:openbinkw32>
            $<TARGET_FILE_DIR:ordinal_import_test>/binkw32.dll
        COMMAND ${CMAKE_COMMAND}
            "-DSRC=$<TARGET_PDB_FILE:openbinkw32>"
            "-DDST=$<TARGET_FILE_DIR:ordinal_import_test>/binkw32.pdb"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/copy_if_exists.cmake
        COMMENT "Copying binkw32.dll (+pdb) to ordinal-import test directory"
    )
endif()
