#!/usr/bin/env bash
# Run cmp8 differential test across every .bik in a directory.
# Usage: run_corpus.sh <our dll> <dir> [orig dll]
set -u
OUR="${1:?usage: run_corpus.sh <our dll> <dir> [orig dll]}"
DIR="${2:?usage: run_corpus.sh <our dll> <dir> [orig dll]}"
ORIG="${3:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
CMP8="$HERE/../../build-ci/Release/cmp8.exe"
[ -x "$CMP8" ] || CMP8="$HERE/cmp8.exe"
PASS=0; FAIL=0; TOTAL=0
for f in "$DIR"/*.bik; do
  [ -e "$f" ] || continue
  TOTAL=$((TOTAL+1))
  echo "===== $f ====="
  if [ -n "$ORIG" ]; then
    "$CMP8" "$OUR" "$f" "$ORIG"
  else
    "$CMP8" "$OUR" "$f"
  fi
  rc=$?
  if [ $rc -eq 0 ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); fi
done
echo "===== CORPUS SUMMARY: $TOTAL files, $PASS pass, $FAIL fail ====="
exit $((FAIL > 0 ? 1 : 0))