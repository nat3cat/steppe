# Canopy

[Canopy](../../plugins/canopy/script/canopy.cpp) plays violin, viola, cello
and double bass. It models a moving bow or a plucking finger, the strings,
the instruments that radiate their motion and a chamber. It runs at the
project rate with no oversampling, lookahead or sample library. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Playing

Full strings assigns the **sounding** MIDI key on the first attack. Bass
sounds at the pitch played. The band above the keyboard shows the splits.
Choosing one instrument gives it the whole keyboard and marks its usual
register. The model continues outside that register.

| Part | Full strings | Lowest open string | Players in Section |
|---|---|---|---|
| Bass | through E2, key 40 | E1 | 3 |
| Cello | F2 to F3, keys 41–53 | C2 | 4 |
| Viola | F♯3 to E4, keys 54–64 | C3 | 4 |
| Violin | from F4, key 65 | G3 | 5 |

Solo gives each note one player, Desk two. Both can play chords. Legato
makes Arco and Tremolo a single line. Overlap keys to keep the bow moving.
Lifting the newest key returns to the last one still held. A slur across
a split keeps the original instrument. A gap lets the next attack choose
again. The editor presses the next key before releasing the previous one
when dragging along the keyboard.

Velocity affects the catch as well as strength. Softer attacks take longer
to speak. Dynamics, Contact and Rosin can change under a moving bow. Drag
across the picture for Dynamics and down for Contact. The short strokes
show the estimated fall of the free string at the played or pointed key.
Drag the curve right for a longer ring. It excludes key damping, the box
and the room. Numeric entry uses the displayed unit, including seconds for
Bow time. The patch stores that time in milliseconds.

Pressure and note expression add force. Brightness moves the contact towards
the bridge and note vibrato adds depth. Per-note tuning adds to the pitch
wheel. Volume and pan act on the note before the body. The sustain pedal
holds the fingers down. Controller routes belong to the patch. In
**Conduct with wheel**, CC1 moves energy and vibrato together and CC11
moves the contact. The [expression tests](../../plugins/canopy/test/expression.cpp)
check the responses, including two notes with the same key and different
note IDs.

## The string

In [the waveguide](../../plugins/canopy/script/bowed_string.h) the two
branches from the bow to the fixed ends return inverted transverse
velocities. The difference between the hair speed and the arriving string
speed drives friction. At the catch the hair can slip twice in a period.
As it grips, the outgoing waves approach the travelling corner of Helmholtz
motion. This keeps a missed catch from locking the string to a higher
partial. The corner is averaged over a sample on either side of the break.
A faster torsional wave feeds twist back into the contact.

The bridge couples the two transverse planes. A small rotation on each
return exchanges energy between them. Their different periods and losses
give a pluck a changing tone as it dies away. The loss filter and the
stiffness all-pass both delay the first mode. Subtract their phase delay
from the path length so a free string holds pitch. Interpolate the
coefficients of a normalised lattice together so a slide cannot add
energy at the all-pass. A reused path returns silence until written.

Pizzicato releases a rounded displacement with a short rub and a force
pulse into the body. The angle of each player's fingertip changes the
release. A sharp pluck high on the fingerboard can strike the wood.
The rub of a finger on a cello string and the hair against a bass
winding also send a little sound straight to the microphones. The
bridge and soundboard would remove much of this short, bright noise.
Open strings ring longer. Lifting a key damps a pluck. Spiccato gives
one complete bounce, even for a tap. Holding it longer cannot start
another stroke. The lower cello strings keep ringing longer after a
forceful bounce.

## The players

Each [player](../../plugins/canopy/script/performance.h) has a separate
string, attack time, intonation, wrist and bow arm. The wrist gathers speed
and depth after the attack. Bow weight and contact drift at different
rates. A stronger stroke runs out of bow sooner. Each reversal unloads the
string briefly and catches it in the other direction. Tremolo uses shorter
strokes with independent timing and weight at each turn.

On one string a slur moves the stopping finger and keeps the waves in
flight. On another string the new finger can already be down. Shift
sets the hand travel time, scaled by the interval and the crossing. The
old string rings through a short lossy loop seeded from its latest trip.
Keep that history separate from the new string. A stolen voice instead
plays back a few milliseconds of its last bridge motion, mirrored and
faded before the body filters.

## Sounding together

