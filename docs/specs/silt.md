# Silt

[Silt](../../plugins/silt/script/silt.cpp) adds the change in spring force
to delayed dry audio. At zero Mix or in Dry the path is exact. In Mid the
change has equal channels. In Side they are opposites. Change includes Mix
and Trim so adding it to Dry reconstructs Mix. All three taps share a delay.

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

## Between samples

At project rate [the correction](../../plugins/silt/script/projection.h)
works on crossings only. Assume that the signed gap to a stop is linear
between frames. When the endpoints *a* and *b* have different signs the
stop is crossed at `t = a / (a − b)`. Linear interpolation of the clipped
endpoints misses a triangle of height `|a − b| × t × (1 − t)`. An upper
stop adds this triangle, a lower one subtracts it.

Project each triangle onto integer translates of a centred quintic
B-spline. If *F* is a second primitive of the spline, the weight at
offset *k* from the interval start, before scaling by the gap difference
and sign, is

```
(1 − t) F(k) + t F(k − 1) − F(k − t)
```

Take *F* as the sixth difference of `max(x + 3, 0)^7 / 5040`. Only six
weights survive. The implementation mirrors the two halves to avoid
cancellation between large powers.

Projecting a straight interpolant with this kernel gives the centred
stencil `[1, 120, 1191, 2416, 1191, 120, 1] / 5040`. Invert its real,
positive frequency response on 512 equally spaced bins. Keep the central
27 coefficients of the inverse transform and normalize their sum to one.
Apply this symmetric filter only to the sum of triangle contributions.
The three frames of support and thirteen of inverse filtering cost
sixteen frames at project rate. The optional higher rates use that same
delay at the selected rate plus the linear-phase converters' delay.

This approximation can raise high frequencies and produce peaks above a
static stop. At 48 kHz, 15% Hardness and driven peak 2, the
[response measurement](../../plugins/stock/response/silt.py) compares the
stationary model to simple sample clamps. It removes all harmonics below
Nyquist over whole periods at the spring level.

| Sine | Residual with clamps | Residual with correction | Change in RMS |
| --- | ---: | ---: | ---: |
| 3410 Hz | −39.9 dB | −64.4 dB | +0.15 dB |
| 4700 Hz | −35.0 dB | −62.3 dB | +0.28 dB |
| 6500 Hz | −26.5 dB | −47.2 dB | +0.53 dB |

A harmonic just beyond Nyquist can still fold almost in full. For example
the third harmonic of 8100 Hz lands at 23700 Hz. Oversampling is optional
and off in every patch.

## Reading the plot

The curves use the third excursion of a 60 Hz triangle through the
springs, at the current temperature, Drive, Recover and Trim. The axes
are signed linear amplitudes. The dotted diagonal shows unity. The live
points include both shelves, the correction and the DC blocker, before
Mix. Hold freezes the points. The spring load bars show recent peaks of
force relative to each stop, before averaging the springs.
