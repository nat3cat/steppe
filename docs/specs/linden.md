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
between nine positions. It interpolates stiffness `B` on a log scale. For a
tuned first partial `f₁`, bending mode `n` has frequency
`n f₁ √((1 + B n²) / (1 + B))`. On a wound wire the turns of the winding
can slip against one another on short waves. The model uses
`B (1 + 17² C) / (1 + n² C)` in place of `B`, preserving the fitted value
at mode 17. The slip coefficient `C` tapers to zero by E2. Dividing by the
first partial's stiffness factor keeps A4 anchored when the wire changes.
Stretch bends the tuning curve around A4. Character sets the spread within
each unison and the departures of the pins from the curve.
Those departures belong to a key across repeated blows.

The place of contact determines how strongly the force excites each bending
mode. The first motion of the unison drives the bridge efficiently and dies
quickly. Weaker combinations of string motion and the second plane of motion
of a single bass wire produce a slower tail. Slightly different frequencies
let those motions beat. A strong blow briefly increases tension. Pitch changes
move the speaking lengths while the soundboard stays in tune with the case.

Bending a wire in either direction makes it longer. The change of length
depends on the square of the slope. A mode with quadrature components
`x` and `y` therefore drives a lengthwise pressure at twice its frequency
through `2xy`. The model weights that pressure by the longitudinal resonances
of the core and wrap. It follows the instantaneous motion of the wire,
including bends and damping. The pressure fades out between 38% and 48.1%
of the sample rate as measured at the doubled frequency.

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
unbounded while a string moves, because a pedal can keep the dampers raised.
After the last one it is what the open strings and the room still need.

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
The first brief pulse of hammer force shakes the undamped treble even when
a low note has no partial at those pitches. A damper changes the strings'
loss without clearing their displacement. Sympathy
changes how much of that vibration reaches the microphones. The action has
its own jack, shank, heel and pedal impacts. A quiet note on a short wire
can reveal the flexing of the hammer shank and the scrape of its bushing.
Turning Action down leaves the force of the hammer on the wire intact.

## Soundboard and microphones

The fast part of the blow reaches the ribs and the short treble corner of
the board. The case scatters it over paths of unequal length. Only a small
fraction of the sustained vibration reaches those same paths, since a narrow
case resonance can otherwise give adjacent keys very different levels.
Four paths from the bridge to the edges of the plate give each partial
a different loss and phase. A bending wave travels faster along the grain
than across it. Its phase along a fixed path grows with the square root
of frequency. For a return `z` from a clamped edge, the real part of
`(1 + z) / (1 - z)` is positive and gives the conductance. This is why a
strongly radiating partial can die out while its neighbour keeps singing.
The bridge also feeds a short scattering network shared by the keys.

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

## Workshop

Click **Workshop** or focus the drawing and press **W**. A preparation
changes the next blow on every key inside the highlighted range. An
already ringing string keeps the preparation it had when struck. **Mics**
and **Escape** return to the microphone view without removing anything.
Choose **Open** to play the bare wires again.

| Key | Preparation | Try this |
| --- | --- | --- |
| 1 | Open | Compare with the untreated piano. The other controls keep their settings. |
| 2 | Felt | Put a strip close to the tuning pins for a short, round bass. Move it towards the middle for a hollow knock. |
| 3 | Harmonic | Touch the midpoint to leave the even partials ringing. Touch a third of the way along the wire to hear multiples of three. |
| 4 | Bolt | Clamp the centre, then move the bolt a little off centre. Listen for the change in pitch of the second partial. |
| 5 | Bead | Listen to how far the wire throws the bead as you play harder. A heavier bead sits lower and takes more energy from the string. |

Drag horizontally on the wire to place an object and vertically to
set Amount. Hold Alt to move only along the wire or Ctrl to change
only the amount. The position catches at the marked fractions. Shift
releases the catch. Click a fraction to land exactly on it. The arrows
move the object and adjust its weight or pressure.
Use the small keyboard to drag either limit, or Shift-drag a range on
the playing keyboard in either direction. Double click the small keyboard
for the whole instrument. A green strip above the keys marks the range
even when the microphones are in view.

