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

## Head and timing

**Every setting reports one sample of latency.** Dry and Line into Head
are exact copies one sample later. The default Pair also starts responding
then. The speaker and microphones shape the attack, so its peak can come
later. At 48 kHz a 0.125 impulse through Warm valves peaks at sample 8,
counting the input as sample 0.

The [amp](../../plugins/basalt/script/amplifier.h) spends that sample on
a centred measurement of voltage and motion. At each project frame the
neighbours give a slope `(next − previous) / 2`. Both coordinates pass
through matching filters. Every grid uses their joint size to work out
how much headroom remains. Only the voltage reaches the speaker.

For a sine at angular frequency *w*, the mean of the neighbours is the
centre voltage times `cos(w)`. A running cross product divided by running
energy estimates this ratio. It adjusts the width of the slope measurement
on fast notes and fades out the asymmetric term as the second harmonic
approaches Nyquist. With voltage *u* and scaled slope *v* at the grid,
both see gain `g = 1 / √(1 + u² + v²)`. A steep zero crossing spends more
swing on motion and changes gain less abruptly. Bias multiplies both
coordinates by `1 − bias × u × g`.

On a high chord the instantaneous load can dip every time two notes
beat against each other. This can reopen a grid many times a second.
For fast motion each stage also estimates the upper swing of the load
`u² + v²` from its mean plus 2.8 standard deviations. Both moments use
two successive 2.8 ms averages. Blend towards the larger of this estimate
and the instantaneous load. A sustained sine with a constant load needs
no reserve. An attack can always consume the full instantaneous swing.

Overload charges the coupling capacitor. Its time constant runs from
38 ms at rest towards 0.62 ms under heavy drive. Twin and Stack add
successive stages. The three tone controls precede the symmetric power
pair. Both channels draw on one supply, with a 9 ms attack and 126 ms
recovery. A mono guitar feeding a stereo track runs one amp and cabinet
until the inputs differ. Both microphone histories stay current.

All factory sounds use the project rate. At 2×, 4× and 8× the circuit
takes finer steps between adjacent voltage and motion measurements.
The trapezoidal mean of the output over this interval plus half the
endpoint change reproduces a ramp at its later endpoint. Changing rate
keeps the circuit state and the same latency. The cabinet always runs at
the project rate.

Strong drive can still fold harmonics into the audible range. In the
[48 kHz test](../../plugins/stock/response/basalt.py) a 1070 Hz sine at
−8 dBFS drives Stack with Drive at 19 dB, Power at 6 dB, Bias at 23%
and Sag at zero. Nonharmonic power in the mic mix is 82 dB below total
power at project rate and about 94 dB below at 4×. A second test drives
pairs of high notes and measures energy outside the set of frequencies
made by adding and subtracting multiples of the two pitches.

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
Delay follows the path length at 343 m/s. Align matches the area-weighted
mean arrival times. Then, with Align either on or off, subtract the
earliest arrival from every path. This keeps the phase differences within
and between microphones. With Align off a distant mic can still sound
later than its partner, even when soloed.

Each path contributes four fractional delay weights. Paths that use the
same frame share a set of weights for the four rings. A mic move fades
between two fixed sets over 6 ms. The [display](../../plugins/basalt/script/response.h)
sums the individual paths independently. [Processor tests](../../plugins/basalt/tests/cabinet.cpp)
compare both complex curves with impulses through the processor, including
phase on either side of a cancellation. They also check the first audible
frame and the transition from a mono input to stereo. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.
