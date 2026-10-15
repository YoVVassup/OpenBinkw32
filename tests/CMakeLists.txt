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
)

add_executable(openbinkw32_tests
    ${UNIT_TEST_SOURCES}
    ${UNIT_TEST_IMPL_SOURCES}
)

target_include_directories(openbinkw32_tests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(openbinkw32_tests PRIVATE
    _CRT_SECURE_NO_WARNINGS
    BINK_STATIC_BUILD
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
target_link_libraries(openbinkw32_apitests PRIVATE GTest::gtest_main openbinkw32 kernel32 user32)

add_test(NAME openbinkw32_apitests COMMAND openbinkw32_apitests)

# Copy DLL to API test directory so LoadLibraryA("binkw32.dll") works
add_custom_command(TARGET openbinkw32_apitests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:openbinkw32>
        $<TARGET_FILE_DIR:openbinkw32_apitests>/binkw32.dll
    COMMENT "Copying binkw32.dll to API test directory"
)
