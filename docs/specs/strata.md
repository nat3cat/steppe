# Strata

[Strata](../../plugins/strata/script/strata.cpp) is a four-string electric bass.
The neck pickup hears a full, clean low end. The bridge pickup drives a much
brighter cabinet. They sense the same moving strings. A change of fingering
changes both signals, even when the two notes have the same pitch.

## Which string sounds

The open strings are E1, A1, D2 and G2, MIDI keys 28, 33, 38 and 43. Each has
21 frets. Home Fret favours a hand position, so raising it puts more of the
line on the thicker strings. Only the outer strings extend beyond the board.
There the pitch follows the key and the geometry stops at the nut or last fret.

| Fingering | What an overlapping key does |
| --- | --- |
| Line | Within four semitones on the same string, hammer on going up and pull off going down. Otherwise pluck again. |
| Slide | Move the stop on the sounding string if the destination is reachable. With Home Fret at zero start near fret five to leave room below. |
| Chords | Prefer a free string, keep higher notes on higher strings and favour close frets. A second stop on the same string damps the first. |
| Fall | Slide on overlaps. Let go of the last key to run down the string by up to an octave. Home Fret at zero starts near fret twelve. |

Line, Slide and Fall play one note at a time. The right hand must finish pulling
before two notes can connect. A repeated key, a gap or a move during the pull
starts a new stroke. A hammer or pull adds a short impulse to the motion
already there. A slide keeps it. Slide Time measures a six-fret move. The pitch
lingers at each fret while the travelling finger drives the winding noise.
The new key's velocity controls the pressure. In Dead String Slide this lets a
shift speak after the palm has stopped the note. The mod wheel lifts the palm.

Try **Down the Neck**. Hold A2, set the mod wheel and let go. With the wheel
down the hand takes about 400 ms to fall to A1. Raise the wheel for a quicker
exit. Slide Time sets the speed at the start of each move. The finger rolls
off the string as it travels, damping the upper partials. It cannot go past
the nut. Release sets the damping time once it gets there. The sustain pedal
defers the fall until the pedal comes up.

On the drawing, the hollow ring picks a pitch and the lit stops show which
strings actually play it. Dragging sends the next key down before lifting the
last. The dot by the pickups shows the contact after allowing for technique,
velocity, the remaining string length and Variation.

## Motion and contact

The pickup hears the finger load the string before it lets go. A triangular
displacement and a shorter impulse a little way along the string launch the
free motion. The thumb has a broad contact and rolls toward the nail on hard
strokes. A pick has a shorter pull and sharper edge. Tension falls after
release from the finger. Pressure raises the pitch slightly and adds vibrato.
The pitch wheel bends the note without moving the fret.

For fret `p`, partial `n` sounds at
`n f₁ √(1 + B 2^(p/6) (n² − 1))`. Shortening the string increases the
effective stiffness and moves the pickup nulls. A second direction of motion
on twelve low partials lets their levels beat and gives the slower part of
the decay. Freshness changes both the stroke and the high-frequency losses.
A stopped note also loses energy as the wave reaches the finger. The shorter
the string, the sooner it reaches the finger again.

Each mode stores velocity and displacement times angular frequency. The sum
of their squares measures energy even while the fret moves. A damped rotation
advances the pair. When the string hits a fret, only the component moving into
it reflects. The impulse is limited by the mass seen at the contact. Changing
length or meeting a fret must never pump energy into a ringing note.

Fret Noise changes the clearance and the sound of a stroke landing. The
winding can graze the metal before the core hits it. The closer and faster
the approach, the more strongly it excites two short resonances. A finger
may come to rest on the next lower string, which rings briefly at its own
length. A note on that string takes precedence. During a shift the pad,
the outer skin and the winding move at different rates. A quick shift
pulls the contact resonance up in pitch.

The palm takes energy in proportion to local motion near the bridge. A flat
hand also damps the whole string and recoils briefly under the blow. The
short span between the hand and the saddle still rings. Its length follows
Pluck Point. With Palm Mute up full, turn Fret Noise to go from a thump to
a hard clank. Release measures a 60 dB fall in the damping
envelope. A steal or a new stop on an occupied string uses a separate short
fade, so the outgoing pickup voltage can die away under the new stroke.

## Two paths

The magnets sample velocity across a finite width. A common clock advances
the modes at the session rate or an integer division of it, independently of
block boundaries. Modes above the working band fade out of the pickups and
the fret contact, including during bends. Cubic interpolation brings the
voltages back to the session rate before either drive stage. The instrument
uses no oversampling and reports zero latency.

The direct path bypasses both amps. In the rig the neck carries the lows and
the bridge has a bass cut, strong midrange resonances and asymmetric drive.
The drive stages use the mean slope of `√(1 + x²)` across each sample.
Two Cabinets puts the neck on the left and the bridge on the right. Split
preserves their mono sum before the output safety curve. The initial sound
keeps them close to the centre. The two meters read before Tone and Output.

## Fit and limits

The reference is [RickenbackerBass](https://www.airwindows.com/rickenbackerbass/)
by Chris Johnson, Airwindows, MIT and [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).
The [fit tool](../../plugins/strata/fit/README.md) measures the external takes
and the built instrument in the same way. Only equations and fitted constants
enter the instrument. The script and drawing are original MIT work.

| Estimate | Recordings | Two Cabinets |
| --- | ---: | ---: |
| Open stiffness in parts per million, E through G | 158.6, 73.1, 50.0, 47.5 | 158.8, 73.3, 49.2, 46.8 |
| Neck and bridge distances from the saddle, fraction of open length | 0.2459, 0.1210 | 0.2461, 0.1210 |
| Effective bridge lag including the filters | 0.310 ms | 0.314 ms |
| Hard finger stroke above settled pitch at 55 and 120 ms | 6.6, 2.6 cents | 7.6, 2.8 cents |
| Hard thumb stroke at the same times | 8.5, 3.9 cents | 7.3, 4.0 cents |
| Early loss below 250 Hz and from 1750 to 2900 Hz | 3.59, 23.09 dB/s | 3.84, 22.20 dB/s |
| Dead stroke from 60 to 120 ms | −30.2 dBFS | −31.1 dBFS |
| Median peak of the shift noise between 700 and 2800 Hz | 1169 Hz | 1138 Hz |
| Release slide at 55, 210 and 375 ms | 90.8, 65.9, 52.7 Hz | 92.3, 70.3, 52.7 Hz |

The pitch centres follow concert tuning. The takes vary by more than 30 cents
between the 2nd and 98th percentiles. The pickup positions, fingering,
strengths and amp circuits are inferences. Pick, hammer and pull are playing
extensions. The bank contains individual notes and gestures. Five original
phrases compare those takes with the same notes played through the model.
Their mono RMS levels agree within 1 dB. The model's thumb phrase peaks
1.7 dB lower. High chords and individual scrapes differ in colour. The five
release slides vary in speed. Strata takes a more even path through the
middle of the gesture.
The [response checks](../../plugins/stock/response/strata.py)
hold the tuning, pickup nulls, attack, damping and transitions without the bank.