The twenty note voices send their players to five [bodies](../../plugins/canopy/script/body.h).
Solo violin has its own fit. Each body combines broad resonances and
cancellations, four damped returns across the plates and the first two
modes of each open string. The body still rings when a player moves on.
Only part of the expected level change with pitch is taken out, so strong
and weak notes remain audible.

For the solo violin and bass recordings the player's own vibrato gives a
second measurement. Track the power of each harmonic as it slides across
a resonance. Fit eight narrow features per body to the changes in level
as well as the average. On a strong solo violin G4 the fundamental falls
by 6.7 dB per 15 cents of upward motion in the take and 6.5 dB in the
model. The third harmonic grows instead, by 3.6 and 2.0 dB respectively.
The section recordings combine several instruments with different
resonances. They support only the broader fit.

In Full strings the violins sit to the left and the lower strings to the
right. Two all-pass paths per microphone give a sum and a difference in
quadrature. Opposed radiation can widen a note without changing its seat.
The direction follows the relative effort of the bows and plucking fingers.
Beyond five full-strength notes the players share power across parts.
Both calculations use frame-aligned sums. Using a voice's final value
for the whole block would change a chord when the host splits a block.
`changing_stroke_between_keys_keeps_the_earlier_bow_sounding` compares
one-frame and 4096-frame blocks through overlapping strokes.

Early reflections feed a damped eight-line room. Width acts on the side
signal after the room. At zero the two outputs are identical. The
[response checks](../../plugins/stock/response/canopy.py) measure placement,
tuning, bow changes and the fall of a released string.

## Recordings

The [fit](fitting.md) uses [VS Chamber Orchestra: Community
Edition](https://github.com/sgossner/VSCO-2-CE) 1.1.0, recorded by Sam
Gossner and Simon Dalzell, with sample cutting by Elan Hickler of
Soundemote. The library is under [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/).
The twenty string maps supply 716 takes of solo violin, violin section,
viola section, cello section and solo double bass. The bass section uses
independent players of the solo fit. Solo viola and cello use their
section bodies. No recording, spectrum or impulse response ships in Canopy.

The [measurement procedure](../../plugins/canopy/fit/README.md) compares
480 combinations of instrument, stroke, layer and pitch. The reference
phrases start individual takes at their recorded pitches. They preserve
the attacks and changes of strength but cannot demonstrate a continuous
slur or the timing of a quartet recorded together.

The body fit withholds every fourth pitch in turn. The median absolute
partial-level error on those pitches is 2.4 dB for solo violin, 2.3 for
violins, 2.4 for violas, 2.3 for cellos and 2.7 for bass. This tests the
idealised bridge force and broad body alone within the same collection.
The subsequent fit to vibrato uses all available pitches.

The following pairs give the recording first and the complete instrument
second at 44.1 kHz. The centroid weights each frequency by power. The
third column gives the fraction of total power above 3 kHz. Crest is the
peak above the RMS level over the whole phrase.

| Phrase | Centroid (Hz) | Above 3 kHz (dB) | Crest (dB) |
|---|---:|---:|---:|
| Solo violin line | 1396 / 1454 | −8.7 / −8.9 | 17.6 / 17.4 |
| Viola line | 719 / 711 | −19.9 / −18.0 | 15.7 / 14.1 |
| Bass line | 178 / 174 | −41.4 / −41.4 | 12.4 / 14.0 |
| Four parts together | 703 / 720 | −14.5 / −14.8 | 16.8 / 17.2 |
| Solo violin holding G4 | 1886 / 1806 | −8.0 / −8.2 | 12.6 / 17.1 |
| Cellos in pizzicato | 220 / 235 | −34.7 / −34.4 | 20.2 / 19.3 |
| Cellos in spiccato | 455 / 433 | −23.5 / −23.8 | 18.9 / 18.6 |
| Violins in tremolo | 1144 / 1273 | −12.2 / −12.7 | 18.3 / 17.8 |

On forte sustains from 0.45 to 5.8 seconds, pitch varies more in a single
violin than in a section. The median standard deviation is 10.7 / 10.9
cents for the solo and 6.1 / 5.6 cents for the section. The strongest
vibrato rates are 5.4 / 5.4 Hz and 4.9 / 4.8 Hz respectively.

The solo G4 has more pronounced bow changes and a more regular vibrato
than the recording. The long bass notes sound smoother. Cello plucks
have a rounder middle register and a sharp attack higher up the neck.
The bouncing bows have less weight in the middle harmonics and the
tremolo has a brighter centre.
