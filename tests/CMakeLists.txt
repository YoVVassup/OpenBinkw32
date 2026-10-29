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

# =============================================================================
# Target 1: Unit tests — compile source files directly, no DLL linkage
#
# These tests test internal implementation details by calling functions
# compiled directly into the test executable.
# =============================================================================

set(UNIT_TEST_SOURCES
    test_bink_container.cpp
    test_bink_blit.cpp
    test_bitstream.cpp
    test_huffman.cpp
    test_video_decoder.cpp
    test_rdft.cpp
    test_audio.cpp
    test_vlc.cpp
    test_config.cpp
    test_video.cpp
    test_util.cpp
    test_ffmpeg.cpp
    test_scale_switch.cpp
)

set(UNIT_TEST_IMPL_SOURCES
    ${CMAKE_SOURCE_DIR}/src/bink_container.c
    ${CMAKE_SOURCE_DIR}/src/bink_video.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
    ${CMAKE_SOURCE_DIR}/src/bink_blit.c
    ${CMAKE_SOURCE_DIR}/src/bink_bitstream.c
    ${CMAKE_SOURCE_DIR}/src/bink_huffman.c
    ${CMAKE_SOURCE_DIR}/src/bink_video_decoder.c
    ${CMAKE_SOURCE_DIR}/src/bink_vlc.c
    ${CMAKE_SOURCE_DIR}/src/bink_config.c
    ${CMAKE_SOURCE_DIR}/src/binkw32.c
    ${CMAKE_SOURCE_DIR}/src/bink_ffmpeg.c
)

add_executable(openbinkw32_tests
    ${UNIT_TEST_SOURCES}
    ${UNIT_TEST_IMPL_SOURCES}
)

target_include_directories(openbinkw32_tests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_tests PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
    # Container/media fixtures used by the FFmpeg backend tests (both the
    # decodable ones and the deliberately-unopenable ones). Baked in at
    # configure time so tests don't hardcode a drive letter.
    "BINK_TEST_FIXTURE_DIR=\"${CMAKE_SOURCE_DIR}/tests/fixtures\""
)
target_compile_options(openbinkw32_tests PRIVATE /W3 /WX-)
# Match the DLL: audio sources keep orig's x87 float semantics (see top-level
# CMakeLists) so unit tests and the shipped DLL agree bit-for-bit.
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/src/bink_rdft.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    PROPERTIES COMPILE_OPTIONS "/arch:IA32"
)
target_link_libraries(openbinkw32_tests PRIVATE GTest::gtest_main kernel32 user32 winmm)

# bink_ffmpeg.c compiles to an empty TU without USE_FFMPEG (it is fully
# #ifdef'd), so mirror the DLL's FFmpeg wiring whenever it is enabled.
if(USE_FFMPEG AND FFMPEG_DIR)
    target_include_directories(openbinkw32_tests PRIVATE ${FFMPEG_DIR}/include)
    target_compile_definitions(openbinkw32_tests PRIVATE USE_FFMPEG)
    target_link_directories(openbinkw32_tests PRIVATE ${FFMPEG_DIR}/lib)
    target_link_libraries(openbinkw32_tests PRIVATE
        avformat avcodec avutil swscale swresample avfilter
    )
endif()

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
# winmm: test_audio_output.cpp observes the device through waveOutGetVolume /
# waveOutGetPosition / waveOutGetNumDevs.
target_link_libraries(openbinkw32_apitests PRIVATE GTest::gtest_main openbinkw32 kernel32 user32 winmm)

add_test(NAME openbinkw32_apitests COMMAND openbinkw32_apitests)

# Copy DLL to API test directory so LoadLibraryA("binkw32.dll") works.
# The PDB travels with it: OpenCppCoverage (and any debugger) can only map
# DLL lines back to sources when binkw32.pdb sits next to binkw32.dll.
add_custom_command(TARGET openbinkw32_apitests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_apitests>/binkw32.dll
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_PDB_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_apitests>/binkw32.pdb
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

add_test(NAME openbinkw32_realtests COMMAND openbinkw32_realtests)

# Same DLL+PDB placement as the API tests, for the same coverage reason.
add_custom_command(TARGET openbinkw32_realtests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_realtests>/binkw32.dll
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_PDB_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_realtests>/binkw32.pdb
    COMMENT "Copying binkw32.dll (+pdb) to real-device test directory"
)
