#!/usr/bin/env python3
"""Build a 2-track .bik fixture from a real single-track file.

Usage: make_multitrack_fixture.py IN.bik OUT.bik

Track 0 keeps the real video and audio packets of IN.bik. Track 1 is not a
copy: it is a mono 44100 Hz RDFT 16-bit track with a fixed DC coefficient and
the 0x8000 gate bit set. Track 0 is stereo 22050 Hz. The two tracks differ in
sample rate, channel count, flags, max decoded size, packet bytes and output
length, so cmp8/audio_diff can catch track mix-ups and per-track metadata bugs.
"""

import struct
import sys


TRACK1_RATE = 44100
TRACK1_FLAGS = 0xC000  # 16-bit RDFT mono + 0x8000 gate bit
TRACK1_MAX_DECODED = 1920 * 2


def read_single_track(data: bytes):
    if data[:4] != b"BIKi":
        raise ValueError("input is not a BIKi file")
    header = list(struct.unpack_from("<10I", data, 4))
    frames = header[1]
    nt = header[9]
    if nt != 1:
        raise ValueError("input must have exactly 1 track (got %d)" % nt)
    if frames == 0:
        raise ValueError("input has no frames")
    max_decoded = struct.unpack_from("<I", data, 44)[0]
    rate_flags = struct.unpack_from("<I", data, 48)[0]
    track_id = struct.unpack_from("<I", data, 52)[0]
    index_at = 44 + 12 * nt
    offsets = struct.unpack_from("<%dI" % (frames + 1), data, index_at)
    data_at = index_at + (frames + 1) * 4
    payloads = []
    key_bits = []
    for i in range(frames):
        start = offsets[i] & ~1
        end = offsets[i + 1] & ~1
        if start < data_at or end < start or end > len(data):
            raise ValueError("bad frame offset at frame %d" % i)
        key_bits.append(offsets[i] & 1)
        payload = data[start:end]
        if len(payload) < 4:
            raise ValueError("short frame %d" % i)
        audio_size = struct.unpack_from("<I", payload, 0)[0]
        if audio_size + 4 > len(payload):
            raise ValueError("bad audio size at frame %d" % i)
        payloads.append(payload)
    return header, max_decoded, rate_flags, track_id, payloads, key_bits


def synth_track1_chunk():
    """One mono RDFT 16-bit chunk at 44100 Hz: [size][zero header][stream].

    Same packet layout as tools/compare/make_audio_fixtures.c: frameLen 2048,
    overlap 128, blockSize 1920, 25 bands, one DC coefficient (393216).
    """
    bands = 25
    runs = (2048 - 2 + 7) // 8
    stream_bits = 58 + bands * 8 + runs * 5
    stream_bytes = (stream_bits + 31) // 32 * 4  # 192 bytes

    stream = bytearray(stream_bytes)
    pos = 0

    def put(value, count):
        nonlocal pos
        for i in range(count):
            if (value >> i) & 1:
                stream[pos // 8] |= 1 << (pos % 8)
            pos += 1

    put(23, 5)          # DC exponent
    put(393216, 23)     # DC mantissa
    put(0, 1)           # positive
    put(0, 29)          # zero Nyquist coefficient
    for _ in range(bands):
        put(0, 8)       # band exponents -> 1.0
    for _ in range(runs):
        put(0, 1)       # short run
        put(0, 4)       # width 0 -> all zero
    while pos % 32:
        put(0, 1)

    chunk = struct.pack("<I", 4 + stream_bytes) + b"\0\0\0\0" + bytes(stream)
    return chunk, TRACK1_RATE | (TRACK1_FLAGS << 16), TRACK1_MAX_DECODED


def build_multitrack(data: bytes) -> bytes:
    header, max0, rf0, id0, payloads, key_bits = read_single_track(data)
    frames = header[1]
    chunk1, rf1, max1 = synth_track1_chunk()
    id1 = 1 if id0 != 1 else 0

    frame_payloads = []
    for payload in payloads:
        audio_size = struct.unpack_from("<I", payload, 0)[0]
        track0_chunk = payload[:4 + audio_size]
        video = payload[4 + audio_size:]
        frame_payloads.append(track0_chunk + chunk1 + video)

    new_nt = 2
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
    out += struct.pack("<2I", max0, max1)
    out += struct.pack("<2I", rf0, rf1)
    out += struct.pack("<2I", id0, id1)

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
    if len(argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    with open(argv[1], "rb") as f:
        data = f.read()
    try:
        result = build_multitrack(data)
    except ValueError as exc:
        print("make_multitrack_fixture: %s" % exc, file=sys.stderr)
        return 1
    with open(argv[2], "wb") as f:
        f.write(result)
    frames = struct.unpack_from("<I", result, 8)[0]
    print("wrote %s (%d bytes, %d frames, 2 tracks)" % (
        argv[2], len(result), frames))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
