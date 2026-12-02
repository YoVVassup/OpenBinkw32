#!/usr/bin/env python3
"""Split the union's zero-hit lines into unattributed, unexecuted and ambient.

unattributed: the enclosing function has hits on other lines, so the code ran
              but OpenCppCoverage + /O2 did not attribute those lines
unexecuted:   the enclosing function has no hits at all; only a new test can
              close those lines
ambient:      the lines declared in `reference.json`; whether they are reached
              depends on the desktop, so they are counted in a bucket of their
              own - neither covered nor an attribution artefact

Function boundaries are a heuristic: a line belongs to the nearest preceding
<src>/<file> line that looks like a C definition (optional `static` or an
inlining macro, a scalar/project/Win32 return type, an optional calling
convention, then `name(`).  A line ending in `;` is a prototype, not a
definition, and never starts a function.
"""

import argparse
import re
import sys
from pathlib import Path

import common

# Leading qualifiers, in any order: a storage class, any inlining macro
# (inline, __forceinline, BINK_NOINLINE, BINK_RDFT_INLINE - matched
# case-insensitively, so a new BINK_*INLINE* spelling needs no edit here), or
# the __declspec spelling those macros expand to.
QUAL = r"(?:static|(?i:\w*inline\w*)|__declspec\s*\(\s*noinline\s*\))"
# Return type: a keyword, a project scalar/typedef (s32, HBINK, uint32_t,
# blit565_row_fn), a vector type, or a Win32 uppercase typedef (DWORD, HWND,
# LRESULT, ...).
TYPE = (r"(?:const\s+)?(?:void|int|float|double|char|unsigned\s+\w+|"
        r"signed\s+\w+|\w*BINK\w*|__m\d+\w*|[su](?:8|16|32|64)|\w+_t|"
        r"\w+_fn|[A-Z][A-Z0-9]+)")
# Calling convention: __stdcall/__cdecl/__fastcall, WINAPI/APIENTRY/BINKAPI.
CALL = r"(?:__\w+|\w*API\w*|CALLBACK)"
# `%s\b` keeps the return type from backtracking into a shorter prefix of the
# same word (BINK_LOG( must stay a call, not become a `BINK_LO G(` definition).
DEF_RE = re.compile(r"^\s*(?:%s\s+)*%s\b\s*\**\s*(?:%s\s+)?\**(\w+)\s*\("
                    % (QUAL, TYPE, CALL))


def definitions(text):
    """[(line number, function name)] for definition-looking lines."""
    defs = []
    for lineno, line in enumerate(text.splitlines(), 1):
        if line.rstrip().endswith(";"):
            continue  # prototype: the body below it keeps its own owner
        m = DEF_RE.match(line)
        if m:
            defs.append((lineno, m.group(1)))
    return defs


def classify(lines, defs):
    """{function: (covered, zeros)} for one file's line table."""
    per = {}
    for n, hits in sorted(lines.items()):
        fn = "<top>"
        for lineno, name in defs:
            if lineno > n:
                break
            fn = name
        covered, zeros = per.get(fn, (0, 0))
        per[fn] = (covered + (1 if hits else 0), zeros + (1 if hits == 0 else 0))
    return per


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    common.add_xml_args(ap)
    ap.add_argument("--src", default=str(Path(__file__).resolve().parents[2] / "src"),
                    help="source dir (default <root>/src)")
    ap.add_argument("--top", type=int, default=10,
                    help="unexecuted functions listed per file")
    args = ap.parse_args()

    src = Path(args.src)
    legs = common.load_legs(ap, args)

    caps = common.load_capabilities(common.capabilities_dir(args))
    summary = common.capabilities_summary(caps)
    if summary:
        print("capabilities: " + summary)

    ref, union = common.reference_view(legs)
    decidable = common.without(union, ref["ambient"])
    ambient = common.ambient_count(ref["ambient"])

    unattributed = unexecuted = 0
    for fname in sorted(union):
        try:
            text = (src / fname).read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            print("%-22s SKIP (%s)" % (fname, exc))
            continue
        defs = definitions(text)
        if not defs:
            print("%-22s SKIP (no function definitions found)" % fname)
            continue
        per = classify(decidable.get(fname, {}), defs)
        partial = sum(z for c, z in per.values() if c > 0)
        dead = sum(z for c, z in per.values() if c == 0)
        unattributed += partial
        unexecuted += dead
        print("%-22s zeros %4d: unattributed %4d, unexecuted %4d"
              % (fname, partial + dead, partial, dead))
        nohit = sorted(((z, fn) for fn, (c, z) in per.items() if c == 0 and z > 0),
                       reverse=True)
        for z, fn in nohit[:args.top]:
            print("    %-30s %4d zero lines, 0 hits" % (fn, z))
        if len(nohit) > args.top:
            print("    ... %d more unexecuted function(s)" % (len(nohit) - args.top))

    print("\ntotal zeros %d: unattributed %d (enclosing function ran), unexecuted %d, "
          "ambient %d (desktop decides)"
          % (unattributed + unexecuted + ambient, unattributed, unexecuted, ambient))
    ok = common.zeros_verdict(ref, legs, unattributed, unexecuted, ambient, caps=caps)
    return common.report(ok, union, ref)


if __name__ == "__main__":
    sys.exit(main())
