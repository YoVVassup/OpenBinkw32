# Run bench_decode against the fake DLL whose BinkCopyToBuffer returns 1.
# The benchmark must print the copy error and exit with a non-zero code.

if(NOT EXISTS "${DLL}")
    message(FATAL_ERROR "fake DLL not found: ${DLL}")
endif()
if(NOT EXISTS "${FILE}")
    message(FATAL_ERROR "fixture not found: ${FILE}")
endif()

execute_process(
    COMMAND "${EXE}" "${DLL}" "${FILE}" 5 10
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
)

if(result EQUAL 0)
    message(FATAL_ERROR "bench_decode exited 0 on a copy error:\n${out}${err}")
endif()
if(NOT out MATCHES "ERROR: BinkCopyToBuffer returned 1 at frame 0")
    message(FATAL_ERROR "missing copy error message:\n${out}${err}")
endif()
if(NOT out MATCHES "RESULT fps=")
    message(FATAL_ERROR "missing RESULT line after the error:\n${out}${err}")
endif()
message(STATUS "bench_decode copy failure check passed (exit ${result})")
