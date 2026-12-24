# Measuring Strata

[Strata's spec](../../../docs/specs/strata.md#fit-and-limits) credits the bank
and gives the results. Keep the bank outside the checkout. Set `BASS_SFZ` to
the directory containing the ten SFZ maps. Keep the sample subdirectories and
their original case. Use Python with NumPy, SciPy and SoundFile.

From the repository root, measure the recordings alone with

```sh
export OPENBLAS_NUM_THREADS=1
python3 plugins/strata/fit/fit.py "$BASS_SFZ"
```

To compare the same keys and strengths through the built plug-in, run

```sh
python3 plugins/strata/fit/fit.py "$BASS_SFZ" \
    --plugin build/dev/plugins/clap/Strata.clap \
    --sandbox build/dev/host/sandbox/steppe-sandbox \
    --work build/strata-fit
```

This uses a temporary private home under the work directory. Two Cabinets
separates the pickup paths for measurement. Add `--defaults` to hear the
initial sound or measure its levels. Its stereo mix hides the pickup nulls,
so the tool skips the model's physical estimates in that mode.

Add `--listen D:28` to pipe a mono WAV to a player. The recording comes first,
then the instrument at the same RMS level. Use a layer and sounding MIDI key
or one of `pocket`, `thumb`, `drive`, `run`, `fifths`, `shifts`, `falls` and `ghosts`.
For stereo WAVs of the instrument alone use `--auditions build/strata-fit/listen`.
The tool never saves the reference takes.

## Reading the measurements

- The 96 kHz bank labels notes one octave above sounding pitch. The ten maps
  contain 131 pitched takes and 46 extras. The six finger and three thumb
  maps have no common velocity scale. The strengths in
  [plugins/strata/fit/measure.py](measure.py) follow their levels, attacks and sound.
- Resample both sources to 24 kHz. Find sustained neck peaks from 250 to
  1120 ms and read both channels at those frequencies. Fit squared phase
  speed against squared partial number. Keep coherent families with at
  least three peaks. For the open stiffness estimate, assign the highest
  available open string and undo the shortening through key 52. Measure
  the earlier pitch from the extra phase advance of strong low partials
  over 12 ms, relative to those same peaks.
- Divide the bridge by the neck on soft strokes. The common excitation
  cancels. Search for two positions that explain the level changes and
  phase reversals across keys at nearly the same frequency. After correcting
  polarities, find the delay that best aligns the two channels. Estimate
  pluck position separately from repeated minima, allowing a gain and tilt
  per take and a shared broad amp response.
- Loss compares the same partials in 240 ms windows starting at 90, 760
  and 1620 ms. The layer table uses mono RMS over 350 ms, peak over 40 ms
  and mean magnitude centroids at 75–185 and 350–650 ms. B-N is the bridge
  level minus the neck level. It and the channel correlation cover 75–350 ms.
- [plugins/strata/fit/phrases.py](phrases.py) plays original scores with the matching takes,
  fading each take at note-off. The fifths use recorded chords against a
  modelled root, fifth and octave. The extras also give eight winding
  scrapes, five release slides and sixteen dead strokes. Compare these as
  groups. Their left-hand positions and speeds are unknown. In Strata,
  shift after a muted stroke has died away to hear the moving contact
  in isolation.
- For a release slide take the strongest candidate in 36–128 Hz. Add
  the magnitudes of the first three partials across both pickups, giving
  each higher partial less weight. Use 80 ms Hann windows. The first
  reading at 44 ms sets the key. Lift it at 48 ms with Slide Time at
  201 ms. Compare the pitch at 55, 210 and 375 ms, taking the median of
  all five takes. This estimates the path of the hand. It cannot tell
  which string the player used.