Once the drawing has focus, Tab and Shift-Tab step through the controls
of the current view. The arrows adjust the selected value. Hold Shift
for small changes. Home restores the selected control. Touch, Voicing,
Character, Decay, Position and Amount accept per-note modulation at the
blow. Try **Mute on the wheel** to vary the pressure between notes.

### How the objects load the string

The [model](../../plugins/linden/script/preparation.h) adds loss under
the felt in proportion to the mean squared displacement across its width.
A finger touches just one point. A bending mode with a node there sees
no additional loss.

A bolt changes the mass and the shape of each mode. For a string of unit
length, a bolt at `a` with mass `m` relative to the wire gives a phase `q`
satisfying `sin(q) = m q sin(a q) sin((1 − a) q)`. The two string segments
meet with equal displacement. Their tensions supply the acceleration of
the bolt. The solver brackets each root between successive unloaded
modes, retaining exact nodes. It projects the hammer and the force at
the bridge onto the resulting shape, including the bolt in the kinetic
energy. The frequency ratio scales the corresponding stiff-wire partial.
This approximates the bending correction using the unloaded wire.

The bead falls under gravity. At impact the first twelve bending modes
present an inverse mass proportional to the sum of their squared shapes
at the contact. The wire and bead exchange opposite impulses. The same
collision excites three short resonances in the metal. The drawing follows
the highest bouncing bead. No recorded taps, repeating clock or extra
sample rate are involved.

## Measurements

The [fit tools](../../plugins/linden/fit/README.md) measure the same physical
keys at the same strengths on the recordings and on fresh instances at
48 kHz. Each probe aligns the attack and sums the power of the two channels.
The pitch search fits the spacing and stretch of several partials together,
so it can hear a bass note whose first partial hardly radiates.

These are median absolute differences across individual strikes with each
frame at its defaults and the wires open. The centroids use 0–27 ms for
the attack and 24–170 ms for the tone.
The level at 660–1020 ms is relative to the early tone of that
same strike. A difference in recording gain therefore cancels out.

| Frame | Strikes | Pitch, cents | Stiffness B | Attack centroid | Tone centroid | Level at 840 ms |
|---|---:|---:|---:|---:|---:|---:|
| Grand | 480 | 1.50 | 2.85% | 11.17% | 6.23% | 1.98 dB |
| Old upright | 77 | 5.35 | 4.83% | 12.97% | 5.45% | 2.58 dB |
| Studio upright | 69 | 2.30 | 4.86% | 10.32% | 8.67% | 2.78 dB |

These are fit measurements. At the top of the keyboard, too few partials
remain to determine stiffness reliably. The microphones also hear room noise
after the strings fade. The 90th percentile of the level difference at
1.8 seconds reaches 19.02 dB on the grand and 13.36 dB on the studio upright.
Linden leaves out that continuous background.

The [bridge probe](../../plugins/linden/fit/bridge.py) compares partials
*within* a given bass note. For the grand the median spread in their
individual losses by 840 ms is 9.27 dB in the recordings and 8.45 dB
in Linden. The old upright gives 12.89 and 12.69 dB, the studio upright
9.44 and 7.80 dB. On the grand's C2 at velocity 116, the thirteenth
bending mode measures 852.91 Hz in both. Its lengthwise double measures
1706.18 Hz in the recording and 1705.81 Hz in Linden, 19.4 and 17.8 dB
below the bending mode respectively. An ordinary 26th bending mode would
fall higher because of stiffness.

Comparisons by ear include quiet and loud single notes, broken chords,
a stride passage and a soft upright melody. For the passages the same score
also plays the nearest recorded keys and strengths with simple release fades.
On isolated keys the recorded grand has a stronger growl on some bass
notes and the wood sounds less pitched at the top. The roll into the note
can be smoother in the model, especially on the old upright. There is only
one recorded strength per key on that piano. The model supplies its softer
and harder responses.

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
