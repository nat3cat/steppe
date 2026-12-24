# Grove

[Grove](../../plugins/grove/script/grove.cpp) is a pipe organ with one
manual, a pedal division and 36 voices. A **rank** is a row of pipes of
the same family, one per key. A **stop** admits wind to one or more ranks.
The numbers on the knobs give the traditional length in feet. An 8-foot
stop sounds at written pitch, a 4-foot stop an octave above and a 16-foot
stop an octave below. Roman numerals count ranks under one knob.

## Playing

Click a stop to draw it or to push it back in. Drag up or scroll to set
its level. A second click recalls that level while the editor stays open.
Ctrl-click isolates a stop in its row. Alt-click resets it. Changes reach
pipes on held keys as well as new notes. Flutes and Full recall the two
reference registrations of each row. Alt-click either to clear the row.

| Division | Where new notes go |
|---|---|
| Manual | The upper row |
| Split | Up to and including Last Pedal Key to the lower row, the rest to the upper |
| Channel 2 | MIDI channel 2 to the pedal, the other channels to the manual |
| Pedal | The lower row |

In **Shutters** raise the mod wheel to open the swell box. The high
pipes come forward as the shutters open. Channel pressure brings in the tremulant.
Routes to Fine, Wind, Chiff and Output also reach sounding pipes.

Alt-click the keyboard to enter Split and place the boundary, or drag
with Alt to move it. A held note stays on its original chest. The drawn
keyboard plays on channel 1. The dimmed row is still editable.

With the editor focused, 1 to 9 toggle manual stops. F selects Flutes,
P selects Full, and 0 clears the row. Hold Shift for the pedal division
with its eight stops. The illuminated ring tracks level. Green indicates
a flute or a gently beating rank, gold a principal, violet a mutation or
a mixture and coral a reed.

For an even mechanical action, turn Touch down to zero. Per-note pressure
admits a little more sound. Swell closes shutters over both rows, cutting
more treble than bass. Wind sets how far the pressure gives way as more
valves open. The tremulant pulses the same supply. For steady equal-tempered
pitch, set Spread, Wind and Tremulant to zero. Spread at zero also tunes
the Celeste to unison. Width at zero centres the microphones.

**Unequal tuning.** Home anchors a chain of fifths, from three fifths below
it to eight above. With Pure fifths each link has ratio 3/2. In Meantone
each has ratio `5^(1/4)`, which gives a pure major third over four links
after dropping two octaves. The unclosed interval between the ends moves
when Home changes. Fine shifts both divisions in cents.

## From two registrations to individual stops

The [fit](../../plugins/grove/fit/fit.py) measures 64 recordings from
Simon Dalzell of Ivy Audio in [VS Chamber Orchestra Community Edition](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to).
The manual covers MIDI 36 to 96, the pedal 36 to 66. Both have one key
every three semitones in each registration. Outside those limits Grove
extends the end voicings. To regenerate the
[rank table](../../plugins/grove/script/voicing.h), set `BANK` to the
folder containing `OrganQuiet.sfz` and run with NumPy and SciPy.

```sh
python3 plugins/grove/fit/fit.py "$BANK" > plugins/grove/script/voicing.h
```

The recordings identify the division and registration but give no stop
list. Several ranks can contribute to the same frequency. The decomposition
is one interpretation. The quiet manual has the strong third harmonic and
weak second of a stopped pipe. The pedal suggests two such ranks an octave
apart. The fit estimates octave leakage and odd-mode losses, then interpolates
between groups of pipes. To estimate a full chorus it combines candidate
open pipes, stopped pipes and tongues. It fits their nonnegative powers
jointly to the energy around multiples of half the written pitch. Both
microphones enter the fit separately. Distinct pitches within a group
supply the tuning spread. The fit favours modest levels of several ranks
when a single strong harmonic could belong to any of them.

The Bombarde is a further case. A 32-foot pipe under low C has a fundamental
near 16.35 Hz. Several records have a whole **interleaved** family of odd
multiples of a quarter of the written pitch, including 7/4, 9/4 and 11/4.
Their energy and common tuning give the weight and offset of a deeper
tongue. The full pedal registration includes it. Its strength varies
between the reference notes, even vanishing in some. Grove keeps a smooth
level across the pedalboard. The Celeste, compound Choral stop, dimensions
of the gallery and division of the reed energy between tongues are design
choices. The recordings' room nulls and blower noise are particularly
apparent in some quiet bass notes.

## Wind and radiation

Each [pipe](../../plugins/grove/script/pipes.h) fills through two successive
stages. The valve opens first and the lip catches the air. The difference
between these states drives a short pitch excursion and an overblown
tone. A turbulent jet adds the chiff. The states settle to the same
value, even with a stop partway out. The losses of the different registers
set the time to speak. At 48 kHz the quiet pedal pair on low C takes
roughly 360 ms to rise from 9% to 70% of sustained level, against about
410 ms in the recording. The full pedal takes about 110 and 130 ms
respectively. Speech scales these times.

The [windchest](../../plugins/grove/script/chest.h) integrates the demand
of all open valves. Pressure follows the regulator as a damped spring,
dipping on a chord and overshooting at release. It controls both the
pitch and amplitude of the pipes. A quiet filtered blower runs while
the valves draw air. Chiff and Mechanics adjust the two noises separately.

A rotating pair of coordinates carries the phase of each pipe. A recurrence
evaluates its radiated harmonic series and the quadrature signal for
the microphone difference. The series rolls off with pitch and stops
below Nyquist. The [gallery](../../plugins/grove/script/gallery.h) combines
nearby walls with eight longer paths. An orthogonal mixing matrix scatters
the returns, with the damping of the walls applied separately. Grove runs
at the project rate in mono or stereo with zero latency.

The [processor tests](../../plugins/grove/tests/organ.cpp) cover the
wind supply, tuning ratios, channel routing and moving split. The
[response checks](../../plugins/stock/response/grove.py) measure the
individual stops, voicing, timing and room through the built plug-in.
