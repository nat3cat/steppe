# Measuring Linden

These offline tools estimate a string scale and a hammer from local piano
recordings. They also measure the built instrument in the same way. The
[instrument spec](../../../docs/specs/linden.md) gives the sources, licences,
listening notes and limits of the comparison.

Use Python 3.10 or later with NumPy, SciPy and SoundFile. Set `PIANO_BANKS`
to the parent of the extracted libraries, `WORK` to a private, writable
directory outside the source tree, `SANDBOX` to the sandbox executable and
`LINDEN_CLAP` to the built plug-in. Run from the repository root.

```sh
export OPENBLAS_NUM_THREADS=1
fit=plugins/linden/fit
python3 "$fit/measure.py" "$PIANO_BANKS" --cache "$WORK/recordings.npz"
python3 "$fit/scale.py" "$WORK/recordings.npz"
python3 "$fit/impact.py" "$WORK/recordings.npz"
python3 "$fit/action.py" "$PIANO_BANKS"
python3 "$fit/measure.py" "$PIANO_BANKS" --sandbox "$SANDBOX" \
    --plugin "$LINDEN_CLAP" --cache "$WORK/model.npz"
python3 "$fit/compare.py" "$WORK/recordings.npz" "$WORK/model.npz"
python3 "$fit/bridge.py" "$PIANO_BANKS" "$WORK/recordings.npz" "$WORK/model.npz" \
    --sandbox "$SANDBOX" --plugin "$LINDEN_CLAP"
```

`measure.py` reads the original keys. The library names may have a release
suffix. The expected files are

| Selection | Under the bank directory | Strength |
|---|---|---|
| `grand` | `Salamander*/Samples/`, note names ending in `v1` through `v16`, FLAC | One representative MIDI velocity per layer, on the natural scale |
| `old` | `old-piano*/samples/`, note names, FLAC | A single strike per sampled key, assigned 0.83 |
| `studio` | `VSCO*/Keys/Upright Piano/Player_dyn*_rr1_*.wav` | Three strikes per key at 0.23, 0.58 and 0.94, using the library's mapping chart |

Use `--piano grand`, `--piano old` or `--piano studio` on either measurement
to narrow the run. For a faster model comparison add `--quick` to the second
measurement. It keeps grand velocities 30, 68 and 124, every third MIDI key
on the old upright and all studio strikes. The recording cache can contain
more keys or strengths than the model cache. Keep the caches private. They
contain per-take measurements, including partial levels.

## Reading the results

- The tables group adjacent physical keys across eight registers. `low` is the
  lowest MIDI key in a group. Pitch is in cents from equal temperament. The
  pan figure is right minus left in dB. The attack and tone centroids are in
  Hz. Air is the fraction of attack power above 6 kHz, in dB. A negative
  drop means a quieter note.
- The scale fit gives each key one vote. It fits pitch and log stiffness
  across nine knots with a small cost for sharp corners. Overlapping groups
  of keys give estimates of two loss rates and the initial level of the
  slower motion. The fit integrates the two decays over each measured window
  before forming ratios. The last knot lies one semitone beyond the keyboard.
- The hammer fit uses a single contact region and the first 48 partials
  below 9.5 kHz. It removes the recording gain of each strike. The first
  six estimates are contact times at keys 21, 45, 60, 72, 90 and 105. The
  next four are dimensionless string mobilities at keys 24, 45, 66 and 90.
  The remaining values describe compression and soundboard radiation.
  The output is a starting point. The playing model also has a harder
  contact region, split strings, ribs, a case and a microphone pair.
- The action probe reports medians from separate key returns and pedal
  movements. The gap is between the two strongest local peaks of a smoothed
  envelope. Active time counts milliseconds within 24 dB of the peak.
  Background sound can dominate this number on the long pedal recordings.
- Each model take starts with a fresh instance at 48 kHz and holds the
  original key for 7.3 seconds. The comparison joins on instrument, key and
  strength. Bias is the median signed error. The other two columns are the
  median and 90th percentile of the absolute error. A truncated recording
  contributes only to the windows it covers.

The bridge probe needs the full caches. For each key below MIDI 43 it keeps
partials within 36 dB of the early tone, provided at least three qualify.
It finds the 10th to 90th percentile span of their individual losses by
840 ms, then reports the median span for each frame. A single envelope
applied to every partial would score close to zero.

For a second check the probe reads and renders a loud C2 on the grand. It
fits the bending frequencies before looking for a separate peak within
1.5 Hz of twice the thirteenth. The test skips a match if another predicted
bending peak falls within 0.9% or 8 Hz of the target. The dB figure
compares the two peak heights in the same 55–940 ms window.

Listen to original and model strikes matched in early level, then to the same
phrases with the velocity differences intact. In the last octave, compare
the pitched tail separately from the room noise. Keep microphone recordings,
working renders and measurement caches out of the repository.
