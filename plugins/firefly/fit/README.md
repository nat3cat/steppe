# Measuring Firefly

[The instrument spec](../../../docs/specs/firefly.md) credits the source and
explains the fit. Keep the recordings outside the checkout. Set `BANK` to
the directory containing the three instrument folders, each with its SFZ
file and `Samples` directory. The analysis uses Python 3, NumPy, SciPy and
SoundFile. The plug-in needs none of these.

Run from the root of the checkout.

```sh
python3 plugins/firefly/fit/measure.py "$BANK"
```

This prints one row per distinct recorded attack, using the first region
that maps it. The velocity is the midpoint of that region's layer. The fit
uses the recording at its own pitch, before any tuning in the map.

- `hammer` and `pluck` give the first observed pitch, initial travel in
  pickup gaps, loss in inverse seconds and pickup offset or field gradient.
  The last column for `hammer` is the relative area of the second lip.
  The fit removes the phase of the estimated electrical load and finds
  the signs of the first sixteen harmonics. It fits one motion to successive
  windows, with an independent gain for each recording. A near-sine gives
  little information about alignment, so weak harmonics have less say and
  the fit favours the typical pickup geometry.
- `pluck` also gives the strongest peak of each pad return. A low bump can
  outweigh the ringing tip in these short recordings.
- `grand` gives fundamental frequency and stiffness `B`. The fit scores how
  many of the next eleven predicted modes fall near a strong spectral peak.
  `nan` means the upper partials do not support an estimate.

To check a build, set `SANDBOX` and `CLAP` to the sandbox executable and
the built plug-in, and `SCRATCH` to a working directory. One run uses a
private sandbox home and removes the temporary renders when it finishes.

```sh
python3 plugins/firefly/fit/measure.py "$BANK" --sandbox "$SANDBOX" \
  --plugin "$CLAP" --work "$SCRATCH" --passage
```

The comparison groups the median absolute errors by MIDI key. It omits
unavailable windows on short takes. Add `--rows` to print the individual
fits too. Use `--mechanism hammer`, `--mechanism pluck` or
`--mechanism grand` to restrict either run.

[`passage.py`](passage.py) supplies the score and an in-memory approximation
of the bank. It follows the regions, offsets, tuning and individual levels,
uses squared velocity and a 100 ms release, and plays the pad returns at
their recorded pitch. It omits the map's controller curves and long holds.
The same notes go to Firefly at its defaults for that mechanism. Both
readings use the mono sum, a 4096-sample Welch spectrum and the full
7.8 seconds of music and silence.
