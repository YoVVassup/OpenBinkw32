#!/usr/bin/env python3
"""Run the OpenCppCoverage legs behind the src/ coverage audit.

One XML per leg: unit/api/player x {plain, BINK_LOG=1, BINK_QDBG=1}, the player
again under a binkw32.ini `simd=off` cap, plus real, nolat and csrace. The
fresh DLL+PDB are copied next to every harness first
(--no-sync-symbols to skip): without a PDB beside the loaded module
OpenCppCoverage writes an empty 248-byte XML. Each leg's output is kept as
log_<leg>.txt, and the tests gtest skipped go to capabilities.json: the readers
compare that set with the one reference.json was pinned with, so a machine
without the device reports `not checked`, not a coverage drop. A leg that
failed, or that skipped a different set of tests than the pin, is run once
more (`--retries`), so a single flaky skip does not turn the batch into
`not checked`. See README.md.

Exit code 0 = every requested leg ran and produced a non-empty XML.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

import common

DEFAULT_OCC = r"C:\Program Files\OpenCppCoverage\OpenCppCoverage.exe"

# name: (exe relative to the build dir, env var to set, extra arguments)
LEGS = {
    "unit": ("tests/{cfg}/openbinkw32_tests.exe", None, []),
    "unit_log": ("tests/{cfg}/openbinkw32_tests.exe", "BINK_LOG", []),
    "unit_qdbg": ("tests/{cfg}/openbinkw32_tests.exe", "BINK_QDBG", []),
    "api": ("tests/{cfg}/openbinkw32_apitests.exe", None, []),
    "api_log": ("tests/{cfg}/openbinkw32_apitests.exe", "BINK_LOG", []),
    "api_qdbg": ("tests/{cfg}/openbinkw32_apitests.exe", "BINK_QDBG", []),
    "player": ("{cfg}/test_bink_player.exe", None, ["{bik}", "{frames}"]),
    "player_log": ("{cfg}/test_bink_player.exe", "BINK_LOG", ["{bik}", "{frames}"]),
    "player_qdbg": ("{cfg}/test_bink_player.exe", "BINK_QDBG", ["{bik}", "{frames}"]),
    "player_scalar": ("{cfg}/test_bink_player.exe", None, ["{bik}", "{frames}"]),
    "real": ("tests/{cfg}/openbinkw32_realtests.exe", None, []),
    "nolat": ("tests/nolat/openbinkw32_nolat.exe", None, []),
    "csrace": ("tests/{cfg}/openbinkw32_csrace.exe", None, []),
    # Miles output through the fake MSS32.DLL: the only leg that closes a
    # handle with audio still in the pending ring, so it is what runs
    # miles_pending_drain (binkw32.c:204).
    "miles": ("tests/{cfg}/openbinkw32_miles.exe", None, []),
}

# Legs that also need a binkw32.ini beside the loaded DLL. `simd=off` caps
# bink_simd_allows(), so the scalar C body behind each SSE2/AVX2 dispatch runs
# as well; the SIMD bodies stay covered by the other legs and the union counts
# either. The unit legs cannot use this: they compile src/*.c into the exe and
# never reach DllMain, which is the only place the ini is read.
LEG_INI = {"player_scalar": "simd=off"}


def sync_symbols(build, cfg):
    """Copy the built DLL+PDB next to every harness that loads it."""
    src_dir = build / "bin" / cfg
    dll = src_dir / "binkw32.dll"
    pdb = src_dir / "binkw32.pdb"
    if not dll.is_file():
        sys.exit("missing %s - build first: cmake --build %s --config %s" % (dll, build, cfg))
    if not pdb.is_file():
        print("warning: %s missing; api/player legs will emit empty XMLs" % pdb)
    for dest in (build / cfg, build / "tests" / cfg, build / "tests" / "nolat"):
        if not dest.is_dir():
            continue
        for f in (dll, pdb):
            if f.is_file():
                shutil.copy2(f, dest / f.name)
        print("symbols -> %s" % dest)


def write_leg_ini(exe, text):
    """Generate a temporary binkw32.ini beside the DLL; return its undo."""
    path = exe.parent / "binkw32.ini"
    saved = path.read_bytes() if path.is_file() else None
    path.write_text("[openbinkw32]\n%s\n" % text, encoding="ascii")

    def restore():
        if saved is None:
            path.unlink()
        else:
            path.write_bytes(saved)
    return restore


def run_leg(name, exe, extra, env, occ, src, root, out, fmt):
    """Run one leg under OpenCppCoverage and return what the audit checks."""
    xml = out / ("cov_%s.xml" % name)
    cmd = [str(occ), "--quiet", "--sources", str(src), "--optimized_build",
           "--export_type", "cobertura:%s" % xml, "--working_dir", str(root),
           "--", str(exe)] + [a.format(**fmt) for a in extra]
    restore = write_leg_ini(exe, LEG_INI[name]) if name in LEG_INI else None
    try:
        proc = subprocess.run(cmd, env=env, capture_output=True, text=True)
        log = (proc.stdout or "") + (proc.stderr or "")
        (out / ("log_%s.txt" % name)).write_text(log, encoding="utf-8")
    finally:
        if restore:
            restore()
    size = xml.stat().st_size if xml.is_file() else 0
    return {
        "name": name,
        "rc": proc.returncode,
        "size": size,
        "ok": proc.returncode == 0 and size > 1000,  # measured nothing = 248 bytes
        "log": log,
        "skipped": common.parse_skipped_tests(log),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[2]),
                    help="repository root")
    ap.add_argument("--build", default=None, help="build dir (default <root>/build)")
    ap.add_argument("--config", default="Release", help="build configuration to measure")
    ap.add_argument("--out", default=None, help="XML output dir (default <build>/coverage)")
    ap.add_argument("--occ", default=DEFAULT_OCC, help="OpenCppCoverage.exe path")
    ap.add_argument("--src", default=None, help="measured source dir (default <root>/src)")
    ap.add_argument("--bik", default=None, help="video for test_bink_player")
    ap.add_argument("--frames", default="5", help="frames for test_bink_player")
    ap.add_argument("--legs", default="all",
                    help="comma list or 'all': " + ",".join(LEGS))
    ap.add_argument("--no-sync-symbols", action="store_true", help="do not copy DLL+PDB first")
    ap.add_argument("--retries", type=int, default=1,
                    help="re-runs for a leg that failed or skipped a different set "
                         "than reference.json (default 1, 0 disables)")
    args = ap.parse_args()

    root = Path(args.root).resolve()
    build = Path(args.build).resolve() if args.build else root / "build"
    out = Path(args.out).resolve() if args.out else build / "coverage"
    src = Path(args.src).resolve() if args.src else root / "src"
    bik = Path(args.bik).resolve() if args.bik else root / "third-party" / "yuri_movie.bik"
    occ = Path(args.occ)

    if not occ.is_file():
        sys.exit("OpenCppCoverage not found: %s (pass --occ)" % occ)
    if not src.is_dir():
        sys.exit("measured source dir not found: %s" % src)
    if not bik.is_file():
        sys.exit("test video not found: %s (pass --bik)" % bik)

    wanted = list(LEGS) if args.legs.strip().lower() == "all" else [
        n.strip() for n in args.legs.split(",") if n.strip()]
    unknown = [n for n in wanted if n not in LEGS]
    if unknown:
        sys.exit("unknown leg(s): %s (known: %s)" % (", ".join(unknown), ", ".join(LEGS)))

    out.mkdir(parents=True, exist_ok=True)
    if len(wanted) < len(LEGS):
        print("partial set: union.py mixes these with any cov_*.xml already in %s" % out)
    if not args.no_sync_symbols:
        sync_symbols(build, args.config)

    fmt = {"cfg": args.config, "bik": str(bik), "frames": args.frames}
    ref_caps = common.reference().get("capabilities") or {}
    failed = []
    caps = {}
    for name in wanted:
        exe_rel, env_var, extra = LEGS[name]
        exe = build / exe_rel.format(**fmt)
        if not exe.is_file():
            print("%-12s SKIP (missing %s)" % (name, exe))
            failed.append(name)
            continue
        env = dict(os.environ)
        if env_var:
            env[env_var] = "1"
        want = sorted(ref_caps.get(name, []))
        attempt = 1
        res = run_leg(name, exe, extra, env, occ, src, root, out, fmt)
        while attempt <= args.retries:
            why = None
            if not res["ok"]:
                why = "failed (rc=%d, xml=%d)" % (res["rc"], res["size"])
            elif ref_caps and sorted(res["skipped"]) != want:
                why = "skipped %d test(s), the pin has %d" % (len(res["skipped"]), len(want))
            if why is None:
                break
            print("%-12s retry: %s" % (name, why))
            attempt += 1
            res = run_leg(name, exe, extra, env, occ, src, root, out, fmt)
        if res["skipped"]:
            caps[name] = res["skipped"]
        print("%-12s rc=%d xml=%d%s%s" % (
            name, res["rc"], res["size"],
            "  (attempt %d)" % attempt if attempt > 1 else "",
            "" if res["ok"] else "  <-- FAILED"))
        if not res["ok"]:
            failed.append(name)
            for line in res["log"].strip().splitlines()[-3:]:
                print("    " + line)

    (out / "capabilities.json").write_text(
        json.dumps(caps, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    summary = common.capabilities_summary(caps)
    if summary:
        print("capabilities: " + summary)

    print("\n%d/%d legs ok, XMLs in %s" % (len(wanted) - len(failed), len(wanted), out))
    if failed:
        print("failed: " + ", ".join(failed))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
