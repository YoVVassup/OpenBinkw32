#!/usr/bin/env bash
# Compare decode throughput: openbinkw32 vs the orig 1.0q DLL vs FFmpeg.
#
# Usage: tools/bench/run_bench.sh [--runs N] [bench_exe] [file.bik] [frames] [surface]
# Env:   BINK_ORIG_DLL  path to binkw32_1.0q.dll
set -euo pipefail

RUNS=3
if [ "${1:-}" = "--runs" ]; then
    if [ $# -lt 2 ]; then echo "--runs needs a value" >&2; exit 2; fi
    RUNS=$2
    shift 2
elif [ "${1:-}" != "" ] && [ "${1#-}" != "$1" ]; then
    echo "unknown option: $1" >&2
    exit 2
fi
if ! [[ "$RUNS" =~ ^[1-9][0-9]*$ ]] || [ $((RUNS % 2)) -eq 0 ]; then
    echo "--runs must be a positive odd number" >&2
    exit 2
fi

BENCH=${1:-build/Release/bench_decode.exe}
BIK=${2:-tests/fixtures/bik_gray_flag.bik}
FRAMES=${3:-300}
SURFACE=${4:-10}
ORIG=${BINK_ORIG_DLL:-E:/Git/Proxy_Bink32w/Real/binkw32_1.0q.dll}
OURS=${BINK_DLL:-build/bin/Release/binkw32.dll}
[ -f "$OURS" ] || OURS=$(dirname "$BENCH")/binkw32.dll

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# Print the RESULT line with the median fps.
median() {
    local mid=$(( (RUNS + 1) / 2 ))
    awk '{ match($0, /fps=[0-9.]+/); print substr($0, RSTART + 4, RLENGTH - 4) "\t" $0 }' "$1" |
        sort -t$'\t' -k1,1n | sed -n "${mid}p" | cut -f2-
}

run_bench() {
    local label=$1 dll=$2 tag=$3 i out=$TMP/$3.txt
    : > "$out"
    echo
    echo "== $label (median of $RUNS) =="
    for ((i = 0; i < RUNS; i++)); do
        "$BENCH" "$dll" "$BIK" "$FRAMES" "$SURFACE" | grep '^RESULT ' >> "$out"
    done
    median "$out"
}

run_bench "openbinkw32" "$OURS" ours

if [ -f "$ORIG" ]; then
    run_bench "original 1.0q" "$ORIG" orig
else
    echo
    echo "original DLL not found: $ORIG (set BINK_ORIG_DLL)"
fi

if command -v ffmpeg >/dev/null 2>&1; then
    echo
    echo "== ffmpeg (median of $RUNS) =="
    SIZE=$(stat -c %s "$BIK")
    : > "$TMP/ff.txt"
    for ((i = 0; i < RUNS; i++)); do
        OUT=$(ffmpeg -hide_banner -nostdin -benchmark -i "$BIK" \
            -frames:v "$FRAMES" -f null - 2>&1 || true)
        OUT=$(printf '%s\n' "$OUT" | tr '\r' '\n')
        FRAMES_DONE=$(printf '%s\n' "$OUT" | sed -n 's/.*frame= *\([0-9][0-9]*\).*/\1/p' | tail -1)
        RTIME=$(printf '%s\n' "$OUT" | sed -n 's/.*bench: .*rtime=\([0-9.]*\)s.*/\1/p' | tail -1)
        if [ -z "$FRAMES_DONE" ] || [ -z "$RTIME" ] || [ "$FRAMES_DONE" -eq 0 ]; then
            echo "ffmpeg: no frames or no rtime" >&2
            exit 1
        fi
        awk -v f="$FRAMES_DONE" -v t="$RTIME" -v s="$SIZE" 'BEGIN {
            if (t <= 0) exit 1;
            printf("RESULT source=ffmpeg frames=%d wall_ms=%.1f fps=%.2f file_MBps=%.2f\n",
                   f, t * 1000.0, f / t, (s / 1048576.0) / t);
        }' >> "$TMP/ff.txt"
    done
    median "$TMP/ff.txt"
else
    echo
    echo "ffmpeg not found; skipped"
fi
