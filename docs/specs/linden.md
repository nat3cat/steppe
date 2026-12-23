# Linden

Linden models 88 keys, A0 to C8, on one of three acoustic pianos. A moving
hammer excites stiff strings. The strings share a bridge, a case and a room.
The microphones hear the action as well as the strings. Every sound starts
in the [instrument](../../plugins/linden/script/linden.cpp). It loads no
recordings or impulse responses and runs at the host rate without oversampling.
It reports zero latency. Hammer travel and the time a wave takes to reach the
bridge belong to the note.

| Frame | Action and sound |
|---|---|
| Grand | Long bass strings, closely tuned unisons, a hard centre to the felt and a wide microphone pair. The soft pedal moves the strike and reduces the contribution of the third string. |
| Old upright | Shorter strings, a more uneven scale, wider beats and a strong wooden key return. The old frame pulls the tenor sharp and the upper register flat. |
| Studio upright | A softer contact, a pronounced change of colour with force and a short wooden knock on quiet high notes. Both upright soft pedals shorten hammer travel. |

## The blow and the ring

Touch maps key velocity to hammer speed. Voicing changes how quickly the felt
compresses. At a given speed the felt pushes only under compression. In units
of incident speed and felt time the force is `max(z, 0)²`. The two directions of
travel on the wire set the load seen by the hammer. A delayed, reflected wave
from the tuning pin can bring the string back against the felt.

At the midpoint of each sample, the compression satisfies
`z + b max(z, 0)² = u` for the free travel `u` and a positive load `b`. When
`u > 0`, the solution `2u / (1 + √(1 + 4bu))` is well conditioned even for
a light touch. The hammer can leave the string and strike again. A smaller,
stiffer region supplies the short pulse at the centre of a hard blow.
The [contact and string model](../../plugins/linden/script/strings.h) computes
both forces as the note plays.

The [scale](../../plugins/linden/script/scale.h) interpolates physical quantities
between nine positions. For a tuned first partial `f₁`, partial `n` has frequency
`n f₁ √((1 + B n²) / (1 + B))`. Dividing by the first partial's stiffness factor
keeps A4 anchored when the wire changes. Stretch bends the tuning curve around
A4. Character sets the spread within each unison and the departures of the pins
from the curve. Those departures belong to a key across repeated blows.

The place of contact determines how strongly the force excites each bending
mode. The first motion of the unison drives the bridge efficiently and dies
quickly. Weaker combinations of string motion and the second plane of motion
of a single bass wire produce a slower tail. Slightly different frequencies
let those motions beat. A strong blow briefly increases tension. Pitch changes
move the speaking lengths while the soundboard stays in tune with the case.

The model keeps at most 96 partials per course and 176 modes per voice,
including the short lengths beyond the bridge and the flexural modes of the
board. It builds the scale to 14.5 kHz at nominal tuning. The speaking lengths
taper from 0.372 to 0.439 times the sample rate. A bend towards Nyquist adds
loss. Quiet modes retire only after contact ends.

## Dampers and pedals

Releasing a key starts the return of the action. A descending damper takes
energy out of the shorter waves first. Release sets the rate of loss near
the middle of the keyboard. MIDI keys 89 and above on the grand and studio
upright, and 86 and above on the old upright, have no dampers.
These strings can ring beyond a short test's five-second release window.
The response test follows them for ten seconds. The reported tail is
unbounded because a pedal can keep the dampers raised.

- Sustain lifts the whole rail. Damper loss varies with the cube of the
  remaining travel. Pressing the pedal again can catch a fading note. Energy
  already absorbed by the felt stays lost.
- Sostenuto catches the dampers of the keys held at the instant it goes
  down. Repeating a caught key leaves its damper up. New keys remain free.
  A held or caught key can keep a damper up after its own motion dies.
- A MIDI pedal moves the same mechanism as its on-screen control. CC64
  (Sustain) and CC67 (Soft) accept all 128 positions. CC66 (Sostenuto)
  catches at 64. The greater of the two positions wins, so either the
  controller or the drawing can hold the pedal down. Amber values show
  when the controller has moved farther. CC121 returns all three MIDI
  pedals without changing the drawing's settings.

