#!/usr/bin/env python3
"""Build a multi-frame alpha fixture from a single-frame BIKi alpha file.

Usage: make_alpha_multiframe.py IN.bik OUT.bik [frames]

The output is synthetic: every frame is a copy of the single real input
frame, marked as a keyframe. The full alpha bitstream is kept, so the alpha
plane and alpha blit are exercised on every frame. Default frame count: 60.
"""

import struct
import sys


def build(data: bytes, frames: int) -> bytes:
    if data[:4] != b"BIKi":
        raise ValueError("input is not a BIKi file")
    header = list(struct.unpack_from("<10I", data, 4))
    if header[1] != 1 or header[3] != 1:
        raise ValueError("input must have exactly 1 frame")
    if not (header[8] & 0x100000):
        raise ValueError("input has no alpha flag (0x100000)")
    nt = header[9]
    index_at = 44 + 12 * nt
    in_data_at = index_at + 2 * 4
    offs = struct.unpack_from("<2I", data, index_at)
    start = offs[0] & ~1
    end = offs[1] & ~1
    if start != in_data_at or end <= start or end > len(data):
        raise ValueError("bad frame offsets")
    payload = data[start:end]

    out_index_at = 44 + 12 * nt
    data_at = out_index_at + (frames + 1) * 4
    total_size = data_at + frames * len(payload)
    header[0] = total_size - 8
    header[1] = frames
    header[3] = frames
    header[2] = len(payload)

    out = bytearray(b"BIKi")
    out += struct.pack("<10I", *header)
    out += data[44:in_data_at - 2 * 4]  # track columns (none for video-only input)
    pos = data_at
    offsets = []
    for _ in range(frames):
        offsets.append(pos | 1)  # keyframe bit
        pos += len(payload)
    offsets.append(pos)
    out += struct.pack("<%dI" % (frames + 1), *offsets)
    out += payload * frames
    return bytes(out)


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    frames = int(argv[3]) if len(argv) == 4 else 60
    if frames < 2:
        print("make_alpha_multiframe: frames must be >= 2", file=sys.stderr)
        return 2
    with open(argv[1], "rb") as f:
        data = f.read()
    try:
        result = build(data, frames)
    except ValueError as exc:
        print("make_alpha_multiframe: %s" % exc, file=sys.stderr)
        return 1
    with open(argv[2], "wb") as f:
        f.write(result)
    print("wrote %s (%d bytes, %d frames)" % (argv[2], len(result), frames))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
