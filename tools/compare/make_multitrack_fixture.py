#!/usr/bin/env python3
"""Build a multi-track .bik fixture from a real single-track file.

Usage: make_multitrack_fixture.py IN.bik OUT.bik [NUM_TRACKS]

The output keeps the real video and audio packets of IN.bik. Each frame gets
NUM_TRACKS copies of the real audio chunk, then the original video payload.
The track table is column-major with one unique track id per track. This gives
the oracle corpus a real-content file with NumTracks > 1 (the repo has no
original multi-track recording).
"""

import struct
import sys


def build_multitrack(data: bytes, tracks: int) -> bytes:
    if data[:4] != b"BIKi":
        raise ValueError("input is not a BIKi file")
    if tracks < 1 or tracks > 8:
        raise ValueError("NUM_TRACKS must be 1..8")

    header = list(struct.unpack_from("<10I", data, 4))
    frames, largest, _frames2, _w, _h, _rate, _div, _flags, nt = (
        header[1], header[2], header[3], header[4], header[5],
        header[6], header[7], header[8], header[9],
    )
    if nt != 1:
        raise ValueError("input must have exactly 1 track (got %d)" % nt)
    if frames == 0:
        raise ValueError("input has no frames")

    max_decoded = struct.unpack_from("<I", data, 44)[0]
    rate_flags = struct.unpack_from("<I", data, 48)[0]
    _track_id = struct.unpack_from("<I", data, 52)[0]

    old_index_at = 44 + 12 * nt
    old_offsets = struct.unpack_from("<%dI" % (frames + 1), data, old_index_at)
    old_data_at = old_index_at + (frames + 1) * 4

    frame_payloads = []
    key_bits = []
    for i in range(frames):
        start = old_offsets[i] & ~1
        end = old_offsets[i + 1] & ~1
        if start < old_data_at or end < start or end > len(data):
            raise ValueError("bad frame offset at frame %d" % i)
        key_bits.append(old_offsets[i] & 1)
        payload = data[start:end]
        if len(payload) < 4:
            raise ValueError("short frame %d" % i)
        audio_size = struct.unpack_from("<I", payload, 0)[0]
        if audio_size + 4 > len(payload):
            raise ValueError("bad audio size at frame %d" % i)
        audio_chunk = payload[:4 + audio_size]
        video = payload[4 + audio_size:]
        frame_payloads.append(audio_chunk * tracks + video)

    new_nt = tracks
    index_at = 44 + 12 * new_nt
    data_at = index_at + (frames + 1) * 4
    new_largest = max(len(p) for p in frame_payloads)
    total_size = data_at + sum(len(p) for p in frame_payloads)

    out = bytearray()
    out += b"BIKi"
    header[0] = total_size - 8
    header[2] = new_largest
    header[9] = new_nt
    out += struct.pack("<10I", *header)
    # Column-major track table: max decoded size, rate|flags, track id.
    out += struct.pack("<%dI" % new_nt, *([max_decoded] * new_nt))
    out += struct.pack("<%dI" % new_nt, *([rate_flags] * new_nt))
    out += struct.pack("<%dI" % new_nt, *range(new_nt))

    offsets = []
    pos = data_at
    for payload, key in zip(frame_payloads, key_bits):
        offsets.append(pos | key)
        pos += len(payload)
    offsets.append(pos)
    out += struct.pack("<%dI" % (frames + 1), *offsets)
    for payload in frame_payloads:
        out += payload
    return bytes(out)


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    tracks = int(argv[3]) if len(argv) == 4 else 2
    with open(argv[1], "rb") as f:
        data = f.read()
    try:
        result = build_multitrack(data, tracks)
    except ValueError as exc:
        print("make_multitrack_fixture: %s" % exc, file=sys.stderr)
        return 1
    with open(argv[2], "wb") as f:
        f.write(result)
    print("wrote %s (%d bytes, %d frames, %d tracks)" % (
        argv[2], len(result), struct.unpack_from("<I", result, 8)[0], tracks))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