The [shared bridge](../../plugins/linden/script/body.h) drives resonators at
the open string frequencies, including matching upper partials of lower keys.
A damper changes their loss without clearing their displacement. Sympathy
changes how much of that vibration reaches the microphones. The action has
its own key, shank, heel and pedal impacts. Turning Action down leaves the
force of the hammer on the wire intact.

## Soundboard and microphones

The fast part of the blow reaches the ribs and the short treble corner of
the board. The case scatters it over paths of unequal length. Only a small
fraction of the sustained vibration reaches those same paths, since a narrow
case resonance can otherwise give adjacent keys very different levels.
The bridge also drives four lossy paths through the plate.

The two microphones take different projections of the same modes. Distance
softens direct sound and changes the balance of the action and reflections.
Room mixes early reflections and an eight-line diffuse field. Width scales
the difference signal after both. At zero width the channels are identical.
Level trims the final pair. Strong boosts and dense chords can exceed full
scale.
Dragging either microphone adjusts both distance and spacing, and a double
click restores the pair. The keyboard plays more softly near the felt and
more firmly at the front of a key.

The frame, voicing, tuning and free decay are set when a hammer falls.
Changing them leaves existing string motion alone. The shared resonators
follow the current frame and tuning. The 64 voices share a short ring of
mirrored, fading sound for steals. A repeated blow lets the previous
motion die alongside it. Seeds, tuning updates and mode retirement follow
note and sample counts, independent of block boundaries.
The block and reset tests check repeatability. The
[response test](../../plugins/stock/response/linden.py) checks the acoustic
behaviour, including a silent key that rings in response to a later note.

## Measurements

The [fit tools](../../plugins/linden/fit/README.md) measure the same physical
keys at the same strengths on the recordings and on fresh instances at
48 kHz. Each probe aligns the attack and sums the power of the two channels.
The pitch search fits the spacing and stretch of several partials together,
so it can hear a bass note whose first partial hardly radiates.

These are median absolute differences across individual strikes with each
frame at its defaults. The centroids use 0–27 ms for the attack and 24–170 ms
for the tone. The level at 660–1020 ms is relative to the early tone of that
same strike. A difference in recording gain therefore cancels out.

| Frame | Strikes | Pitch, cents | Stiffness B | Attack centroid | Tone centroid | Level at 840 ms |
|---|---:|---:|---:|---:|---:|---:|
| Grand | 480 | 1.45 | 6.26% | 10.49% | 6.71% | 2.60 dB |
| Old upright | 77 | 7.10 | 8.59% | 9.42% | 7.40% | 2.63 dB |
| Studio upright | 69 | 2.20 | 5.71% | 11.50% | 7.53% | 2.88 dB |

These are fit measurements. At the top of the keyboard, too few partials
remain to determine stiffness reliably. The microphones also hear room noise
after the strings fade. The 90th percentile of the level difference at
1.8 seconds reaches 27.5 dB on the grand and 27.9 dB on the studio upright.
Linden leaves out that continuous background.

Comparisons by ear include quiet and loud single notes, broken chords,
a stride passage and a soft upright melody. For the passages the same score
also plays the nearest recorded keys and strengths with simple release fades.
The wooden impact and the changing beats in the treble are
particularly exposed on isolated notes. The old upright recordings have only
one strength per key. Its softer and harder responses come from the model.

## Recording credits

- [Salamander Grand Piano V3](https://archive.org/details/SalamanderGrandPianoV3)
  by Alexander Holm, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).
  The natural tuning gives 30 keys at 16 strengths. Separate key returns
  and pedal movements inform the action.
- [Old Piano FB](https://freepats.zenvoid.org/Piano/honky-tonk-piano.html),
  recorded by Piotr Barcz and assembled by Roberto for FreePats,
  [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).
  The fit uses the recorded keys within the 88-key range.
- [VS Chamber Orchestra 2 Community Edition](http://vis.versilstudios.net/vsco-community.html)
  by Sam Gossner and Simon Dalzell, sample cutting by Elan Hickler,
  [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).
  Simon Dalzell recorded the upright. The player position gives 23 keys
  at three strengths.
