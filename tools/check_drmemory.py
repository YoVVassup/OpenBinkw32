#!/usr/bin/env python3
"""Run a target under Dr. Memory and fail on any leak or error.

Usage:
  python tools/check_drmemory.py --drmemory <drmemory.exe> --logdir <dir> \
      -- <target.exe> [args...]

The target exit code, the Dr. Memory exit code, the error summary and the
leak/possible-leak counters must all be clean. Still-reachable allocations
(process-lifetime CRT/DLL state) are allowed. See docs/leak-check.md.
"""

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

LEAK_RE = re.compile(
    r"([\d,]+)\s+unique,\s+([\d,]+)\s+total,\s+([\d,]+)\s+byte\(s\) of leak\(s\)"
)
POSSIBLE_LEAK_RE = re.compile(
    r"([\d,]+)\s+unique,\s+([\d,]+)\s+total,\s+([\d,]+)\s+byte\(s\) of possible leak\(s\)"
)


def read_counts(text, pattern, label):
    matches = pattern.findall(text)
    if not matches:
        raise RuntimeError(
            "Dr. Memory results do not contain the '%s' summary" % label
        )
    unique = sum(int(m[0].replace(",", "")) for m in matches)
    total = sum(int(m[1].replace(",", "")) for m in matches)
    size = sum(int(m[2].replace(",", "")) for m in matches)
    return unique, total, size


def main():
    parser = argparse.ArgumentParser(
        description="Run a target under Dr. Memory and fail on leaks."
    )
    parser.add_argument("--drmemory", required=True, help="path to drmemory.exe")
    parser.add_argument("--logdir", required=True, help="Dr. Memory output directory")
    parser.add_argument("target", nargs=argparse.REMAINDER)
    args = parser.parse_args()

    target = args.target
    if target and target[0] == "--":
        target = target[1:]
    if not target:
        parser.error("missing target command after --")

    drmemory = Path(args.drmemory).resolve()
    if not drmemory.is_file():
        print("error: Dr. Memory not found: %s" % drmemory, file=sys.stderr)
        return 2

    logdir = Path(args.logdir).resolve()
    if logdir.exists():
        shutil.rmtree(logdir)
    logdir.mkdir(parents=True, exist_ok=True)

    cmd = [
        str(drmemory),
        "-batch",
        "-leaks_only",
        "-exit_code_if_errors",
        "1",
        "-logdir",
        str(logdir),
        "--",
    ] + target
    print("running: %s" % " ".join(cmd), flush=True)
    proc = subprocess.run(cmd)

    results = sorted(logdir.rglob("results.txt"))
    if not results:
        print("error: no Dr. Memory results.txt under %s" % logdir, file=sys.stderr)
        return 1

    texts = [path.read_text(errors="replace") for path in results]
    combined = "\n".join(texts)
    failed = False

    if proc.returncode != 0:
        print(
            "error: Dr. Memory/target exited with code %d" % proc.returncode,
            file=sys.stderr,
        )
        failed = True

    if re.search(r"(?m)^(?:\s*~~Dr\.M~~\s*)?ERRORS FOUND:\s*$", combined):
        print("error: Dr. Memory reported errors", file=sys.stderr)
        failed = True

    for label, pattern in (
        ("leak(s)", LEAK_RE),
        ("possible leak(s)", POSSIBLE_LEAK_RE),
    ):
        try:
            unique, total, size = read_counts(combined, pattern, label)
        except RuntimeError as exc:
            print("error: %s" % exc, file=sys.stderr)
            failed = True
            continue
        print(
            "Dr. Memory: %d unique, %d total, %d byte(s) of %s"
            % (unique, total, size, label)
        )
        if unique or total or size:
            failed = True

    if failed:
        for path, text in zip(results, texts):
            print("--- %s ---" % path, file=sys.stderr)
            print(text, file=sys.stderr)
        print("error: Dr. Memory leak check failed (logs: %s)" % logdir, file=sys.stderr)
        return 1

    print("ok: Dr. Memory found no leaks or possible leaks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
