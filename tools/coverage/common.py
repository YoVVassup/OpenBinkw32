"""Shared cobertura parsing for union.py and classify.py."""

import xml.etree.ElementTree as ET
from pathlib import Path


def basename(filename):
    return (filename or "").replace("/", "\\").rsplit("\\", 1)[-1]


def add_xml_args(ap):
    ap.add_argument("xml", nargs="*", help="cobertura XMLs (cov_<leg>.xml)")
    ap.add_argument("--dir", help="take every *.xml in this directory")


def xml_paths(ap, args):
    paths = list(args.xml)
    if args.dir:
        paths += sorted(str(p) for p in Path(args.dir).glob("*.xml"))
    if not paths:
        ap.error("no XMLs given (pass files or --dir)")
    return list(dict.fromkeys(paths))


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
