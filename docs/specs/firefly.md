# Firefly

Firefly plays three electric keyboards. The action determines what moves
when a key goes down, how that motion makes a voltage and what stops it
when the key comes up. The [script](../../plugins/firefly/script/firefly.cpp)
synthesizes the whole sound, including the contacts. It has 32 voices,
outputs mono or stereo and runs at the host rate with zero latency.

## From the key to the pickup

Each free vibration has two coordinates, displacement and velocity divided
by angular speed. They rotate together and shrink by an exponential loss.
On a reed, the distance unit is a pickup gap. The pickup sees both coordinates
as the damper closes. That matters on a hard strike, where the fundamental
can get louder as the reed swings less.

**Struck Reed.** A hammer starts the tongue near rest position at speed.
The tip sweeps across a charged slot. A rounded lip at distance `z` presents
an area `L(z) = F + 0.05 F³`, where `F = 1 / (1 + z²)`. The second lip is
wider and set back. The capacitance is proportional to
`L(z) + r L((z − 1.48) / 1.88)`. The pickup draws current in proportion to
the time derivative of this capacitance. Crossing a lip reverses the current
before the tip turns round. A weak, faster bending mode roughens the attack.
The slot, the small pitch rise as the tip slows, and the electrical load
give the bass its growl.

**Plucked Reed.** A pad pulls the tongue away from the coil. It takes
roughly 2.5 to 4 ms to let go. The tongue starts at full displacement
with zero speed. The coil reads a changing flux, with voltage proportional
to `v (1 + β y) / (1 + y²)` for speed `v` and displacement `y`. The field
gradient `β` near 1.38 accounts for the strong even harmonics. They retreat
quickly as the movement dies away. A lower electrical cutoff softens the
pad's snap.

**Electric Grand.** A felt hammer drives short, stiff strings. For a
fundamental `f`, mode `n` rings at `n f √((1 + B n²) / (1 + B))`.
The strike point puts notches in the series. A longer contact on soft
strokes suppresses short waves. The pressure pickup at the bridge also
hears the first arriving crest and the recoil of the wound strings.
Above the single-string bass, a pair has a prompt motion and a more
lightly loaded motion at a slightly different pitch. Their interference
produces beats and a second stage of decay. Up to 44 partials and eight
companions fit in a voice. Modes above the useful bandwidth are left out
and spent modes retire during the note.

## Playing and damping

Touch maps velocity to the strength of a stroke. Pickup varies the gap
or the hard front of the pressure wave. Wear gives each key a repeatable
variation in tuning, alignment and decay, plus a smaller variation between
strokes. Ring scales the decay before damping. These settings and the
mechanism belong to the note at key-down. Each mechanism keeps its own
electrical load, so changing keyboards leaves ringing notes connected to
their original pickup.

The sustain pedal holds the action clear. The panel latch can also hold
it clear, or catch a partially damped note. Repeating a key on the same
channel seats the earlier stroke quickly, even under the pedal. The
landing excites a short vibration of the pad or felt, key bed and rail.
Its strength depends on the remaining motion and, for a reed, the tip
position at contact. Action sets the level of both the attack and the
return. Release sets a nominal damping time, scaled by register and type
of damper. A stolen voice leaves a short, tapered reversal of its last
movement on its pickup bus.

The 73 keys in the editor respond to dragging across them. A stroke near
the front is louder. Key lights follow the remaining motion. Pitch bend,
per-note tuning, volume, pan, vibrato and pressure reach playing notes.
Control ticks and the seeded sequence of strokes are independent of host
block size.

## Amplifier

Tone tilts the signal around 710 Hz. Drive pushes a biased transistor
stage into asymmetric compression. The stage averages `x / √(1 + x²)`
along the straight line between consecutive input voltages. Taking the
difference of the two square roots in rationalized form keeps the result
well defined even when the voltages coincide. An output capacitor removes
the bias.

Two light-sensitive gains follow the tremolo lamp with a 6 ms lag. Width
spreads the keys and separates the two lamp phases, from a common pulse
to alternate swells. The jewels follow the two gains and the needle reads
the higher channel peak after Volume.

## Recordings and fit

The three titles come from *Greg Sullivan's E-Pianos* by
[Greg Sullivan](http://www.sullivang.net/), mapped to SFZ by kinwie under
[Creative Commons Attribution 3.0 Unported](https://creativecommons.org/licenses/by/3.0/).

| Source title | Distinct recordings |
|---|---|
| Wurlitzer EP200 Electric Piano v1.1 | 42 strikes |
| Hohner Pianet T (type 2) v1.3 | 33 plucks and 16 pad returns |
| Yamaha CP80 Electric Grand Piano v1.3 | 81 strikes |

The [fit tools](../../plugins/firefly/fit/README.md) measure the mono
44.1 kHz recordings. The [action](../../plugins/firefly/script/action.h)
uses smooth curves across the keyboard. No recording, impulse response or
stored spectrum ships with it. The script and fit tools are original MIT
code.

At the loudest recorded layer, struck travel falls from about 6.1 gaps
at key 41 to 3.3 at 61 and 1 at 79. Plucked travel falls from about 3.5
at 29 to 1.1 at 61 and 0.16 at 85. The grand's stiffness falls from
0.00128 at 27 to 0.00022 at 42, then rises to 0.00039 at 60 and 0.00745
at 97. Its stretched tuning runs from about 16 cents flat at 27 to 40
cents sharp at 107.

The following are median absolute differences between the instrument and
distinct attacks at their recorded keys and the midpoints of their velocity
layers. Both signals start at 7% of peak. Centroid uses 15 to 190 ms.
Levels are relative to the RMS from 35 to 160 ms. Attack uses the first
12 ms. The two later windows cover 380 to 630 ms and 950 to 1200 ms.

| Mechanism | Pitch, cents | Centroid, semitones | Attack, dB | 0.5 s, dB | 1.1 s, dB |
|---|---:|---:|---:|---:|---:|
| Struck Reed | 3.87 | 0.67 | 0.46 | 0.34 | 0.64 |
| Plucked Reed | 1.87 | 0.34 | 1.19 | 0.34 | 0.85 |
| Electric Grand | 1.57 | 0.58 | 0.50 | 0.81 | 1.69 |

On a syncopated passage with moving bass, chords and a single-note run,
the energy centroid in Hz is 568 for the recordings and 543 for the
struck model, 323 and 310 for the plucked pair, and 305 and 313 for the
grand. The recordings have about 0.6 to 1.7 dB more crest factor. Their
individual levels and mapped velocity layers give only a guide to the
dynamic response. Firefly varies the stroke continuously. The largest
decay differences are in the high register, where individual unisons beat
at different times and the recordings sometimes end early.

The [response check](../../plugins/stock/response/firefly.py) measures
harmonic balance over velocity and time, string stretch, pedalling,
expression and the stereo pulse through the built plug-in. It plays a
ten-note chord at full velocity on every factory patch to check headroom.
