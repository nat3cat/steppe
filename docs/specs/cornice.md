# Cornice

[Cornice](../../plugins/cornice/script/cornice.cpp) is a mastering soft
clipper. The [manual](../guides/manual.md#stock-plug-ins) describes the
controls. The [stock guarantees](stock-plugins.md#what-all-of-them-promise)
apply.

## One sample

Every input sample spends one frame in the plug-in, at every sample
rate and block size. When the right neighbour arrives, Cornice knows
both slopes at the centre. This lets it hear how much of a drum hit
crosses the bend and measure the amplitude of a high note even when
its crest falls between samples. All audio runs at the project rate.

Drive belongs to the incoming sample. Shoulder and Ceiling travel
with the centre. A lower requested ceiling also applies to the sample
in flight. Each channel keeps its own history. A hit on one side leaves
the other alone. Equal and opposite channels retain their symmetry.
Patches can still contain `lookahead`. Cornice ignores that key and
keeps the three level settings. They use the same one-sample path on
recall as on a fresh insert.

The editor records the highest absolute input after Drive and the highest
absolute output across the channels in each 2.5 ms interval. The two
measurements refer to the same source frames. Their difference in dB,
floored at zero, gives Removed. The host sees the last complete interval.
The editor compares maxima over the visible half-second or the selected
interval. Each dot pairs the two peaks of one interval, which can occur
at different times. The white line shows the nominal bend.

## From one hit to a sustained note

Let `C` be Ceiling in linear units, `J` the level one Shoulder below it
and `h = C − J`. The [curve](../../plugins/cornice/script/bloom.h)
returns the driven input `x` up to `J`. Above it the positive half is

```text
p = (x − J) / (1.5 h)
s = p / sqrt(1 + p²)
y = J + h s (1.5 − 0.5 s²)
```

The negative half is an odd reflection. The slope is
`(1 + p²)^(−5/2)`. It starts at one with zero curvature and falls
smoothly towards zero. No input level switches to a flat segment.

Evaluating the bend only at the sample points folds high harmonics back
into the mix. Cornice integrates the curve along the two straight lines
from the centre to its neighbours. Each line gets half the weight.
The deeper the bend, the more of this mean enters the output. On an
isolated hit a centre below the joint stays on the diagonal unless
a crest needs protection.

A second peak two or three samples away can confirm sustained drive.
A single sample or an adjacent pair cannot. A quick estimate of the
excess power leads a slower one on the attack. Together they move the
joint down and reduce the slope. A loud note keeps a rounded crest
even when its input is many times the ceiling.

A bass peak can drive the whole mix so far into a bend that the
cymbal on top of it disappears. Cornice splits the input into two
components that sum to the original and shares headroom between them
according to their recent RMS levels. When one dominates, each bends
mostly on its own. At similar levels the common bend takes more of the
mix. Sustained bright energy softens the top of a hit as it decays.
Widening Shoulder deepens that effect.

## A crest between samples

A quarter-rate sine can have two equal positive samples followed by
two equal negative ones. Its crest reaches `sqrt(2)` times the sample
magnitude. A narrow shoulder can miss the entire cycle.

For a sine, `left + right = 2 cos(w) centre`. A short least-squares
fit estimates the coefficient and its error. The other component of
the oscillation is `(right − left) / (2 sin(w))`. Together with the
centre it gives the amplitude. Near DC and Nyquist the estimate becomes
sensitive to small errors, so the fit needs stronger evidence there.

On a clear note the [harmonic curve](../../plugins/cornice/script/harmonic.h)
bends this amplitude once for the cycle. It shapes the third and fifth
harmonics separately and fades each out before it reaches Nyquist.
On attacks and chords the two adjacent lines usually carry the sound.
The [predictor](../../plugins/cornice/script/crest.h) blends the two
continuations as the fit improves. Switching abruptly between them can
lift a peak several samples back.

A partial near Nyquist can reinforce an earlier crest from much farther
away. The [band-edge filter](../../plugins/cornice/script/edge.h)
tracks alternating energy on both sides of the bend. It blends adjacent
samples where this energy builds up. This can soften the very top of
a driven sound.

A faint carrier can hide under a louder note until its first few cycles
have already lifted an earlier crest. When a crest has little headroom,
Cornice briefly filters the band edge before the peak check. It starts
earlier if the long alternating sum still remembers a previous carrier.
At full strength the filter has response
`(1 + r)(1 + z⁻¹) / (2(1 + r z⁻¹))` with `r = 0.84`. This leaves DC
unchanged and places a zero at Nyquist. The filter fades out as the
crest recedes into the past. It stops before the guard drains its tail.

## Keeping a safe continuation

The [peak check](../../plugins/cornice/script/shelter.h) proposes a path
of twelve points ending in silence. Only the first goes to the output.
One more input is known and the other ten are predictions. For each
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

On silence the colour filter fades out over 32 samples. One more
sample at the band edge and the remaining eleven points give a
maximum tail of 44 samples beyond the processing delay.

Quiet or smooth sections can skip the search. If the recent samples
are small enough, the sum of absolute taps admits immediate silence.
Otherwise Cornice can bound the sound so far followed by a half-cosine
fade. Each filtered value is a weighted pair of adjacent samples plus
a sum of second differences. Two geometric bounds on the differences
on either side of that pair make the check independent of the number
of taps. The [processor tests](../../plugins/cornice/test/processor.cpp)
verify both bounds at every phase and cut position.

A steady note can take a third shortcut. For all 49 samples in the
longest window, one fixed sine recurrence must fit the input divided by
its estimated amplitude. One fixed polynomial of that sine must also
fit the actual output in units of the current limit. A change of pitch
or timbre usually breaks one of these tests. Cornice then has the old
cycle and its fade available while it checks the new proposal.

The last two points set the radius of the sine. An error in the
recurrence contributes at most its size divided by `|sin(w)|` to
each earlier point. This rules out the shortcut near DC and Nyquist.
The processor tests propagate that error through the polynomial and
every filter. They bound the ideal cycle over pitch and phase by
checking a grid and bounding the second derivatives between points.
The response is linear in each harmonic weight, so checking the
corners covers intermediate shapes. The third partial needs extra
room near the top of its range. A filter that removes some of that
partial can raise a flattened crest.

The [reserve](../../plugins/cornice/script/reserve.h) leaves extra space
for longer filters. It keeps room for a sudden attack after quiet audio
and releases some of it when a wide shoulder rounds a predictable,
heavily driven crest. A change in pitch or a narrow shoulder can hold
more in reserve. At a fixed Ceiling the peak check works in units of
`C (1 − m)`, where the reserve fraction `m` changes by a factor of at
most 1.1 per sample in either direction. For a window centred on a sample
with reserve `m`, applying the varying scale costs at most
`m Σ |h[i]| (1.1^|i−24| − 1)` beyond the constant-scale bound `1 − m`.
The sum is below one for each protected row of taps `h`.

## What the ceiling covers

The sample bound applies while Ceiling moves. Lowering it cannot change
earlier output. At a fixed Ceiling, the three reconstructions above stay
within the bound when the tail plays out. The processor tests also check
longer filters against the ceiling on attacks, pitch changes, sweeps,
overload and phase reversals. Those checks are empirical. A different
filter, an abrupt edit to the output or a lossy codec can give a higher
peak.
