# Silt

[Silt](../../plugins/silt/script/silt.cpp) adds the change in spring force
to delayed dry audio. At zero Mix or in Dry the path is exact. In Mid the
change has equal channels. In Side they are opposites. Change includes Mix
and Trim so adding it to Dry reconstructs Mix. All three taps delay the
signal by one sample, at every rate.

## A spring can remember how it got here

The [material](../../plugins/silt/script/material.h) has twelve parallel
springs. They differ in the force at which one end starts sliding. Hardness
moves the stops towards their common mean, 0.88. Bias can shorten the
travel in either direction. The smallest positive and negative stops
bound the movement of the anchor. A small reversal after an overload can
then move the spring without returning its anchor to zero.

For load *x*, anchor *q* and stops *a* and *b*, the force is
`f = clamp(x − q, −a, b)`. The anchor for the next frame is
`clamp(x − f, −m, m) × exp(−dt / Relax)`, where *m* ranges from zero to
95% of the nearer stop. The memoryless case reduces to twelve simultaneous
clamps. Once the stops coincide, the static law is a single hard knee.
The spring force can include DC, particularly with Bias. The wet path has
a switchable 5 Hz DC blocker.

Heat scales the stops for the next frame. A stereo pair shares a thermal
reservoir driven by the greater absolute load. Mid and Side heat only from
the selected component. Attack takes 18 ms. Cooling takes 58 ms plus
2.8 times Relax. These are time constants.

The pre-emphasis shelf and the reciprocal shelf exchange pole and zero.
Drive goes on before the springs. Only the difference from dry runs through
the inverse gain and return shelf. A small signal reaching no stop from
rest therefore passes unchanged with the DC blocker and makeup off.

Recover predicts the fundamental of a sine with peak 0.25 under the static
law. For each half cycle with stop to driven amplitude ratio *u*, capped
at one, its gain is `2/π × (asin(u) + u √(1 − u²))`. Average the 24 gains
and return up to 24 dB of loss. This estimate is independent of program
level, temperature and anchor position.

## Spending one sample on contact

[The contact model](../../plugins/silt/script/projection.h) uses the loads
on both sides of the sample about to leave the plug-in. Call them *l* and
*r*. At the centre *x*, the slope is `(r − l) / 2` and the bend is
`x − (r + l) / 2`. Average the force over a uniform range of pressure on
either side of *x*, with half-width

```
w = 0.91 √(slope² + 2.25 bend²)
```

For a stop at distance *d*, the magnitude of the correction is
`max(0, w − d)² / (4w)`. Add it at the lower stop and subtract it at the
upper one. This spreads contact on a fast attack. At rest the correction
is zero. The actual excursion still sets the anchor. Spreading contact
cannot slide a spring past its stop.

## Fast notes

For a sine with angular frequency *ω*, the mean of the neighbours is
`x cos(ω)`. Estimate the cosine from a millisecond of running products.
When this relation predicts the motion well for several milliseconds
and the note is high enough, crossfade to a periodic estimate of the
force. The prediction error is measured relative to the squared sine of
the frequency. This helps distinguish two notes beating against each
other from one stable pitch.

Each spring travels down from one extreme with a displaced anchor and
back up with another. Estimate the anchor in each direction from the
travel limit and a quarter cycle of relaxation. Integrate the resulting
clipped cosine over each half cycle for DC and the first five harmonics.
The force has a slope of one between stops and zero outside them, so
integration by parts needs only the endpoints and the contact angles.
Each harmonic above the fundamental fades out between 78% of Nyquist and
Nyquist. This reduces folding without filtering the dry signal.

The fit takes one half of one spring per project sample. The two most
recent fits supply the coefficients. The present load and slope supply
the phase. When the amplitude changes too far for either fit, Silt
returns to the local force immediately. The physical anchors and heat
keep evolving throughout.

At the top of the band, even the third harmonic can fold down into the
midrange. For sustained fast motion with several pitches, estimate the
part of the change in force proportional to pressure. Divide the running
product of pressure and force change by the running squared pressure.
Multiply the current pressure by this gain and add back the slow shift
in rest position. A sharp hit that dies before the fit settles keeps
the local force throughout.

The [response tests](../../plugins/stock/response/silt.py) compare the
level and fundamental with an independently integrated cycle. At 48 kHz
with 15% Hardness, no Memory, Heat or Bias and driven peak 2, they check
that the residual after removing in-band harmonics falls below −110 dB
at 3410, 4700 and 6500 Hz. Separate tests cover pairs of high notes with
moving stops and the return to rest after a single hit. Broadband material
and changing loads can still produce aliases.

## Higher rates

All patches start at project rate. At 2×, 4× or 8× the springs and heat
reservoir take finer steps between successive loads. The interpolation
accounts for the shorter radius of a chord through a circular motion.
Undo that scaling on the change in force. Take its trapezoidal average
over the interval and add half the endpoint difference. This gives the
later endpoint exactly for a linear ramp. Changing the rate preserves the
anchors and the delay. [Processor tests](../../plugins/silt/tests/springs.cpp)
exercise rate and routing changes across block boundaries.

## Reading the plot

The curves use the third excursion of a 60 Hz triangle through the
springs, at the current temperature, Drive, Recover and Trim. The axes
are signed linear amplitudes. The dotted diagonal shows unity. The live
points include both shelves, the correction and the DC blocker, before
Mix. Hold freezes the points. Every 16 samples the spring load bars
compare the largest positive and negative loads with the current anchors
and stops. They fall with a 180 ms time constant.
