cmake_minimum_required(VERSION 3.28)
project(openbinkw32_tests LANGUAGES C)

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
)

target_include_directories(openbinkw32_tests PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(openbinkw32_tests PRIVATE GTest::gtest_main ${CMAKE_SOURCE_DIR}/build/bin/openbinkw32.lib kernel32 user32)

include(GoogleTest)
gtest_discover_tests(openbinkw32_tests)
