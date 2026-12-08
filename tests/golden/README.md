# Golden PCM Reference Files

These files contain interleaved s16le PCM decoded from the committed Bink fixtures,
captured from our decoder (which is bit-exact with the original binkw32 1.0q DLL
per `audio_diff`).

## Files

| File | Fixture | Samples | Tracks | Rate | Channels |
|------|---------|---------|--------|------|----------|
| bik_gray_flag_track0.pcm | bik_gray_flag.bik | 44,160 | 1 | 22050 | 1 |
| bik_dct_dc_track0.pcm | bik_dct_dc.bik | 1,920 | 1 | 22050 | 1 |
| bik_rdft_dc_track0.pcm | bik_rdft_dc.bik | 1,920 | 1 | 22050 | 1 |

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
