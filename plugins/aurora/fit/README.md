# Fit Aurora

[The instrument spec](../../../docs/specs/aurora.md) gives the source, credits,
measurements and limits. Keep the recordings outside the checkout. The fit
reads the `Brass` folder of VSCO 2 CE 1.1.0. It needs Python 3, NumPy, SciPy
and SoundFile. The plug-in has no dependency on them.

Set `VSCO` to the directory containing `Brass`. From the repository root, measure
the takes and estimate starting values for the seven principal bell loads.

```sh
python3 plugins/aurora/fit/measure.py "$VSCO" --fit
```

To compare a build, give the sandbox, Aurora and a folder for temporary
renders together. On Linux with the dev build, run

```sh
python3 plugins/aurora/fit/measure.py "$VSCO" \
    --sandbox build/dev/host/sandbox/steppe-sandbox \
    --plugin build/dev/plugins/clap/Aurora.clap \
    --work build/aurora-fit
```

The script gives the sandbox a private home and removes it on exit.
`--instrument horn` limits either run to one instrument. `--by-key` breaks the
rows down by concert MIDI key and layer. `--entrances` adds the first movements
of pitch and level. Read the columns in pairs, recording first.

Run the same command with `--alternate-trombone` to measure the second tenor
on its own, including the growls and falls.

## Mapping

Read the note and layer from each filename. C3 in the library maps to key 60.
Use the median of repeated attacks at each key and layer, so each gets one
vote. For the four principal instruments leave Aurora at its defaults apart
from the instrument and its mute or articulation. For a vibrato take use
Lyrical with 9 cents of vibrato. Use Staccato on the short takes.
Render at 48 kHz with the key down for 1.85 seconds.

The layer gives an ordered strength. Between the bottom and top layers use a
linear scale from 0.25 to 0.90. Use 0.72 for a single layer, 0.52 and 0.78 for
vibrato, and 0.23, 0.54, 0.80 and 1 for the four short trombone layers. The
bands in the report start at 0, 0.4 and 0.8. This compares like gestures even
where the recorded attacks have very different levels.

## Readings

Use the first two seconds of a take. Smooth the mean channel power at about
one millisecond per step. For a held note, take the median amplitude between
320 and 1550 ms as the level. For a short note use the peak of that envelope.
Rise runs from the first 10% crossing to the first 90% crossing. Short duration
counts the time above 10%. The room contributes to both.

Analyse a held note every 75 ms from 300 to 1500 ms and a short note once at
its peak. Apply a Hann window that spans more cycles at higher pitches. Add
the microphone powers, find the partial peaks and refine the fundamental
twice using their strengths. Limit the search to 56 partials below 12 kHz and
42% of the sample rate.

- The two centres are the mean partial frequencies weighted by squared
  magnitude and by magnitude. The second is more sensitive to the bright edge.
- Tuning is the median difference from equal temperament in cents. Drift is
  its standard deviation over the frames. A short note has only one frame.
- Residual is the fraction of total power between resolved partials below
  1.8 kHz, in dB. It includes pitch motion and air.
- Correlation compares the two channels in the time domain.

For an entrance take short windows around 30, 80 and 160 ms after the first
10% crossing. Compare the pitch in cents and the level in dB relative to the
body of the note. These estimates are rough. The search stops at 6% either
side of nominal and a weak lip can miss a slot by more. The high groups
start at MIDI keys 68 for trumpet, 53 for horn, 49 for trombone and 43 for
tuba.

## Second tenor

The `OldTrombone` folder has 388 takes at 173 combinations of key, layer and
gesture. Select Trombone, then Bandstand. Compare the sustained notes
with **Bandstand Tenor** and the short notes with **Bandstand Shorts**.
They share the same pressure, opening and microphone distance. Leave
Length at 100%. For the vibrato takes start with **Bandstand Tenor**,
choose Lyrical and set Vibrato to 9 cents. Its pressure rises and falls in
a shorter phrase than the main tenor’s.

The growls and falls have rumble at about 28 Hz. High-pass both the
recording and the render at 59 Hz for these two comparisons. Include the
power between harmonics in their centres.

- Compare the two growl layers with **Trombone Growl** at velocities 0.66
  and 0.92, with Flutter raised to 96%. Start 190 ms after the sound
  reaches 13% of its peak. Remove the broad breath envelope. Find the
  strongest pulse between 14 and 50 Hz and the relative RMS fluctuation.
  Periodicity measures how closely adjacent cycles of the lip agree,
  using autocorrelation near one period.
- For **Slide Fall**, release the key after 235 ms at velocity 0.88.
  Measure duration between the first and last 10% crossings and the
  power centre around the peak. At 6, 12 and 18 dB below peak on the way
  down, measure the local period by windowed autocorrelation. Report the
  shift from the played key in semitones.

## Fit

For each load, fit a smooth harmonic envelope to all its keys together. Fit
pressure width as an intercept and a slope against fundamental frequency at
each end of the dynamic range. Fit bell cut-on, direct lip motion, two
resonant bands and high frequency loss. A mute can change the heights with
pressure. A hand or wah can introduce a rejection band.

The residual compares normalised partial levels with a floor of −52 dB and
the logarithms of both centres. Weight stronger partials more and give each
note's weights unit norm. A robust least-squares loss limits the pull of a
single room null. The estimates describe a steady wave. Listen to the playing
model with reflections, attacks and moving pitch before changing a curve.
The tool writes no coefficients into the script.
