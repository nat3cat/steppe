# Measuring Canopy

These offline tools read a local copy of [VS Chamber Orchestra: Community
Edition](https://github.com/sgossner/VSCO-2-CE), release 1.1.0. See
[Canopy](../../../docs/specs/canopy.md#recordings) for credits and the limits
of the comparison. The plug-in needs none of these tools or recordings.

## Reproduce the comparison

Use Python 3 with NumPy, SciPy and SoundFile in a separate environment. Start at
the repository root with the stock plug-in and sandbox built. Point `library`
at the directory that contains `SViolinVib.sfz`. Keep the audition files local.

```sh
export OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1
library=/path/to/VSCO-2-CE-1.1.0
fit=plugins/canopy/fit
python3 "$fit/measure.py" "$library"
python3 "$fit/body.py" "$library" --validate

compare_canopy() {
    python3 "$fit/compare.py" "$library" \
        --sandbox build/dev/host/sandbox/steppe-sandbox \
        --plugin build/dev/plugins/clap/Canopy.clap "$@"
}
compare_canopy
compare_canopy --parts cello bass --styles arco pizzicato --registers
compare_canopy --held
compare_canopy --listen build/canopy-audition
python3 "$fit/vibrato.py" "$library" --key 67 --modes 4 \
    --sandbox build/dev/host/sandbox/steppe-sandbox \
    --plugin build/dev/plugins/clap/Canopy.clap
```

The comparison renders the built CLAP through `dsp.test` at 44.1 kHz with
temporary work and user directories. Each pair of numbers has the recording
on the left and Canopy on the right. The model plays the map's centre key at
velocity 0.35 or 0.87 with its default controls, including room sound. Bass and
solo violin use a single player. The other three use sections.

## Read the maps

The twenty maps cover vibrato sustains, pizzicato, spiccato and tremolo.
Use `pitch_keycenter` for sounding pitch. The file names disagree about
octaves. The upper velocity limit separates the soft and strong layers.
A region that covers the whole range contributes only once, to the strong
group. The two quietest cello layers share the soft group.

`measure.py` gives each of the 716 takes a vote. `compare.py` first takes the
median over alternate takes of a key within a layer, then over keys. There
are 480 distinct combinations of instrument, stroke, layer and pitch.
`--registers` splits each group into octaves above the lowest open string.
For example, `+12` on cello covers C3 through B3.

## Measure a note

Smooth the two microphones' mean power over 25 ms. Use the peak of the first
700 ms for short strokes and the upper quartile from 225 to 1375 ms for a
sustain. `start` and `t3` are the first crossings of −26 and −3 dB relative to
that level. `rise` is the time between them. `t20` runs from the second
crossing to the first fall below −20 dB. All four times are in milliseconds.
An unfinished decay stops at the analysis boundary. `tail` is the relative
level about 130 ms after the second crossing.

Use a Hann window from 300 to 1550 ms on sustains, or the first 120 ms of a
pluck and 190 ms of a bounce from the detected start. Average the channels'
spectral powers so a partial that cancels in mono still counts.

| Column | Meaning |
|---|---|
| `dB`, `crest` | Window power above 30 Hz in dBFS and peak above that level in dB |
| `cent`, `high` | Power centroid in Hz and power above 3 kHz relative to total in dB |
| `fund`, `resid` | Power near the first harmonic and outside all harmonic bands, each relative to total in dB |
| `side` | Side power relative to mid in dB |
| `flutter` | Standard deviation of the smoothed level in dB |
| `bias`, `wand` | Median pitch error and standard deviation in cents |
| `vib`, `bow` | Strongest pitch modulation from 3.5 to 8 Hz and level modulation from 6 to 18 Hz |
| `vshare`, `bshare` | Percentage of modulation power in the respective band |

The pitch estimate follows up to eight partials of the mid signal every
6 ms. It interpolates each peak in log power and weights the estimates by
partial power. Beating between players can move a peak. A rate with little
power in its band is weak evidence of a wrist or bow rate.

`--held` compares the start and sustained motion of all arco centres.
`catch`, `draw` and `swell` give the levels from 0–50, 200–350 and
650–1150 ms in dB relative to the established bow from 2 to 5.8 seconds.
The motion analysis runs from 0.45 to 5.8 seconds. This excludes the
first catch and ends before the shortest recording runs out. A 50 ms window
moves in 10 ms steps. `level` and `treble` give the standard deviations in dB
of overall level and the share above 2.5 kHz. `color` gives the standard
deviation of the centroid as a percentage of its mean.

## Estimate the bodies

`body.py` fits the sustained notes of each group together. A travelling corner
has bridge force proportional to 1/n at harmonic n. Divide that tilt out of
the measured powers. Retain partials below 8.5 kHz within 48 dB of the note.
Fit a radiation high-pass, a treble roll-off, a soft bow cutoff and nine
resonances or cancellations. The starting frequencies and widths are in
`SEEDS`. Each mode may move an eighth of an octave. A separate gain per
take removes the unknown playing and microphone level. Lower partials carry
more weight, and a soft absolute loss limits the influence of outliers.

The printed error describes this idealised force model. `--validate` also
withholds every fourth centre in pitch order and rotates the withheld group
through all four offsets. Each score measures median absolute partial-level
error in dB, removing the mean gain of each take. The check tests how the
fit carries between pitches within the same collection.

Use the fit to find the broad resonances. The running instrument also has string
loss, contact motion, reflections and a room. Refine the broad modes and
playing curves against the rendered comparisons across registers and by
ear. Never import the measured spectra into a script.

## Measure the slope of a mode

A peak in the spectrum could come from the string, the room or the body.
A single player's vibrato moves the harmonics up and down through the
same narrow band many times. Watch which harmonics get stronger as pitch
rises and which get weaker. A dip in a body response can then explain a
large change in a partial that the average level alone would miss.

`vibrato.py` follows the solo violin, or the double bass with `--part bass`.
Between 350 ms and 5.25 seconds, integrate the pitch estimate to obtain the
phase of the first mode. Multiply each microphone signal by a complex
sinusoid following a multiple of that phase. Average with a Hann window at
least 34 ms and 4½ periods long, then average the two powers. Use the first
61 harmonics up to 5.7 kHz. Repeat every 18 ms. Discard frames more than
18 dB below the strongest. Subtract a Gaussian average with 80 ms standard
deviation from the pitch and the level of each partial in dB to remove
the slower motion of the bow.

Each row gives the take then the render. `pitch sd` is the remaining motion
in cents RMS, `level` is mean partial power relative to the tracked total
and `swing` is the variation of level in dB RMS. The last two columns give the
regression slope in dB per 15 cents and the correlation with pitch. A small
pitch excursion or weak correlation gives little evidence about the slope.

`--modes N` proposes up to N **additional** resonances or cancellations.
It looks for a mismatch shared across the register, even with `--key`.
The loss includes both relative level and slope. Each trial mode is probed
at seven offsets within 21 cents of the partial. A weighted line through
those points predicts both readings. Reduce the weight of uncertain slopes,
remove the gain of each note and penalise very large gains and narrow
bandwidths. Add the best candidate, then refit all candidates together
with a soft absolute loss. To start a fresh fit, measure a local build
with the fine modes bypassed in both `Body.power` and `Body.sound`. The
shipped build already includes the features chosen by ear and by comparing
the renders. The remaining errors also include the microphone position,
changes in bow pressure and natural differences between performances.

## Listen to the phrases

`--listen` writes pairs named `*-reference.wav` and `*-canopy.wav`. The
scores in `phrases()` exercise slurs, repeated short strokes, a long solo bow,
bass attacks, tremolo and four simultaneous parts. The reference starts each
take at its recorded pitch, alternates takes where available and fades the
recording after key release. Spiccato runs to its own end. The four parts are
matched in level once per line so the original changes of strength survive.
Canopy plays the same MIDI events as one performance with continuous state.
The reference montage cannot supply real slurs or a real quartet's timing.

The printed figures use the same duration on both sides, before audition
gain. Spectral power comes from overlapping 4096-frame Hann windows. Each
WAV aims for the same overall RMS with a peak ceiling of 0.96.
Listen for the hair catching, how a held note develops, the change of
string under a slur and the low notes that can cover a quieter upper line.
