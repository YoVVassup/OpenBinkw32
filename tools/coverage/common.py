"""Shared cobertura parsing for union.py and classify.py."""

import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

REFERENCE = Path(__file__).resolve().with_name("reference.json")


def basename(filename):
    return (filename or "").replace("/", "\\").rsplit("\\", 1)[-1]


def add_xml_args(ap):
    ap.add_argument("xml", nargs="*", help="cobertura XMLs (cov_<leg>.xml)")
    ap.add_argument("--dir", help="take every *.xml in this directory")


def xml_paths(ap, args):
    """XML paths from the positional arguments plus `--dir`, or exit(2).

    Every path is checked in one place, so the readers only see files; each
    refusal names its own cause (missing --dir, --dir without XMLs, bad path).
    """
    paths = list(args.xml)
    if args.dir:
        d = Path(args.dir)
        if not d.is_dir():
            ap.error("--dir not found: %s" % d)
        found = sorted(str(p) for p in d.glob("*.xml"))
        if not found:
            ap.error("--dir has no *.xml: %s" % d)
        paths += found
    if not paths:
        ap.error("no XMLs given (pass files or --dir)")
    paths = list(dict.fromkeys(paths))
    for p in paths:
        if not Path(p).is_file():
            ap.error("XML not found: %s" % p)
    return paths


def load(paths):
    """{leg: {file: {line: hits}}}; hits max-merged, XMLs sharing a leg merged.

    An unparseable XML is reported in the returned `skipped` list instead of
    aborting the audit.
    """
    legs, skipped = {}, []
    for p in paths:
        stem = Path(p).stem
        name = stem[4:] if stem.startswith("cov_") else stem
        try:
            root = ET.parse(p).getroot()
        except ET.ParseError as exc:
            skipped.append("%s: %s" % (p, exc))
            continue
        table = legs.setdefault(name, {})  # two XMLs of one leg may both count
        for cls in root.iter("class"):
            lines = table.setdefault(basename(cls.get("filename")), {})
            for ln in cls.iter("line"):
                n, h = int(ln.get("number")), int(ln.get("hits"))
                lines[n] = max(lines.get(n, 0), h)
    return legs, skipped


def load_legs(ap, args):
    """{leg: table} for one run, after reporting what the batch cannot use.

    Both readers gate the batch here, so `reference: not checked` means the
    same thing in both: a leg whose XML has no source lines is dropped before
    the reference is consulted, and a batch left with no usable leg is refused
    as input, not read as a stale reference.
    """
    legs, skipped = load(xml_paths(ap, args))
    for msg in skipped:
        print("skipped %s" % msg)
    for name in [n for n, t in legs.items() if not t]:
        del legs[name]
        print("empty: %s (no source lines - missing PDB next to the DLL?)" % name)
    if not legs:
        print("no usable XMLs (all unreadable or empty)", file=sys.stderr)
        raise SystemExit(2)
    return legs


def merge(tables):
    """{file: {line: max hits}} over an iterable of per-leg tables."""
    out = {}
    for table in tables:
        for fname, lines in table.items():
            dst = out.setdefault(fname, {})
            for n, h in lines.items():
                dst[n] = max(dst.get(n, 0), h)
    return out


def counts(lines):
    """(covered, total) for one file's {line: hits}."""
    return sum(1 for h in lines.values() if h > 0), len(lines)


def reference():
    """The pinned audit figures; tools/coverage/README.md explains them."""
    return json.loads(REFERENCE.read_text(encoding="utf-8"))


def reference_view(legs):
    """(reference.json, raw all-legs union) for one run.

    Refuses a reference the line table no longer matches: an edit above an
    ambient line shifts it, and a pin that silently matches nothing would turn
    the check into a bare MISMATCH (or, worse, pin nothing at all). A batch that
    does not cover the file at all is not a source move - load_legs() already
    refuses an empty batch, and a missing file shows up in the totals.
    """
    ref = reference()
    union = merge(legs.values())
    for fname, linenos in ref["ambient"].items():
        table = union.get(fname)
        if table is None:
            continue
        gone = [n for n in linenos if n not in table]
        if gone:
            print("reference is stale: %s:%s not in the line table "
                  "(source moved? update reference.json)"
                  % (fname, ", ".join(map(str, gone))), file=sys.stderr)
            raise SystemExit(2)
    return ref, union


def canonical(table, ambient):
    """{file: {line: hits}} with the declared ambient lines forced to 0 hits.

    An ambient line is one whose coverage follows the desktop, not the code. The
    totals keep every line in the denominator - so raw and pinned deltas stay
    additive - and count the ambient ones as uncovered, which is what makes the
    pinned figure reproduce on any machine.
    """
    out = {fname: dict(lines) for fname, lines in table.items()}
    for fname, linenos in ambient.items():
        for n in linenos:
            if n in out.get(fname, {}):
                out[fname][n] = 0
    return out


def without(table, ambient):
    """{file: {line: hits}} minus the declared ambient lines.

    classify.py counts those lines in their own bucket, so there they are
    neither covered nor a zero line.
    """
    return {fname: {n: h for n, h in lines.items() if n not in ambient.get(fname, ())}
            for fname, lines in table.items()}


def ambient_count(ambient):
    """How many lines `reference.json` declares ambient."""
    return sum(len(linenos) for linenos in ambient.values())


