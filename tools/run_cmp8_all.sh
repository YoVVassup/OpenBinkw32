#!/usr/bin/env bash
set -u
OUR="${1:-build/bin/Release/binkw32.dll}"
ORIG="${2:-E:/Git/Proxy_Bink32w/Real/binkw32_1.0q.dll}"
CMP="${3:-build/Release/cmp8.exe}"
status=0
while IFS= read -r -d '' f; do
    echo "===== $f"
    "$CMP" "$OUR" "$f" "$ORIG" 2>&1 | tail -1
done < <(find . -iname '*.bik' -print0)
exit $status
