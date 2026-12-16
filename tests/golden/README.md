# Golden Audio Reference

Two kinds of pin live here: raw PCM files for the small synthetic fixtures, and
pinned digests (in `tests/test_audio_golden.cpp`) for the real-content movies
whose PCM is too big to commit.

These files contain interleaved s16le PCM decoded from the committed Bink fixtures,
captured from our decoder (which is bit-exact with the original binkw32 1.0q DLL
per `audio_diff`).

## Files

| File | Fixture | Samples | Tracks | Rate | Channels |
|------|---------|---------|--------|------|----------|
| bik_gray_flag_track0.pcm | bik_gray_flag.bik | 44,160 | 1 | 22050 | 1 |
| bik_dct_dc_track0.pcm | bik_dct_dc.bik | 1,920 | 1 | 22050 | 1 |
| bik_rdft_dc_track0.pcm | bik_rdft_dc.bik | 1,920 | 1 | 22050 | 1 |

## Real content: digests instead of files

`third-party/yuri_movie.bik` decodes to 21,047,040 bytes of PCM (~21 MB) and
`yuri_movie.bik` to 1,482,240 bytes. Committing that as raw PCM would bloat the
repo, so `AudioGoldenRealContent.*` pins the FNV-1a digest, sample count,
rate, channel count and transform kind instead. A digest covers every sample,
so this is still a bit-exact check with no tolerance.

| Test | Fixture | Track | Samples | Bytes | CRC |
|------|---------|-------|---------|-------|-----|
| AudioGoldenRealContent.Ra2mdre00Track0 | yuri_movie.bik | 0 | 5,261,760 | 21,047,040 | B9677C24 |
| AudioGoldenRealContent.S04yrTrack0 | yuri_movie.bik | 0 | 370,560 | 1,482,240 | B64A6EC0 |

The values come from `audio_correctness --internal`, which walks the full
packet stream (including the overlap-add tail). `audio_diff` checked the same
files against the original 1.0q DLL on the public API path and reported
bit-exact for all 10,522,260 + 740,880 samples, so the tail samples the digest
adds are the only part `audio_diff` did not compare directly.

```powershell
.\build\Release\audio_correctness.exe --internal third-party\yuri_movie.bik
.\build\Release\audio_diff.exe build\bin\Release\binkw32.dll third-party\yuri_movie.bik
```

A mismatch is a decoder regression. Do not edit a pinned number to make the
test green.

## bik_gray_flag: 44,160 vs 44,100 samples

`audio_diff` (which uses `BinkGetTrackData`) verified **44,100** samples against the
original DLL. The golden file has **44,160** samples because `audio_correctness --internal`
decodes the full audio packet (including the overlap-add tail) without the
duration cap that `BinkGetTrackData` applies.

The 60 extra samples (2 per frame × 30 frames) are from the accumulator beyond the
track's total duration. The original DLL applies a duration cap in `BinkGetTrackData`
(`trackBytes` is clamped to `trackTotal - trackOut`), truncating these tail samples
so total PCM == track duration. The `--internal` path does not apply this cap.

These 60 tail samples are now verifiable: `audio_diff` with `AUDIO_DIFF_DUMP`
set also walks the container and decodes the full accumulator (including the
overlap-add tail) using the same `bink_audio_decode` function, writing it to
`<prefix>.internal.pcm`. This dump was compared against the golden file and
matches byte-for-byte, confirming the 60 tail samples are valid output of the
same bit-exact decoder that `audio_diff` verified against the original DLL
for all 44,100 in-duration samples.