def ambient_note(table, ambient):
    """One line per file naming the ambient lines this table covers."""
    notes = []
    for fname, linenos in ambient.items():
        hit = [str(n) for n in linenos if table.get(fname, {}).get(n, 0) > 0]
        if hit:
            notes.append("  counted as uncovered: %s:%s (ambient; the desktop "
                         "decides)" % (fname, ",".join(hit)))
    return notes


def parse_skipped_tests(text):
    """Test names gtest printed as `[  SKIPPED ] name (N ms)` in `text`.

    The trailing summary (`[  SKIPPED ] N tests, listed below:` and the
    indented names under it) has no timing, so it is not matched.
    """
    out = []
    for line in (text or "").splitlines():
        m = re.match(r"^\[  SKIPPED \] (\S+) \(\d+ ms\)$", line.strip())
        if m:
            out.append(m.group(1))
    return out


def load_capabilities(out_dir):
    """{leg: [tests gtest skipped]} saved beside the XMLs, or None.

    A skipped test is a capability the machine lacks (no DirectDraw device, no
    YV12 overlay), and the lines behind it are dark for that reason, not
    because the code regressed. Comparing that set with the pin's lets a run
    say `not checked` instead of reporting a coverage drop.
    """
    if not out_dir:
        return None
    p = Path(out_dir) / "capabilities.json"
    if not p.is_file():
        return None
    try:
        data = json.loads(p.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    caps = ({k: v for k, v in data.items() if isinstance(v, list)}
            if isinstance(data, dict) else {})
    return caps or None


def capabilities_dir(args):
    """Directory holding the XMLs (and capabilities.json) for `args`."""
    d = getattr(args, "dir", None)
    if d:
        return d
    paths = getattr(args, "xml", None) or []
    if paths:
        return str(Path(paths[0]).resolve().parent)
    return None


def capabilities_summary(caps):
    """'N tests skipped (names)' for a capabilities dict, or None."""
    if not caps:
        return None
    total = sum(len(v) for v in caps.values())
    names = ", ".join(sorted({n.rsplit(".", 1)[-1] for v in caps.values() for n in v}))
    return "%d test%s skipped (%s)" % (total, "" if total == 1 else "s", names)


def capabilities_match(ref_caps, run_caps):
    """True/False when both are present, else None (unknown)."""
    if not ref_caps or not run_caps:
        return None
    return ref_caps == run_caps


def _pinned(ref, legs, caps=None):
    """'reference <date>: ' when every pinned leg is present; None after saying why not.

    The count is pinned legs present, not leg names in the batch: an extra XML
    (a leg the reference does not know) must not read as `13 of 13`.

    A run that skipped a different set of tests measures less than the pin did,
    so its totals are not comparable: the lines behind a skipped test are dark
    because the machine lacks the device, not because the code regressed. With
    no capabilities recorded on either side the comparison is unchanged.
    """
    missing = [n for n in ref["legs"] if n not in legs]
    if missing:
        more = ", ".join(missing[:3])
        if len(missing) > 3:
            more += " and %d more" % (len(missing) - 3)
        print("reference: not checked (%d of %d legs, missing %s)"
              % (len(ref["legs"]) - len(missing), len(ref["legs"]), more))
        return None
    if capabilities_match(ref.get("capabilities"), caps) is False:
        print("reference: not checked (capabilities differ)")
        print("  reference: %s" % capabilities_summary(ref["capabilities"]))
        print("  this batch: %s" % capabilities_summary(caps))
        return None
    return "reference %s: " % ref["sources"]


def union_verdict(ref, legs, covered, total, caps=None):
    """Print the reference check for one canonical union total; True when it matches.

    A run without every pinned leg is not a failure: it prints why it is not
    comparable and passes.
    """
    head = _pinned(ref, legs, caps)
    if head is None:
        return True
    want = ref["union"]
    got = (covered, total, 100.0 * covered / total)
    if (covered, total) == (want["covered"], want["lines"]):
        print(head + "%d/%d = %.2f%% - match" % got)
        return True
    print(head + "MISMATCH: %d/%d = %.2f%%, reference %d/%d (%+d lines)"
          % (got + (want["covered"], want["lines"], covered - want["covered"])))
    return False


def zeros_verdict(ref, legs, unattributed, unexecuted, ambient, caps=None):
    """Print the reference check for the zero split; True when it matches.

    Only the two pinned buckets are compared: `ambient` is derived from the same
    `reference.json` as the pin, so comparing it would be a tautology. It is
    printed, since it is the part of the split that depends on the batch.
    """
    head = _pinned(ref, legs, caps)
    if head is None:
        return True
    want = ref["zeros"]
    got = (unattributed, unexecuted)
    pinned = (want["unattributed"], want["unexecuted"])
    if got == pinned:
        print(head + "zeros %d unattributed + %d unexecuted + %d ambient - match"
              % (got + (ambient,)))
        return True
    print(head + "MISMATCH: zeros %d + %d + %d ambient, reference %d + %d + %d"
          % (got + (ambient,) + pinned + (ambient_count(ref["ambient"]),)))
    return False


def report(ok, union, ref):
    """Print the ambient lines this run discounted, then the process exit status."""
    for line in ambient_note(union, ref["ambient"]):
        print(line)
    return 0 if ok else 1
