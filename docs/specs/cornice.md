# Cornice

[Cornice](../../plugins/cornice/script/cornice.cpp) rounds the tops of
waveforms at the end of a mix. Drive feeds the bend. Ceiling sets the
maximum sample level. Shoulder sets how far below it the bend starts.
A narrow shoulder leaves more of a drum hit on the straight line. A
wider one starts rounding sooner. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

**Lookahead** starts at **Off**. The first input can sound on the first
output sample, even if the host sends only one frame. Choose **200 smp**
to let Cornice work on both sides of a peak. This adds 200 samples of
latency at every rate, about 4.17 ms at 48 kHz. Switching restarts the
plug-in so the host can update delay compensation. A patch without a
`lookahead` key uses Off.

Both paths work at the project rate. Each channel keeps its own history.
A hit on one side leaves the other alone. Identical and opposite channels
retain their symmetry.

## Read the peaks

The left side draws output level against input level. The dots continue
the straight line past the joint. Drag the line for Drive, the violet
joint for Shoulder or the blue horizon for Ceiling.

The right side shows about half a second of audio. Each column holds the
highest absolute sample across both channels in about 2.5 ms. Amber is
the input after Drive, blue is the output and the band between them is
what came off the peak. The two traces line up after the processing delay.
The numbers compare maxima over the visible span. Point at a column to
read just that interval. Hold and drag to inspect a frozen picture while
the sound continues. The three host meters report the last complete
interval. All these levels are sample peaks.

Press **L** to switch Lookahead. Drag or scroll the three level controls.
Hold Shift for fine moves. Double-click a level to reset it. Click a value
or use **D**, **C** or **S** to focus it, then type a number. Enter accepts
and Escape cancels. Tab and Shift-Tab move the focus. The arrows nudge,
Page Up and Page Down take larger steps and Home restores the default.

## The shoulder

For positive driven input `x`, let `C` be the ceiling in linear units,
`J` the joint, and `h = C - J`. Up to `J`, the
[curve](../../plugins/cornice/script/shoulder.h) returns `x` exactly.
Above it, a right triangle has legs `x - J` and `h`. The horizontal
projection of its unit hypotenuse gives the fraction of headroom used.

```text
z = (x - J) / h
y = J + h z / sqrt(1 + z²)
```

The slope starts at one with zero curvature and falls towards zero
without changing sign. The negative half is an odd reflection.
The plot shows this nominal curve. Both paths leave space for crests
between samples. With Lookahead off, the bend can move down a little
to leave room to change direction, even on a steady loud signal.

Evaluating the curve only at the sample points folds high harmonics
back into the mix. Cornice can integrate the curve over a line between
two input values. Above the joint this uses the length of the
hypotenuse. Taking the difference of its squares over the sum of its
lengths keeps nearly equal inputs stable.

A sequence of equal positive pairs alternating with equal negative
pairs describes a sine at a quarter of the sample rate. Its crests
reach `sqrt(2)` times the sample magnitude. Both samples can sit below
the joint while the crest exceeds the ceiling.

## Lookahead off

The [live path](../../plugins/cornice/script/live.h) can change only
the sample it is about to emit. It keeps a short way to reach silence
from every sample it has already sent. This is what lets it protect a
crest that started in the past.

### Shaping the current sample

The [integrator](../../plugins/cornice/script/facet.h) uses the last
two chords. The area missing between the diagonal and the bend sets how
much of the integral to use. Repeated bends extend the measurement over
47 samples. This keeps the phase of a driven note from changing at each
zero crossing. A straight stretch passes sample for sample at unity Drive
when no crest needs protection.

For a steady sine, `x[n] + x[n−2] = 2 cos(w) x[n−1]`. A short least
squares fit gives the coefficient and an error estimate. When this
prediction holds, the [harmonic curve](../../plugins/cornice/script/harmonic.h)
can recover the amplitude from the last two samples. It bends the
amplitude once and uses an odd polynomial to restore harmonics.
Each successive term adds at most one new odd partial. Its weight
fades to zero before that partial reaches Nyquist. Near DC and Nyquist
the two samples carry less independent information, so the fit needs
smaller errors. A narrow shoulder can leave a high note below the joint
even when the peak check needs a good estimate of its next half-cycle.
In that case the fit can predict the note while leaving its amplitude
alone. On chords and attacks the integrator usually takes the whole signal.

