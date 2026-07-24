cmake_minimum_required(VERSION 3.28)
project(openbinkw32 LANGUAGES C CXX)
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

add_library(openbinkw32 SHARED
    src/binkw32.c
    src/bink_container.c
    src/bink_video.c
    src/bink_audio.c
    src/bink_blit.c
    src/bink_bitstream.c
    src/bink_huffman.c
    src/bink_video_decoder.c
    src/bink_vlc.c
    src/bink_config.c
    src/exports.def
    src/version_info.rc
)

target_include_directories(openbinkw32 PRIVATE include)
target_compile_definitions(openbinkw32 PRIVATE
    _CRT_SECURE_NO_WARNINGS
    OPENBINKW32_EXPORTS
    BINK_STATIC_BUILD
)
target_compile_options(openbinkw32 PRIVATE /W3 /WX-)
target_link_libraries(openbinkw32 PRIVATE kernel32 user32 winmm)

set_target_properties(openbinkw32 PROPERTIES
    OUTPUT_NAME "binkw32"
    MODULE_PREFIX ""
    VERSION "1.0.0.0"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Tests
option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
    add_subdirectory(tests)
endif()

# Player tool
add_executable(test_bink_player tools/test_bink_player.cpp)
target_link_libraries(test_bink_player PRIVATE kernel32 user32)

# Quick DLL test
add_executable(test_dll_api tools/test_dll_api.cpp)
target_link_libraries(test_dll_api PRIVATE kernel32)
