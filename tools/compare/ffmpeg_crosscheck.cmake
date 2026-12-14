# ============================================================================
# ffmpeg_crosscheck.cmake — second audio oracle: FFmpeg vs our decoder
#
# Runs `ffmpeg -f s16le` on one audio track of a .bik, then feeds that raw PCM
# to audio_crosscheck (tools/compare/audio_crosscheck.c) as --ref-pcm. FFmpeg
# decodes with its own port of the same bitstream, so a match is evidence that
# our audio path is right, not that our tool agrees with itself.
#
# FFmpeg's binkaudio runs in single precision, so the samples are close but not
# bit-identical: TOLERANCE (default 2) is the allowed |delta| per sample. Pin the
# ffmpeg build, or the measured value loses its meaning.
#
#   cmake -DFFMPEG=... -DTOOL=... -DBIK=... [-DTRACK=0] [-DCHANNELS=1]
#         [-DTOLERANCE=2] [-DOUTDIR=...] -P ffmpeg_crosscheck.cmake
# ============================================================================

foreach(_req FFMPEG TOOL BIK OUTDIR)
    if(NOT ${_req})
        message(FATAL_ERROR "ffmpeg_crosscheck: ${_req} is not set")
    endif()
endforeach()
if(NOT TRACK)
    set(TRACK 0)
endif()
if(NOT CHANNELS)
    set(CHANNELS 1)
endif()
if(NOT DEFINED TOLERANCE)
    set(TOLERANCE 2)
endif()

get_filename_component(_name "${BIK}" NAME_WE)
file(MAKE_DIRECTORY "${OUTDIR}")
set(_ref "${OUTDIR}/${_name}.t${TRACK}.ffmpeg.pcm")

execute_process(
    COMMAND "${FFMPEG}" -hide_banner -v error -nostdin -y
            -i "${BIK}" -map "0:a:${TRACK}"
            -f s16le -acodec pcm_s16le "${_ref}"
    RESULT_VARIABLE _ffrc)
if(NOT _ffrc EQUAL 0)
    message(FATAL_ERROR "ffmpeg could not decode ${BIK} track ${TRACK} (rc=${_ffrc})")
endif()

execute_process(
    COMMAND "${TOOL}" "${BIK}"
            --ref-pcm "${_ref}" --ref-channels "${CHANNELS}"
            --track "${TRACK}" --tolerance "${TOLERANCE}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err)
message("${_out}${_err}")
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR
        "${_name} track ${TRACK}: audio_crosscheck vs ffmpeg failed (rc=${_rc})")
endif()