If the pitch changes abruptly, the first few new samples can raise the
last crest of the old note. Cornice blends in the end of the predicted
path while the fit catches up. A partial close to Nyquist can keep
adding to that crest from much farther away. The
[band-edge filter](../../plugins/cornice/script/edge.h) tracks this
alternation after the last bend, which can generate a third harmonic
even if the input has none. It blends consecutive samples where the
alternation builds up. This can soften the very top of a driven sound.

### Keeping a safe continuation

The [peak check](../../plugins/cornice/script/shelter.h) tries a path
of twelve points, the current sample and eleven predictions tapering
to silence. The predictions use only inputs seen so far. For every
window the past contributes a fixed number. The rest is a dot product
with the proposed path. Every sample and both signs of every filtered
value have a ceiling. These linear bounds cover three reconstructions.

- Five phases of a 32-tap Kaiser window (β = 8.6) at 94% of Nyquist
  include the host's four quarter-sample positions.
- Three intervening phases of a raw 12-tap Hann window retain the
  small rise in its DC gain.
- Four phases of [Meridian's meter](../../plugins/common/script/loudness.h)
  include the sample itself. At a local maximum of the magnitudes, the
  rise to the vertex of the fitted parabola is at most one eighth of
  the absolute difference between the neighbours. Bounding the centre
  plus and minus one eighth of their signed difference covers that rise
  for either polarity.

Cornice rounds the proposed path away from the nearest boundaries.
If a bound still fails, the segment from the last safe path to the
proposal has a safe part. Each bound can shorten this same step. After
emitting the first point, Cornice shifts the other eleven left and
appends zero. That preserves every filtered value. The result is a
feasible starting point even if the next prediction is completely wrong.
Silence shortens the continuation. Two chords, one sample at the band
edge and the eleven remaining points give a maximum tail of 14 samples.

Quiet samples and smooth crests can use a shortcut. In one case a bound
on the level and the step between samples admits immediate silence.
In the other the steps shrink with the remaining headroom and a
half-cosine fade fits. The [processor tests](../../plugins/cornice/test/processor.cpp)
check both bounds against the actual taps at every truncation point.

The [reserve](../../plugins/cornice/script/reserve.h) leaves extra space
for longer filters. At a fixed Ceiling the peak check works in units of
`C (1 − m)`, where the reserve fraction `m` changes by a factor of at
most 1.1 per sample in either direction. For a window centred on a sample
with reserve `m`, applying the varying scale costs at most
`m Σ |h[i]| (1.1^|i−24| − 1)` beyond the constant-scale bound `1 − m`.
The sum is below one for each protected row of taps `h`.

## Lookahead of 200 samples

Where a chord crosses the bend, Cornice takes the mean on part of each
adjacent chord. The correction for a straight chord fades out as more
area goes into the bend. A symmetric tenth difference softens the very
highest frequencies in that region.

The [detector](../../plugins/cornice/script/ridge.h) and audio run at
the project rate. Windowed derivatives of sinc estimate the slope and
curvature at each sample. The nearest 31 samples on either side have
individual weights. Farther out, sinc changes sign at each sample
while the size of its lobes changes slowly. Overlapping triangular
windows sum alternating samples out to 175 places in each direction.
They preserve the sign of the distant contribution. At a phase reversal
hundreds of small contributions can reinforce the same crest.

A quintic matches the values, slopes and curvatures at both ends of
an interval. Two shorter windows estimate how much the slopes change
when the outer lobes contribute less. To estimate the effect of a
wider window Cornice compares the signed sums on opposite flanks.
The distant lobes have weights close to `1 / distance`. Doubling the
reach can add about `log(2) / π` times the difference between the
flanks when their contributions keep reinforcing one another.

Cornice checks that the shorter window loses height in the expected
direction. A fourth difference of the alternating component picks up
an abrupt stop or reversal. When the signal dips to zero at a reversal,
the two nearest samples give little indication of the size of the crest.

To catch this, Cornice compares six groups 44 samples apart. For
three consecutive measurements `a`, `b` and `c` of a steady sine,
`b² - ac` stays constant as the phase rotates. A change across the
six groups signals a possible transition. Cornice measures it after
the shoulder and before any crest corrections. It can start a small
correction as the reversal enters the farthest group. Once nearer
groups agree on the direction, the smallest signed difference across
four pairs of outer groups estimates how much the flanks contribute
in that direction.

The largest estimate in each direction and a margin for fast changes
give an allowance that falls to zero at the samples. The control points
screen out small peaks. Near the ceiling a bounded Newton search on the
derivative locates a possible crest. There is no higher-rate audio stream.

The fractional position steers a four-sample quadratic correction.
For a large, steep crest, the samples reinforcing it share the work.
The more the estimates disagree, the wider this correction can reach,
up to 22 samples. Changes update the surrounding derivatives.

Rolling off the highest frequencies can make a crest taller, even
exactly at a sample. Thirteen samples later Cornice checks edited
intervals and other likely peaks under three more reconstructions.

- A fixed 32-tap Blackman window covers a sinc with a cutoff at 94%
  of Nyquist. Its arc starts a quarter sample before the window centre
  and ends three quarters after it. This includes a meter that starts
  at the centre and advances three times by a quarter sample.
- A 12-tap Hann window at full bandwidth checks what happens when
  only the closest neighbours contribute. Its raw weights sum to
  about 1.0009 halfway between samples. Cornice allows for this small
  rise as the input moves. On a constant it preserves the shoulder
  exactly, so a meter with those weights can read up to 0.008 dB high.
- A 160-tap Blackman window with a cutoff at 95.6% of Nyquist models
  a steeper transition. Smaller groups track the alternating component
  near the cutoff. The difference in height and slope from the full
  bandwidth estimate allows for changes in the exact cutoff.

Each check includes the ends of its arc. The last corrections can
only move samples towards zero, so they cannot lift a neighbouring
sample of opposite sign. Cornice rechecks at full bandwidth through
the last sample it moved. This includes the return from a reversal.
Only the corrections enter the signal path.

The delay is 200 samples at every rate. Up to five more samples can
follow the last input. Crest corrections taper to zero at a zero
crossing. A smooth projection keeps each change within the remaining
headroom. Lowering Ceiling also maps samples already in flight into
the new range.

## What the ceiling covers

The sample bound applies to both paths, including while Ceiling moves.
Lowering it cannot change earlier output. With Lookahead off and a fixed
Ceiling, the three reconstructions listed under
[Keeping a safe continuation](#keeping-a-safe-continuation) stay within
the bound when the tail plays out. A different filter, an abrupt edit
to the output or a lossy codec can give a higher peak.

**The reconstructed peak is an estimate.** The
[processor check](../../plugins/cornice/test/processor.cpp) allows
0.03 dB above the ceiling on its impulses, sweeps, tones, attacks,
driven noise, bursts and phase reversals. It measures the output
independently with a raw 12-tap Hann at four phases, a 32-tap Kaiser
(β = 8.6) at 94% of Nyquist and a 208-tap Kaiser (β = 13) at 95.6%
of Nyquist. It also checks 16 phases at full bandwidth with a 256-tap
Blackman and a 512-tap Kaiser (β = 10).

Longer kernels can pick up contributions beyond the detector's reach.
For example, take 4096 samples alternating in sign with a phase
reversal every 1021 samples. These are the reconstructed peaks in dB
relative to Ceiling with **200 smp** selected, the three level controls
at their defaults and silence on both sides. Both Kaiser windows use
β = 10. All three use 16 phases.

| Input magnitude relative to Ceiling | 256-tap Blackman | 512-tap Kaiser | 1024-tap Kaiser |
|---|---:|---:|---:|
| 50% | −2.60 | −1.38 | +0.45 |
| 60% | −2.37 | −1.44 | −0.37 |
| 81% | −1.59 | −1.14 | −0.25 |

Leave headroom and check the delivered signal after sample-rate
conversion or encoding.
