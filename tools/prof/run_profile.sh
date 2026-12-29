#!/usr/bin/env bash
# CPU-sample profile of bench_decode with Windows Performance Recorder.
#
# Usage:
#   tools/prof/run_profile.sh <file.bik> <frames> <surface> [runs] [prefix]
#
# Env:
#   BINK_DLL     path to binkw32.dll  (default build-ci/bin/Release/binkw32.dll)
#   BENCH_DECODE path to bench_decode (default build-ci/Release/bench_decode.exe)
#   PROF_TMP     scratch folder for the ETL trace, xperf text and symcache
#                (default /c/Temp)
#   PYTHON       python interpreter  (default python)
#
# All temporary files stay under PROF_TMP:
#   <PROF_TMP>/<prefix>.etl
#   <PROF_TMP>/<prefix>.txt
#   <PROF_TMP>/symcache/
#
# VTune is not needed; WPR/xperf is the Windows CPU sampling profiler used in
# docs/benchmarks.md. If ETW drops events (xperf reports lost events and exits
# 112), the script prints an explicit error and exits non-zero.
set -euo pipefail

if [ $# -lt 3 ]; then
    echo "usage: $0 <file.bik> <frames> <surface> [runs] [prefix]" >&2
    exit 2
fi

BIK=$1
FRAMES=$2
SURFACE=$3
RUNS=${4:-3}
PREFIX=${5:-prof}

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DLL=${BINK_DLL:-$ROOT/build-ci/bin/Release/binkw32.dll}
BENCH=${BENCH_DECODE:-$ROOT/build-ci/Release/bench_decode.exe}
TMP=${PROF_TMP:-/c/Temp}
PY=${PYTHON:-python}

mkdir -p "$TMP"
# wpr/xperf are Windows executables, so hand them Windows-style paths.
TMP_WIN=$(cd "$TMP" && pwd -W)
ETL_WIN="$TMP_WIN/${PREFIX}.etl"
SYMCACHE_DIR="$TMP/symcache"
SYMCACHE_WIN="$TMP_WIN/symcache"
mkdir -p "$SYMCACHE_DIR"

WPR_RUNNING=0
cleanup() {
    if [ "$WPR_RUNNING" -eq 1 ]; then
        wpr -stop "$ETL_WIN" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

wpr -start CPU -filemode >/dev/null
WPR_RUNNING=1
for i in $(seq 1 "$RUNS"); do
    OUT=$("$BENCH" "$DLL" "$BIK" "$FRAMES" "$SURFACE" --nothreadedio)
    printf '%s\n' "$OUT" | grep '^RESULT' || true
done
wpr -stop "$ETL_WIN" >/dev/null
WPR_RUNNING=0

DLL_DIR_WIN=$(cd "$(dirname "$DLL")" && pwd -W)
XPERF_OUT=$(mktemp)
set +e
_NT_SYMBOL_PATH="$DLL_DIR_WIN" \
_NT_SYMCACHE_PATH="$SYMCACHE_WIN" \
    xperf -i "$ETL_WIN" -symbols -a profile -detail > "$XPERF_OUT" 2>&1
XPERF_RC=$?
set -e

if [ "$XPERF_RC" -eq 112 ] || grep -qi "events were lost" "$XPERF_OUT"; then
    cat "$XPERF_OUT" >&2
    rm -f "$XPERF_OUT"
    echo "ERROR: xperf lost ETW events in ${ETL_WIN} (exit ${XPERF_RC}); the profile is unreliable." >&2
    echo "       Retry with fewer runs or larger WPR buffers, or use a quieter machine." >&2
    exit 1
fi
if [ "$XPERF_RC" -ne 0 ]; then
    cat "$XPERF_OUT" >&2
    rm -f "$XPERF_OUT"
    echo "ERROR: xperf failed (exit ${XPERF_RC}) for ${ETL_WIN}" >&2
    exit 1
fi

mv "$XPERF_OUT" "$TMP/${PREFIX}.txt"

"$PY" "$ROOT/tools/prof/summarize_xperf.py" "$TMP/${PREFIX}.txt" \
    --process bench_decode.exe
