#!/usr/bin/env python3
"""Union the coverage-leg XMLs written by run_legs.py and print the totals.

A line counts as covered when at least one leg hit it; zeros are line-table
entries with 0 hits in every leg. Slices: `plain` (unit+api+player), `audit`
(unit/api/player x plain,log,qdbg) and all legs given; slice lines print raw
zero counts (`raw zeros`). The per-file table and the reference check use the
canonical view: the lines declared ambient in `reference.json` count as
uncovered (see README.md).
"""

import argparse
import sys

import common

PLAIN = ["unit", "api", "player"]
AUDIT = [n for base in PLAIN for n in (base, base + "_log", base + "_qdbg")]


def totals(table):
    """(covered, total) over {file: {line: hits}}."""
    covered = total = 0
    for lines in table.values():
        c, t = common.counts(lines)
        covered += c
        total += t
    return covered, total


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    common.add_xml_args(ap)
    ap.add_argument("--per-file", choices=["all", "none"], default="all",
                    help="print the per-file table of the union (default all)")
    args = ap.parse_args()

    legs = common.load_legs(ap, args)

    caps = common.load_capabilities(common.capabilities_dir(args))
    summary = common.capabilities_summary(caps)
    if summary:
        print("capabilities: " + summary)

    ref, union = common.reference_view(legs)
    canon = common.canonical(union, ref["ambient"])

    print("runs:")
    for name in sorted(legs):
        covered, total = totals(legs[name])
        print("  %-12s %5d/%5d  %5.1f%%  files=%d"
              % (name, covered, total, 100.0 * covered / total, len(legs[name])))

    slices = []
    if all(n in legs for n in PLAIN):
        slices.append(("plain (unit+api+player)",
                       common.merge(legs[n] for n in PLAIN), len(PLAIN)))
    if all(n in legs for n in AUDIT):
        slices.append(("audit (unit/api/player x plain,log,qdbg)",
                       common.merge(legs[n] for n in AUDIT), len(AUDIT)))
    slices.append(("all legs", union, len(legs)))
    for label, table, count in slices:
        covered, total = totals(table)
        print("\nunion %s: %d/%d = %.2f%%  (%d leg%s, %d raw zeros)"
              % (label, covered, total, 100.0 * covered / total, count,
                 "" if count == 1 else "s", total - covered))

    if args.per_file == "all":
        print("\nper file (union of all legs, ambient lines as zeros):")
        print("  %-22s %11s %7s %6s" % ("file", "covered", "%", "zeros"))
        for fname, lines in sorted(canon.items()):
            covered, total = common.counts(lines)
            print("  %-22s %5d/%5d %6.1f%% %6d"
                  % (fname, covered, total, 100.0 * covered / total, total - covered))

    print()
    ok = common.union_verdict(ref, legs, *totals(canon), caps=caps)
    return common.report(ok, union, ref)


if __name__ == "__main__":
    sys.exit(main())
