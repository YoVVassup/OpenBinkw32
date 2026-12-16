# =============================================================================
# multitrack_fixture.cmake - CTest check for the generated 2-track fixture.
#
# Runs make_multitrack_fixture.py on third-party/yuri_movie.bik, then decodes the
# generated file with audio_correctness --internal. Checks that both tracks open
# and decode with the expected per-track metadata (rate, channels, DCT flag),
# non-zero sample counts and different PCM CRCs.
#
# Usage: cmake -DPYTHON=... -DSCRIPT=... -DSOURCE=... -DOUTPUT=... -DTOOL=...
#              -P tests/multitrack_fixture.cmake
# =============================================================================

foreach(_var PYTHON SCRIPT SOURCE OUTPUT TOOL)
    if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
        message(FATAL_ERROR "missing -D${_var}=...")
    endif()
endforeach()

execute_process(
    COMMAND "${PYTHON}" "${SCRIPT}" "${SOURCE}" "${OUTPUT}"
    RESULT_VARIABLE gen_rc
    OUTPUT_VARIABLE gen_out
    ERROR_VARIABLE gen_err)
if(NOT gen_rc EQUAL 0)
    message(FATAL_ERROR "fixture generator failed (${gen_rc}):\n${gen_out}\n${gen_err}")
endif()
message(STATUS "${gen_out}")

execute_process(
    COMMAND "${TOOL}" --internal "${OUTPUT}"
    RESULT_VARIABLE dec_rc
    OUTPUT_VARIABLE dec_out
    ERROR_VARIABLE dec_err)
if(NOT dec_rc EQUAL 0)
    message(FATAL_ERROR "audio_correctness failed (${dec_rc}):\n${dec_out}\n${dec_err}")
endif()
message("${dec_out}")

string(REGEX MATCH "tracks=2 frames=1809" _hdr "${dec_out}")
if(NOT _hdr)
    message(FATAL_ERROR "expected 2 tracks and 1809 frames in:\n${dec_out}")
endif()

string(REGEX MATCH
    "internal track=0 rate=48000 ch=2 dct=0 samples=([1-9][0-9]*) bytes=([1-9][0-9]*) crc=([0-9A-Fa-f]+)"
    _t0 "${dec_out}")
if(NOT _t0)
    message(FATAL_ERROR "track 0 missing or wrong metadata/PCM in:\n${dec_out}")
endif()
set(_crc0 "${CMAKE_MATCH_3}")

string(REGEX MATCH
    "internal track=1 rate=44100 ch=1 dct=0 samples=([1-9][0-9]*) bytes=([1-9][0-9]*) crc=([0-9A-Fa-f]+)"
    _t1 "${dec_out}")
if(NOT _t1)
    message(FATAL_ERROR "track 1 missing or wrong metadata/PCM in:\n${dec_out}")
endif()
set(_crc1 "${CMAKE_MATCH_3}")

if("${_crc0}" STREQUAL "${_crc1}")
    message(FATAL_ERROR "track 0 and track 1 decoded to the same PCM CRC ${_crc0}")
endif()
