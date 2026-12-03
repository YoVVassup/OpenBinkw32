#!/usr/bin/env python3
"""Frame-level differential oracle: our binkw32.dll vs FFmpeg.

Runs frame_dump (our decoder) and ffmpeg, compares per-frame CRCs, reports
mismatches. Temporary files are removed on exit.

Usage:
  frame_oracle.py <our_dll> <file.bik> [frame_dump.exe]
      [--ffmpeg PATH] [--max-frames N] [--keep-temp]

Environment:
  FFMPEG   path to ffmpeg executable (overrides auto-detection)
  FRAME_DUMP path to frame_dump executable (overrides auto-detection)
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile
import zlib


def find_ffmpeg(cli_arg):
    if cli_arg:
        return cli_arg
    env = os.environ.get("FFMPEG")
    if env:
        return env
    # PATH
    for name in ("ffmpeg", "ffmpeg.exe"):
        p = shutil.which(name)
        if p:
            return p
    # common locations
    cands = [
        r"C:\Users\Temp\AppData\Roaming\OmniVoice\media_tools\ffbin-df95abcb0ce6\win32\ffmpeg.exe",
        r"C:\ffmpeg\bin\ffmpeg.exe",
    ]
    for c in cands:
        if os.path.isfile(c):
            return c
    # last resort: shallow search
    for root in ("C:\\", "D:\\", "E:\\", "F:\\"):
        for path in glob.glob(os.path.join(root, "**", "ffmpeg.exe"), recursive=True):
            return path
    raise SystemExit("ffmpeg not found; pass --ffmpeg or set FFMPEG")


def find_frame_dump(cli_arg):
    if cli_arg:
        return cli_arg
    env = os.environ.get("FRAME_DUMP")
    if env:
        return env
    # beside this script / cwd
    here = os.path.dirname(os.path.abspath(__file__))
    for p in (os.path.join(here, "frame_dump.exe"),
              os.path.join(os.getcwd(), "frame_dump.exe")):
        if os.path.isfile(p):
            return p
    # build dirs
    for pattern in ("build*/Release/frame_dump.exe", "build*/frame_dump.exe",
                    "/tmp/build*/Release/frame_dump.exe"):
        for p in glob.glob(pattern):
            return p
    raise SystemExit("frame_dump.exe not found; pass as argument, set FRAME_DUMP, or build it")


def frame_crc(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def main():
    ap = argparse.ArgumentParser(description="Frame-level differential oracle vs FFmpeg")
    ap.add_argument("dll", help="path to our binkw32.dll")
    ap.add_argument("bik", help="path to .bik file")
    ap.add_argument("fd_exe", nargs="?", help="path to frame_dump.exe")
    ap.add_argument("--ffmpeg", help="path to ffmpeg executable")
    ap.add_argument("--max-frames", type=int, default=0, help="limit number of frames")
    ap.add_argument("--keep-temp", action="store_true", help="keep temporary files")
    args = ap.parse_args()

    ffmpeg = find_ffmpeg(args.ffmpeg)
    fd_exe = find_frame_dump(args.fd_exe)

    tmpdir = tempfile.mkdtemp(prefix="frame_oracle_")
    ours_raw = os.path.join(tmpdir, "ours.raw")
    ff_raw = os.path.join(tmpdir, "ff.raw")

    try:
        # Run frame_dump
        r = subprocess.run([fd_exe, args.dll, args.bik, ours_raw],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print("frame_dump failed:", r.stderr.strip())
            sys.exit(1)
        parts = r.stdout.strip().split()
        if len(parts) < 3:
            print("unexpected frame_dump output:", r.stdout.strip())
            sys.exit(1)
        W, H, nframes = int(parts[0]), int(parts[1]), int(parts[2])
        print(f"video {W}x{H} frames={nframes}")

        # Run ffmpeg
        subprocess.run([ffmpeg, "-y", "-i", args.bik, "-f", "rawvideo",
                        "-pix_fmt", "yuv420p", ff_raw],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)

        cw, ch = W // 2, H // 2
        frame_bytes = W * H + 2 * cw * ch

        n_ours = os.path.getsize(ours_raw) // frame_bytes
        n_ff = os.path.getsize(ff_raw) // frame_bytes
        n = min(n_ours, n_ff, nframes)
        if args.max_frames > 0:
            n = min(n, args.max_frames)
        print(f"ours frames={n_ours} ffmpeg frames={n_ff}")

        mismatches = 0
        checked = 0
        with open(ours_raw, "rb") as fo, open(ff_raw, "rb") as ff:
            for i in range(n):
                o = fo.read(frame_bytes)
                f = ff.read(frame_bytes)
                if len(o) < frame_bytes or len(f) < frame_bytes:
                    print(f"truncated at frame {i}")
                    mismatches += 1
                    break
                # ours YV12: Y, V, U
                Y_o = o[0:W * H]
                V_o = o[W * H:W * H + cw * ch]
                U_o = o[W * H + cw * ch:W * H + 2 * cw * ch]
                # ffmpeg yuv420p: Y, U, V
                Y_f = f[0:W * H]
                U_f = f[W * H:W * H + cw * ch]
                V_f = f[W * H + cw * ch:W * H + 2 * cw * ch]
                crc_o = frame_crc(Y_o + U_o + V_o)
                crc_f = frame_crc(Y_f + U_f + V_f)
                checked += 1
                if crc_o != crc_f:
                    mismatches += 1
                    if mismatches <= 20:
                        print(f"frame {i}: ffmpeg={crc_f:08x} ours={crc_o:08x} MISMATCH")
                else:
                    if i < 3 or i == n - 1:
                        print(f"frame {i}: ok")

        if n_ours != n_ff or n_ours != nframes:
            print(f"WARNING: frame count mismatch ours={n_ours} ff={n_ff} header={nframes}")
            mismatches += 1

        print(f"\nchecked {checked} frames, {mismatches} mismatches")
        sys.exit(1 if mismatches else 0)
    finally:
        if not args.keep_temp:
            shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == "__main__":
    main()
