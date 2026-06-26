# CMake generated Testfile for 
# Source directory: D:/Git/openbinkw32/tests
# Build directory: D:/Git/openbinkw32/build/tests
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
if(CTEST_CONFIGURATION_TYPE MATCHES "^([Dd][Ee][Bb][Uu][Gg])$")
  add_test([=[openbinkw32_tests]=] "D:/Git/openbinkw32/build/tests/Debug/openbinkw32_tests.exe")
  set_tests_properties([=[openbinkw32_tests]=] PROPERTIES  _BACKTRACE_TRIPLES "D:/Git/openbinkw32/tests/CMakeLists.txt;24;add_test;D:/Git/openbinkw32/tests/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ee][Aa][Ss][Ee])$")
  add_test([=[openbinkw32_tests]=] "D:/Git/openbinkw32/build/tests/Release/openbinkw32_tests.exe")
  set_tests_properties([=[openbinkw32_tests]=] PROPERTIES  _BACKTRACE_TRIPLES "D:/Git/openbinkw32/tests/CMakeLists.txt;24;add_test;D:/Git/openbinkw32/tests/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Mm][Ii][Nn][Ss][Ii][Zz][Ee][Rr][Ee][Ll])$")
  add_test([=[openbinkw32_tests]=] "D:/Git/openbinkw32/build/tests/MinSizeRel/openbinkw32_tests.exe")
  set_tests_properties([=[openbinkw32_tests]=] PROPERTIES  _BACKTRACE_TRIPLES "D:/Git/openbinkw32/tests/CMakeLists.txt;24;add_test;D:/Git/openbinkw32/tests/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ww][Ii][Tt][Hh][Dd][Ee][Bb][Ii][Nn][Ff][Oo])$")
  add_test([=[openbinkw32_tests]=] "D:/Git/openbinkw32/build/tests/RelWithDebInfo/openbinkw32_tests.exe")
  set_tests_properties([=[openbinkw32_tests]=] PROPERTIES  _BACKTRACE_TRIPLES "D:/Git/openbinkw32/tests/CMakeLists.txt;24;add_test;D:/Git/openbinkw32/tests/CMakeLists.txt;0;")
else()
  add_test([=[openbinkw32_tests]=] NOT_AVAILABLE)
endif()
subdirs("../_deps/googletest-build")
