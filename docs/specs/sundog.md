# Sundog

[Sundog](../../plugins/sundog/script/sundog.cpp) is a sixteen-voice
synthesizer. A note can sound in three places. The middle carries a
waveform and its sub octave. Either side carries a copy of a spectrum
you draw. The two copies can trade harmonics while the note plays.
It runs at the project rate with zero latency. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Hearing the motion

Begin with **Init - Draw**. Play a low A. Set Reach to 4, select
Sixteenth under Clock, then put the sun at the top centre of its sky.
The two copies move through four lines of the harmonic series in
eight steps. One starts up. The other reflects at the lower boundary
and follows one step behind. At the high end they start back in the
other ear. At 120 beats per minute this takes exactly one second.

Lower the sun to hear the original pitch under the moving lines.
Pull it left or right and some energy turns back at each meeting. A
little detune makes the two sides beat. Spacing of 2 sounds just the
odd harmonics. Stretch raises the high frequencies first, like a stiff
bar. Set Width to zero to check the result in mono before the ensemble
and reflections. The mono output folds the whole stereo mix in half,
including those effects.

## Playing and editing

| Gesture | Result |
|---|---|
| Drag across the bars | Draw a spectrum. The dots show the rising and falling components of the strongest note. |
| Alt-drag, double-click | Erase, or restore one bar to its default. |
| Shift-drag | Draw a straight line from the selected bar or the point of the press. |
| Left, Right, Up, Down, Delete | Move between bars, nudge a selected bar or clear it. Shift takes smaller steps. |
| Undo or U | Exchange the drawing with the one before the last stroke or pattern change. |
| Drag the short rule below the bars | Move the upper reflection. The lines beyond Reach keep sounding in place. |
| Drag in the sky | Up increases Travel. Right increases Turn. Hold Alt to keep Turn, Ctrl to keep Travel or Shift for fine moves. |
| Drag a point on an envelope | Set the stage time, sustain, or both at the end of the decay. |
| Drag a segment | Bend the curve without moving its endpoints. |
| Click a value or dial | Enter a number. Use milliseconds for times, Hz for frequencies and k for thousands. |
| Tab, Shift+Tab, Enter, Escape | Commit and move to the next or previous field, accept or cancel. |
| Wheel, Shift-wheel, double-click | Nudge, make a fine change or reset a control. |
| Play the keyboard | Strike more firmly near the front edge. Drag between keys for a slur. |

In Poly each key starts at its own pitch. In Mono the latest key plays
and can slide from the preceding one. Legato keeps the phase, envelopes
and flight of a held key for the next one. A separate attack starts in
tune. The damper pedal holds notes. Per-note pressure and expression
raise the level. Pressure and brightness open the filter. Pitch bend,
vibrato, pan and volume follow the host. The low frequency oscillator
and both envelopes are available to [routes](../../skill/guides/dsp-modulation.md)
independently for every note.

## Where the energy goes

[Flight](../../plugins/sundog/script/flight.h) keeps two signed amplitudes
per line. At a step each pair rotates by Turn times a quarter circle.
The first output goes up one line and the second goes down one. At a
boundary the outgoing wave enters the other lane on the same line.
Rotation preserves the sum of squares. The move is a permutation, even
when Reach is two. The combination can run indefinitely without adding
or losing energy, also while Turn changes. A zero angle gives a round
trip in twice Reach steps. Redrawing the bars or changing Reach relaunches
the waves while the oscillators continue.

These properties hold at the steps. Between them the amplitudes follow
a smooth cubic. The blend with the original drawing, stereo width, phase
cancellation, removal of high partials and the filter all affect the level
heard. Clock sets the interval between steps from tempo. The sequence
starts with each note. Free sets the speed in steps per second.

Bar height `h` from zero to one launches amplitude `h √h`. A common trim
keeps the sum of squares of a dense drawing at most `1/0.72` per side.
For line index `i` starting at zero, let `n = 1 + i × Spacing`. Before
detuning, its frequency relative to the root is
`n √(1 + 0.017 × Stretch³ × (n² − 1))`, with Stretch a fraction.
The two sine oscillators have opposite detuning in cents. Each fades out
individually towards Nyquist. Rotations are corrected for length drift
every 32 frames. The same grid follows note modulation and filter
coefficients. Each voice counts from its own attack across host blocks.

The [centre](../../plugins/sundog/script/sun.h) reads octave tables of
Fourier sums, interpolating through six neighbouring samples. A new
table enters only where all of its harmonics fit. Pulse subtracts two
phase offsets of a saw. The sub octave follows the same phase accumulator
and can still sound above the highest playable centre frequency.

Each [envelope](../../plugins/sundog/script/contour.h) blends a straight
ramp with a cubic curve. The drawing and sound use the same function.
The release starts from the current level, even during an attack, and
takes the full release time. A note that must give way to another leaves
a short decay of its final sample. Four modulated delays feed a stereo
ensemble and a damped, reflecting junction for the late sound. The
output has no limiter. Leave headroom for chords and notes held under
the pedal.
