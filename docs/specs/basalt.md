# Basalt

[Basalt](../../plugins/basalt/script/basalt.cpp) is a stereo amplifier and
a cabinet with two microphones. Start with **Warm valves** on a pickup,
**Suitcase** on [Firefly](firefly.md) or **Fingernail** on
[Strata](strata.md). Turn up Drive for preamp distortion or Power to
overload the output pair. Raise Tight if bass notes obscure a chord.
The needle reads the available supply voltage. PK shows the output peak.

## Place a pair

Use **Line** to run a signal straight into the cabinet. **Head** in the
listening strip taps the output before the cabinet. **Dry** gives unity
at the same processing delay even if Output is turned down. Click the
drawing to give it keyboard focus.

| Gesture | Result |
| --- | --- |
| Click above or below the centre line | Place mic A or B. The two halves are mirrors of the same cone. |
| Drag a capsule | Left and right change the distance on a logarithmic scale. Move away from the axis to approach the surround. Ctrl locks to the first axis of motion. |
| Drag a mic body or turn the wheel over a mic | Aim it. Positive angles face inwards. Alt-drag the capsule for the same adjustment. |
| Arrows, Alt-arrows, Tab | Move the selected mic, change its angle, select the other mic. |
| Shift | Move in smaller steps. Bypass the centre detent on a fader. |
| A, B, D | Solo either mic or hear dry. Repeat to hear the pair. |
| L, I | Align the arrivals, reverse mic B's polarity. |
| P or click the graph | Pin the current white curve in violet. Repeat to clear. |
| Click a value, type, Enter | Set the value. The drawing uses centimetres. Patches use metres. Tab steps through fields. |
| Double-click | Restore a control, a whole mic position at the capsule, or the angle at the body. |
| H, Escape | Open the guide, cancel an entry or close the guide. |

**Blend** is a voltage crossfade. At its midpoint and full positive
**Spread**, the left input comes through mic A of the left cabinet and
the right input through B of the right cabinet. At the other extreme the
assignments swap. A mono input sent to both sides can therefore have two
different colours. On a mono bus Spread does nothing.

The graph starts at the speaker terminals before the source resistance.
It includes the microphones and the filter at each fractional delay. White
shows the mono sum for a common input, before Output. The separate curves
show magnitude, so polarity reversal changes just the sum. The small scope
compares both mics on the left cabinet, including polarity. Its signed
readout uses 512 samples taken at 12 kHz.

## Head

The [valve law](../../plugins/basalt/script/amplifier.h) has unit slope
at rest. For the rail *r* of the current half cycle, let
`u = x / (1.5 r)`. Voltage tends towards the rail as

```
r u (1 + 0.5 / (1 + u²)) / √(1 + u²)
```

At each step integrate this law over all convex combinations of three
successive inputs with uniform weight on the triangle of coefficients.
The result is twice the second divided difference of

```
G(x) = 0.75 r² x (√(1 + u²) − 1).
```

On a single branch, use the divided differences of the square root.
Its first difference reduces to a quotient of sums. The product rule
applied twice to its square gives its second difference with another sum
in the denominator. Across zero use symmetry to put the most distant
arguments on the outside. This also works with two equal inputs. The
linear limit is the average of all three inputs, with a one-sample delay.

Bias changes the two rails independently. Overload charges a blocking
capacitor with a 0.62 ms attack and 38 ms recovery. Twin and Stack add
successive stages. Unused stages keep the linear limit and the delay.
The three tone controls precede the symmetric power pair. Both channels
draw on the same supply, with a 9 ms attack and 126 ms recovery.

| Head processing | Reported samples |
| --- | ---: |
| Project rate, all factory sounds | 4 |
| 2× | 67 |
| 4× | 73 |
| 8× | 75 |

The higher rates apply to the head. The cabinet always runs at the
project rate. For sustained notes under heavy clipping, harmonics above
Nyquist can still fold into the audible range. In the
[48 kHz test](../../plugins/stock/response/basalt.py) a 1070 Hz sine at
−8 dBFS drives Stack with Drive at 19 dB, Power at 6 dB, Bias at 23%
and Sag at zero. The nonharmonic power in the mic mix is 56.6 dB below
total power at project rate and 71.8 dB below at 4×.

## Cabinet

[The driver](../../plugins/basalt/script/motor.h) solves the electrical
and mechanical state together. In normalized units mode *j* has
velocity `vⱼ = freeⱼ + bⱼ i` at the current sample, with *i* the voice
coil current. Its returned voltage is `kⱼ vⱼ`. Substitute all seven
equations into the trapezoidal step for the coil and divide once.

```
i = (state + g (R x − Σ kⱼ freeⱼ)) / (1 + g (R + Σ kⱼ bⱼ))
```

Brake reduces *R* so that the motion pushes back harder against the
source. The piston acceleration and six signed resonant contributions
drive four concentric rings. Breakup changes the relative strength of the
bending modes. The four sizes are original voicings with nominal
diameters. They have no measured impulse files.

[Each microphone](../../plugins/basalt/script/air.h) sums 32 paths.
A ray carries its share of radiating area divided by distance, times the
directional response of the capsule. Dividing by the total area weighted
by inverse distance removes the gross level change when pulling back.
Delay follows the path length at 343 m/s. Align delays the earlier
area-weighted mean arrival to meet the later one. Different ring weights
can still put peaks at different times. Acoustic travel remains part of
the effect. A mic move fades between fixed sets of paths over 6 ms.

[Processor tests](../../plugins/basalt/tests/cabinet.cpp) compare both
complex [display curves](../../plugins/basalt/script/response.h) with
impulses through the built processor, including phase on either side of a
cancellation. They also exercise moving controls, interrupted solo fades
and the integrated valve at unequal and coincident inputs. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.
