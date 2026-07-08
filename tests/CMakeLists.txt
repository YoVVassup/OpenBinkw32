cmake_minimum_required(VERSION 3.28)
project(openbinkw32_tests LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()

add_executable(openbinkw32_tests
    test_bink_container.cpp
    test_bink_blit.cpp
    test_exports.cpp
    test_bitstream.cpp
    test_huffman.cpp
    test_video_decoder.cpp
    test_bink_audio.cpp
    test_real_bik.cpp
    test_stubs.cpp
    ${CMAKE_SOURCE_DIR}/src/bink_container.c
    ${CMAKE_SOURCE_DIR}/src/bink_video.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_blit.c
    ${CMAKE_SOURCE_DIR}/src/bink_bitstream.c
    ${CMAKE_SOURCE_DIR}/src/bink_huffman.c
    ${CMAKE_SOURCE_DIR}/src/bink_video_decoder.c
    ${CMAKE_SOURCE_DIR}/src/bink_vlc.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/binkw32.c
)

target_include_directories(openbinkw32_tests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(openbinkw32_tests PRIVATE GTest::gtest_main openbinkw32 kernel32 user32)

add_test(NAME openbinkw32_tests COMMAND openbinkw32_tests)

# Standalone dump tool for real .bik comparison
add_executable(bink_dump
    test_real_bik_dump.c
    ${CMAKE_SOURCE_DIR}/src/bink_container.c
    ${CMAKE_SOURCE_DIR}/src/bink_video.c
    ${CMAKE_SOURCE_DIR}/src/bink_audio.c
    ${CMAKE_SOURCE_DIR}/src/bink_blit.c
    ${CMAKE_SOURCE_DIR}/src/bink_bitstream.c
    ${CMAKE_SOURCE_DIR}/src/bink_huffman.c
    ${CMAKE_SOURCE_DIR}/src/bink_video_decoder.c
    ${CMAKE_SOURCE_DIR}/src/bink_vlc.c
    ${CMAKE_SOURCE_DIR}/src/binkw32.c
)
target_include_directories(bink_dump PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(bink_dump PRIVATE openbinkw32 kernel32 user32)
