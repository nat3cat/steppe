# Dew

[Dew](../../plugins/dew/script/dew.cpp) models a concert harp. Every note
has its own vibrating string. The strings set the same soundboard in motion
and exchange energy through it. The instrument has 32 voices, runs at the
project rate and adds no latency.

## Playing the strings

Play chromatically from MIDI, or sweep the drawing from E1 to F7. Pluck
low on the drawing for a louder stroke. The red strings are C and the blue
strings F. A droplet follows the energy left in each sounding white key.
A stroke crossing several strings between pointer events plays each in
order. Those plucks arrive together, at the next audio block. For an
exactly timed glissando, write the notes in a MIDI item.

Position measures the finger's distance **along** the string from the
soundboard. At the midpoint it largely suppresses even modes. The Tone
slope, finger Contact, Ring time and Position apply at the next pluck and
accept per-note modulation. A louder stroke bends the string farther and
excites more short waves. Harmonics touches the string in the middle to
silence its odd modes. The same key then sounds an octave up with the small
stretch of a stiff string. Pressure damps an individual note.

In **Tide**, lift the mod wheel after a pluck. It brings up Wood and
Sympathy while taking a little off Output. All three routes keep working
after the finger has left the string.

Let ring leaves the first part of the release almost untouched and brings
the rest down by about 6.6 dB times the square of the seconds since key-up.
Hold a key or use sustain for the full bass decay. Finger and Palm add
damping with 87 ms and 12 ms time constants respectively. A repeated key
stops the old string faster. The wood, the open strings and the room can
still ring after a string stops.

**The seven pedals** move every white key of the given letter, including
notes already ringing. Black keys stay at concert pitch with the same
Intonation setting as the rest. The top row lowers a semitone, the middle
returns to natural and the bottom raises a semitone. Click a position to
enable the chart and set that pedal. Turning Pedals off keeps the chart.
After clicking the editor, use these keys.

| Key | Action |
|---|---|
| P | Engage or disengage the chart |
| 1 to 7 | Cycle D C B on the left foot, E F G A on the right |
| Shift with 1 to 7 | Cycle backwards |
| Alt with 1 to 7 | Return one letter to natural |
| 0 | Return all seven to natural |
| H | Toggle harmonics |
| R | Cycle the three releases |

Scroll or drag a slider to adjust it. Shift makes fine adjustments and
Alt-click resets it. Width at zero brings both microphones to the centre.
Distance adds early reflections and a diffuse return. The default −7 dB
output leaves room for sweeps. A 44-string rising sweep at velocity 0.9
with 13 ms between notes peaks at about −1.3 dBFS at 48 kHz. More force
or more resonance can take the output above full scale.

## From the recordings to the instrument

The [fit](../../plugins/dew/fit/fit.py) uses 23 distinct plucks in
`Harp.sfz` from [VS Chamber Orchestra Community Edition](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to).
The bank largely has one dynamic per key. The velocity response, damping,
harmonic touch and variation between strokes are the model's. There is
no recorded pedal movement to replay. To reproduce the
[coefficients](../../plugins/dew/script/scale.h) with Python and NumPy,
set `BANK` to the folder containing the SFZ and run from the checkout.

```sh
python3 plugins/dew/fit/fit.py "$BANK" > plugins/dew/script/scale.h
```

For each key the fit finds a common first frequency `f` and stiffness
`B` for the peaks near `n f √(1 + B (n² − 1))`. Robust regression in
squared frequency lets the fifth harmonic carry the estimate when the
fundamental is almost absent. Intonation at 100% restores the fitted
tuning. By default the first mode follows equal temperament with a variation
under one cent per pluck. Unmeasured keys interpolate the physical
parameters. Notes outside the measured range extend the end settings.

Two vibrating directions lose energy at different rates. A joint fit to
the early and late level finds these losses and their relative share.
Projection onto the lowest seven modes measures how each persists relative
to the whole string. A direction with a weaker connection to the board may
initially cancel part of its partner and emerge as that partner decays.
That is audible on the low E. Above those modes the fit uses octave levels
and an odd/even bias. Measurements share information with nearby keys,
separately in the three registers.

The [string](../../plugins/dew/script/strings.h) has up to 37 modes and a
second direction for the lowest seven. A change of pedal adjusts the angle
of their rotations over about 8 ms, preserving displacement and velocity
in energy coordinates. The board responds both to the string and to the
finger letting it go. A short noise filtered around the scrape and a group
of damped wood modes account for the clink on the shortest strings. The
resonances near 459, 553 and 661 Hz recur below quite different fundamental
frequencies. The middle register is smoother than the individual recorded
strokes. The space represents nearby walls and a short room, with its own
microphone positions.

At the [bridge](../../plugins/dew/script/resonance.h), the outgoing wave
and one coordinate of each of 28 open strings undergo a two-dimensional
rotation. The amounts retained and exchanged are `cos θ` and `sin θ`.
The sum of the squares of the two signals is conserved before losses.
Sympathy adds the difference between the incident and transmitted waves.
The [processor tests](../../plugins/dew/tests/harp.cpp) check the energy
balance with every string in unison and the pitch and phase through a
moving pedal. The [response checks](../../plugins/stock/response/dew.py)
cover the three releases, treble impact, harmonic touch, headroom and the
pedal chart through the built plug-in.
