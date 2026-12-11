#!/usr/bin/env bash
# Compare decode throughput: openbinkw32 vs the orig 1.0q DLL vs FFmpeg.
#
# Usage: tools/bench/run_bench.sh [bench_exe] [file.bik] [frames] [surface]
# Env:   BINK_ORIG_DLL  path to binkw32_1.0q.dll
set -euo pipefail

BENCH=${1:-build/Release/bench_decode.exe}
BIK=${2:-tests/fixtures/bik_gray_flag.bik}
FRAMES=${3:-300}
SURFACE=${4:-10}
ORIG=${BINK_ORIG_DLL:-E:/Git/Proxy_Bink32w/Real/binkw32_1.0q.dll}
OURS=${BINK_DLL:-build/bin/Release/binkw32.dll}
[ -f "$OURS" ] || OURS=$(dirname "$BENCH")/binkw32.dll

echo "== openbinkw32 =="
"$BENCH" "$OURS" "$BIK" "$FRAMES" "$SURFACE"

if [ -f "$ORIG" ]; then
    echo
    echo "== original 1.0q =="
    "$BENCH" "$ORIG" "$BIK" "$FRAMES" "$SURFACE"
else
    echo
    echo "original DLL not found: $ORIG (set BINK_ORIG_DLL)"
fi

if command -v ffmpeg >/dev/null 2>&1; then
    echo
    echo "== ffmpeg =="
    OUT=$(ffmpeg -hide_banner -nostdin -benchmark -i "$BIK" \
        -frames:v "$FRAMES" -f null - 2>&1 || true)
    OUT=$(printf '%s\n' "$OUT" | tr '\r' '\n')
    FRAMES_DONE=$(printf '%s\n' "$OUT" | sed -n 's/.*frame= *\([0-9][0-9]*\).*/\1/p' | tail -1)
    RTIME=$(printf '%s\n' "$OUT" | sed -n 's/.*bench: .*rtime=\([0-9.]*\)s.*/\1/p' | tail -1)
    if [ -z "$FRAMES_DONE" ] || [ -z "$RTIME" ]; then
        echo "ffmpeg: could not parse frame count or rtime"
        exit 1
    fi
    if [ "$FRAMES_DONE" -eq 0 ]; then
        echo "ffmpeg: decoded 0 video frames"
        exit 1
    fi
    SIZE=$(stat -c %s "$BIK")
    awk -v f="$FRAMES_DONE" -v t="$RTIME" -v s="$SIZE" 'BEGIN {
        if (t > 0) printf("RESULT source=ffmpeg frames=%d wall_ms=%.1f fps=%.2f file_MBps=%.2f\n",
                          f, t * 1000.0, f / t, (s / 1048576.0) / t);
    }'
else
    echo
    echo "ffmpeg not found; skipped"
fi
