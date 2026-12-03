#!/usr/bin/env python3
import os, sys, subprocess, glob, struct

def find_ffmpeg():
    cands = [
        r"C:\Users\Temp\AppData\Roaming\OmniVoice\media_tools\ffbin-df95abcb0ce6\win32\ffmpeg.exe",
        "ffmpeg",
    ]
    for c in cands:
        try:
            subprocess.run([c, "-version"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
            return c
        except Exception:
            continue
    # search
    for root in ["/c", "/d", "/e", "/f"]:
        for p in glob.glob(root + "/**/ffmpeg.exe", recursive=True):
            return p
    raise SystemExit("ffmpeg not found")

def find_frame_dump():
    # search build dirs
    for pattern in ["/tmp/build*/Release/frame_dump.exe", "build*/Release/frame_dump.exe", "build*/frame_dump.exe"]:
        for p in glob.glob(pattern):
            return p
    # cwd
    if os.path.exists("frame_dump.exe"):
        return "frame_dump.exe"
    raise SystemExit("frame_dump.exe not found; build it first")

import zlib
def frame_crc(data):
    return zlib.crc32(data) & 0xffffffff

def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("dll")
    ap.add_argument("bik")
    ap.add_argument("fd_exe", nargs="?")
    ap.add_argument("--max-frames", type=int, default=0)
    args = ap.parse_args()
    dll = args.dll
    bik = args.bik
    fd_exe = args.fd_exe if args.fd_exe else find_frame_dump()
    max_frames = args.max_frames
    ffmpeg = find_ffmpeg()

    ours_raw = "C:/Temp/ours.raw"
    ff_raw = "C:/Temp/ff.raw"

    # Run frame_dump
    r = subprocess.run([fd_exe, dll, bik, ours_raw], capture_output=True, text=True)
    if r.returncode != 0:
        print("frame_dump failed:", r.stderr); sys.exit(1)
    parts = r.stdout.strip().split()
    W, H, nframes = int(parts[0]), int(parts[1]), int(parts[2])
    print(f"video {W}x{H} frames={nframes}")

    # Run ffmpeg
    subprocess.run([ffmpeg, "-y", "-i", bik, "-f", "rawvideo", "-pix_fmt", "yuv420p", ff_raw],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)

    cw, ch = W//2, H//2
    frame_bytes = W*H + 2*cw*ch
    import os
    n_ours = os.path.getsize(ours_raw) // frame_bytes
    n_ff = os.path.getsize(ff_raw) // frame_bytes
    n = min(n_ours, n_ff, nframes)
    if max_frames > 0:
        n = min(n, max_frames)
    print(f"ours frames={n_ours} ffmpeg frames={n_ff}")

    mismatches = 0
    checked = 0
    fo = open(ours_raw, "rb")
    ff = open(ff_raw, "rb")
    for i in range(n):
        o = fo.read(frame_bytes)
        f = ff.read(frame_bytes)
        if len(o) < frame_bytes or len(f) < frame_bytes:
            print(f"truncated at frame {i}"); mismatches += 1; break
        Y_o = o[0:W*H]
        V_o = o[W*H:W*H+cw*ch]
        U_o = o[W*H+cw*ch:W*H+2*cw*ch]
        Y_f = f[0:W*H]
        U_f = f[W*H:W*H+cw*ch]
        V_f = f[W*H+cw*ch:W*H+2*cw*ch]
        crc_o = frame_crc(Y_o + U_o + V_o)
        crc_f = frame_crc(Y_f + U_f + V_f)
        checked += 1
        if crc_o != crc_f:
            mismatches += 1
            if mismatches <= 20:
                print(f"frame {i}: ffmpeg={crc_f:016x} ours={crc_o:016x} MISMATCH")
        else:
            if i < 3 or i == n-1:
                print(f"frame {i}: ok")
    fo.close(); ff.close()

    if n_ours != n_ff or n_ours != nframes:
        print(f"WARNING: frame count mismatch ours={n_ours} ff={n_ff} header={nframes}")
        mismatches += 1

    print(f"\nchecked {checked} frames, {mismatches} mismatches")
    sys.exit(1 if mismatches else 0)

if __name__ == "__main__":
    main()
