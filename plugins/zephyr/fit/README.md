# Measuring Zephyr

Use the unpacked *VS Chamber Orchestra: Community Edition* 1.1.0 maps and
their original directory tree. See [Zephyr](../../../docs/specs/zephyr.md)
for the credits and the limits of the comparison. The programs need Python
with NumPy, SciPy and SoundFile. The instrument needs none of these.

Set `VSCO` to the folder containing `FluteSusNV.sfz`, `SANDBOX` to the
sandbox executable, `ZEPHYR` to the built CLAP and `WORK` to an existing
scratch directory. Run from `plugins/zephyr/fit/`.

```sh
export OPENBLAS_NUM_THREADS=1
python3 balance.py "$VSCO" --hold-out
python3 measure.py "$VSCO" --wind clarinet
python3 measure.py "$VSCO" --plugin "$ZEPHYR" --sandbox "$SANDBOX" --work "$WORK" --summary
python3 measure.py "$VSCO" --plugin "$ZEPHYR" --sandbox "$SANDBOX" --work "$WORK" --stroke short --summary
python3 motion.py "$VSCO" --plugin "$ZEPHYR" --sandbox "$SANDBOX" --work "$WORK" --stroke vibrato --summary
```

To audition the fit of a particular factory voicing, append
`--wind flute --stroke vibrato --preset "Flute - Concert vibrato"` to a
comparison. A preset replaces the reference settings and automation. Match
the instrument and use a Short preset only for `--stroke short`. No controller
events are sent, so use a patch that speaks from velocity.

Omit `--summary` to see individual takes. Omit both executable paths to
measure the recordings alone. Each comparison runs the sandbox with a
private home, reads its render and discards the temporary directory.
The tools print measurements. They never generate a table for the instrument.

## Reading the maps

Use the sounding key of each take. The piccolo sounds an octave above its
map. Compare soft, middle and loud layers at velocities 0.35, 0.65 and
0.90, and a single layer at 0.65. Repeated performances each count once.
The duplicate mapping of one oboe staccato does not give it double weight.

The built instrument plays at 44.1 kHz with the indicated pipe and otherwise
default controls, with these exceptions.

- Holds without vibrato and short strokes have Vibrato at zero. Short strokes
  use Short with the key held past the automatic cutoff.
- The only held piccolo program has vibrato. Use 46% at 5.5 Hz.
- `--stroke vibrato` uses 58% on each pipe. The expressive flute takes
  have a more restrained pulse and a crescendo. For `--stroke expressive`
  use 35% at 4.8 Hz after 340 ms and raise Pressure from 46% to 81% over
  four seconds. All fourteen takes get the same gesture.

## Measurements

`measure.py` tracks the strongest partial in each Blackman–Harris window,
allowing the first partial to be weak or missing. It estimates the local
pitch by fitting a parabola to three log magnitudes. Measurements combine
channel **power** so a phase difference between microphones cannot erase
a mode. For a hold, take the median of nine observations from 280 to
1140 ms. For a short stroke, centre a window of at most 80 ms on the
loudest 40 ms. The pitch and energy centroid use that take's actual tuning.

| Column | Reading |
| --- | --- |
| ct, sdCT | Median pitch offset from equal temperament and variation among frames in cents |
| rms, side | Level in dBFS and side relative to mid in dB |
| start, rise, fall, dur | Times in ms from a 10 ms RMS envelope. Start and end cross 10% of playing level, rise and fall span 10% to 89% |
| Hz, >3k | Centroid weighted by harmonic power, and share of that power above 3 kHz in dB |
| air | RMS between partials relative to total RMS in dB, corrected for the width of the gaps |
| partial dB | First twelve modal levels relative to the resolved series |

The reference level is the median between 320 and 880 ms on a hold, or
the maximum on a short stroke. A hold includes a player's own ending,
so use the short takes to compare duration and fall. Below ten cycles
the window itself fills the gaps between harmonics. The air estimate then
reads `nan` and drops out of the median. Even with enough cycles, pitch
changes and transients contribute to this measure along with airflow.

`balance.py` estimates the broad losses on the first forty modes. Each
column of the fit is a candidate acoustic effect, such as the even-mode
loss of a closed pipe, a fixed formant or an octave vent opening through
a register. A robust least-squares fit compares relative levels above
a floor, penalises centroid error and limits large departures from the
initial curves. `--hold-out` repeats the fit without one key at a time,
withholding **every** layer of that key. These are starting coefficients.
Use the built instrument for final comparisons, since it adds the moving
aperture, feedback, radiation, room and adjustments made by ear.

`motion.py` follows complex amplitudes every 4 ms. Removing the carrier
leaves the change of phase from one window to the next. Each partial
advances by its mode number times the pitch change. Divide by that number
before averaging by energy. Glide is the difference in cents between the
first 10–65 ms after onset and the held tone, and colour the ratio of their
mean mode numbers. The remaining columns measure variation from 0.72 to
3.5 seconds, with rate and peak depth of the strongest 3–9 Hz component
in pitch and level. A rate with near-zero depth is not evidence of vibrato.
Trend is the change in median level in dB from 0.32–0.82 to 3.15–3.65 seconds.

The last four columns look for a second register sounding briefly at the
attack. Measure the strongest peak at half or third steps between the
played harmonics, relative to the strongest harmonic in dB. The first
window starts 25 ms after onset and the second 400 ms after onset. Each
lasts 80 ms or fifteen periods, whichever is longer. Compare the two
windows on individual notes. On bassoon C4 the half steps stand out early.
On C5 it is the thirds. Noise and a pitch still settling can raise both.
