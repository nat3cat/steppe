# Measuring and listening to Cairn

The [instrument spec](../../../docs/specs/cairn.md#reference-and-limits)
identifies the recording and its licence. Read the distribution's
`REAMDE` before measuring it. Keep the original kit and all derived
audio private and out of the source tree. These tools never write into
the kit or generate code. The plug-in has no Python dependency.

Use Python 3 with NumPy, SciPy and SoundFile, a built plug-in and the
sandbox. Run from the repository root. Set `kit` to the directory
containing `REAMDE` and `OH`, and `work` to a private scratch directory.
In a Linux development build the following commands reproduce the
comparisons.

```sh
export OPENBLAS_NUM_THREADS=1
fit=plugins/cairn/fit
sandbox=build/dev/host/sandbox/steppe-sandbox
plugin=build/dev/plugins/clap/Cairn.clap

python3 "$fit/measure.py" "$kit" kick_FF loTom_PP loTom_FF hihatSemiOpen4_F ride2_MP
python3 "$fit/pressure.py" "$kit" kick_FF snare_Ghost loTom_FF hiTom_FF hihatOpen_FF ride1_FF ride2Bell_F
python3 "$fit/listen.py" "$kit" --sandbox "$sandbox" --plugin "$plugin" \
    --work "$work" --phrases --studies --keys 36 38 46 49 51 59 --velocities .23 .46 .72 .98
```

Omit the layer names to measure all 73 families or fit all 53 layers
that have a pressure model. Use `--all-keys` in place of `--keys` and
its list to audition all 29 recorded techniques. Four velocities give
116 isolated comparisons. The complete run writes about 550 MiB.
Repeating a comparison replaces the files with the same name.

## Reading the measurements

`measure.py` selects numbered 48 kHz stereo takes. It skips fragments
and cuts of 16 seconds or more, including the uncut soft kick sequence.
It keeps 32 frames before the first crossing of 5.5% of peak. This
preserves the interchannel time difference and the sign of the first
pressure lobe.

- The envelope is RMS in progressively longer windows. The broad-band
  levels sum Hann-windowed power from the two microphones after squaring.
  The report gives the time and band boundaries. A dash marks a missing
  late window. Levels and stereo balance use medians across takes.
- Peaks use one take so that adjacent narrow modes stay separate. The
  occupation figure is the exponential of spectral entropy divided by
  the number of bins in that band. A flat spectrum scores 100%. Compare
  the same band and window at each strength. A conspicuously low score
  can reveal a whistle hidden in the total energy. For the small bell,
  splash, chinas and open hats the report also follows the late ring.
  The 1792 Hz note in `bellchime_F` and a pair around 250 Hz in
  `china1_FF` can still be heard several seconds after the strike.
- For a head, a quadratic interpolation around the strongest low peak
  tracks pitch in 18 windows. With the resting frequency held fixed,
  a robust least-squares fit estimates two exponential relaxations.
  Treat the early kick estimate and the last snare windows with care.
  The kick has scarcely made one cycle, and a ringing hoop can outlive
  the head.
- The strike report gives the cross-correlation lag of the first 5 ms,
  the peak over RMS in the first 31 ms and the peak of each channel
  below 790 Hz in the first 20 ms. Positive lag means the left channel
  arrives later. The short stick pulse on a ride and the wave travelling
  across a crash have quite different time scales.
- For a snare, the shell figure is the ratio of side to mid energy
  between 250 and 600 Hz over 0–8, 8–37, 37–96 and 96–222 ms. The
  initial pressure wave is much narrower than the returning sound.
  For the wires, take the power between 2.9 and 15 kHz and divide its
  fast envelope by its slow one. The modulation figure is the amplitude
  of the head frequency in that ratio over 6–65 and 60–210 ms, in dB
  relative to unity. It reveals an audible pitch in the rattle if too
  many wires rebound together. The early median at the loudest layer
  is −19 dB on the shallow snare and −13 dB on the deeper one.
- For plate motion the tool follows RMS in five bands from 350 Hz to
  18 kHz. It takes 8 ms steps from 63 to 1070 ms and subtracts a
  quadratic trend in dB. It reports the 90th minus 10th percentile
  and the strongest remaining modulation frequency. Fast beating and
  slower rocking can exchange places between takes.
- For the open hat and foot splash, the ring times measure how long
  the amplitude takes to fall by a factor of e in each narrow band.
  Fit a Theil–Sen slope to the median dB levels in seven windows from
  150 to 2910 ms. The 450 Hz pair takes about 1.17 s on a hard open
  stroke. The 626 Hz pair takes about 1.53 s on a soft stroke. The
  398 Hz ring after a foot splash outlasts the measurement interval,
  so its slope is less certain. Repeat the fit on the plug-in output
  with `listen.py --keys 24 46`.

`pressure.py` fits the signed low-frequency part of an attack. For a
head or the cowbell it averages the two microphones and takes the median across
strikes. It filters that common pressure in both time directions before
decimating. The trial modes share an integrated pitch trajectory. Their
different sensitivities to tension, travel times and losses let two
arrivals at the same resting frequency start in different phases.
Weighted least squares solves for both quadratures of every mode
together. A ridge penalty limits cancellation between close neighbours.

The pressure report gives gain and phase in radians for these trial
modes. At the loudest layer, correlations with the fitted low-pass
pressure are 0.978 and 0.969 for the beaters, 0.941 and 0.881 for the
snares, and 0.949 and 0.993 for floor and rack. For the bare snare heads
the fit extends to 1100 Hz over the first 119 ms on the shallow drum
and 127 ms on the deep one. It follows both the first pressure wave
and the extra travel of the unloaded head. The correlations there are
0.992 and 0.958. These are in-sample
diagnostics for the low modes only. The playable instrument interpolates
the launch over velocity and adds the stick, wires, radiation and room.
Use the actual plug-in for the listening test.

For the hat the same fit follows the stand and rims below 875 Hz,
starting when the tip reaches the metal. Compare a closed stroke, the
seven numbered positions and the open cymbals. At the lighter forces a
626 Hz mode becomes clear as the foot comes up. On a harder stroke it
starts in nearly the opposite phase. The strong open stroke favours the
slower rim motion near 450 Hz. The model interpolates the launch and
losses continuously. The recordings give no pedal positions in mm.

For a ride bow or bell, the same tool fits the bend underneath the
much shorter stick pulse. The right microphone hears the pressure first.
The fit uses its first 3.4 ms below 2230 Hz, aligned one frame before
the onset threshold. The rate of rotation falls as the bending wave
spreads. The fitted parameters are amplitude, final frequency, extra
cycles as the wave spreads, damping time and the time to accumulate half
those extra cycles. The short interval constrains the first three more
strongly than the last two. The instrument shares values across forces
and shortens the damping time where the slower modes take over.

## Comparing performances

`listen.py` uses a temporary host home and the factory sound. The
reference rotates takes within the selected layer. Each cut has been
peak-normalised, so the reference applies a chosen playing level per
technique times velocity raised to 1.32. A closing foot or a hand on
a crash damps a playing take with a 12 ms time constant. Those playback
choices make a reference performance possible. They do not recover the
original forces or room level.

| Selection | What to listen for |
|---|---|
| `--phrases` | `pocket` at 93 bpm, with ghosts and a hat opening into a backbeat. `canter` at 143 bpm, with swung rides, a triplet fill and a caught crash. |
| `--studies` | `bright` and `dark` move between ride bow and bell. `footwork` switches between sticks and pedal. `openings` lifts the foot twice. `shallow` and `deep` put a flam, ghosts and a roll on each snare. `grips` catches five cymbals by hand. |
| `--keys` | A three-second excerpt per velocity. For example, `k46-v124` is an open hat at 0.98. |

For `openings` the reference plays the closed stroke, each successive
semi-open layer and the open stroke at 0.32, then at 0.86. Cairn plays
key 26 throughout. Pedal automation moves in eighths of the range, with
the middle position at the factory 48%.

For `grips` the reference uses the single recorded `Choke_F` take of
each piece without a fade. Cairn plays the dark ride edge, two crashes
and both chinas at 0.94, then catches each at 0.58 after 83 ms. The
recorded swells and hand timings vary. Listen for the notes that carry
through the catch and the rate at which the wash dies away.

Each comparison saves the reference and the model as separate stereo
float WAV files at their measured levels. The 24-bit `-ab.wav` matches
their RMS, tapers the last 30 ms of each excerpt and plays the reference
first with half a second of silence before Cairn. Reference audio stays
under the source licence. Keep these clips out of exports.

The console gives peaks and RMS in dBFS. For a performance the band
difference is Cairn minus the reference in dB, averaged over the whole
passage with 4096-frame Welch windows. For a single strike it compares
the peak-normalised model with the median of the peak-normalised takes.
The band comparison there covers the first 100 ms. A large bass delta
on a hat can be stand noise or background rumble. Listen at matched
level and check the actual levels before adjusting a mode.
