# Wren

[Wren](../../plugins/wren/script/wren.cpp) tunes one note at a time.
Through passes finite input unchanged with zero latency. All analysis
is on a separate copy of the input. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Tune a string

1. Insert Wren first, before distortion or modulation. Play one note and
   damp the other strings. Auto listens to the louder channel with some
   hysteresis. For a stereo pair try Left or Right, or use Mid for the
   sum and Side for the difference. Set Gate above the room noise.
2. Choose a string tuning for just the open strings. Their keys are
   green. Click one to lock it. **Left** and **Right** move the lock a
   semitone, or an octave with Shift. Click the dial or press **Enter**
   to lock the current note or return to chromatic tuning. **C** also
   releases the lock. Click inside the editor first for keyboard focus.
3. Tune until the first strip stands still. When the needle is within
   Tolerance it turns green. Blue means flat and orange sharp. **Z** or
   the wheel over the scale switches between ±50 and ±10 cents. The
   number beside the note continues past the ends of the scale.

The pitch in Hz, signed beat rate and deviation follow Smoothing. A new
note starts a fresh reading. The lower displays always use the measurements
before smoothing. Hover a partial to read its frequency or a point on the
five-second drift plot for its key and error. **P** or a click on Drift
holds the picture while the meters keep running. **H** opens the guide.

## Compare intervals

**Tone** plays the sine wave shown at the top. **Blend** adds it to the
input. A dot marks its key. Shift-click a key to set the reference without
switching the target mode. **M** switches between mute and through. All four
monitor choices leave pitch detection active. Tone Level sets the peak
level of the sine. Leave headroom for the sum in Blend.

Click **A4** and type a frequency. Enter accepts, Escape cancels. Drag
or scroll a number to adjust it, Shift for fine motion and double-click
to reset. Tab and Shift-Tab walk the numbers. The key field accepts a
MIDI key number. 60 is middle C.

**T** opens the tuning table. Equal uses 100-cent semitones. Pure sets
ratios relative to Root, including 5/4, 3/2 and 5/3. Fifths takes eleven
pure fifths from three steps below Root on the circle to eight above.
Meantone narrows each fifth by a quarter of the syntonic comma, giving
pure major thirds across four steps. Try moving Root to hear which
intervals change.

**Copy to custom** puts the current temperament in twelve editable fields
in cents. Changing A shifts the other eleven pitches by the opposite
amount. A4 itself stays at the reference frequency. Octave adds a stretch
after the table, in cents per octave away from A4. Positive amounts lower
the bass and raise the treble.

## Reading the strobe

Each strip tracks the measured phase of one partial against the matching
multiple of the target frequency. One repeat moving past a point per
second means a beat rate of 1 Hz. Rapid movement can appear to reverse
at the display refresh rate. Read the signed cents at the right for
direction. A blank strip means that partial is missing or too quiet to
separate. The higher strips of an in-tune piano string can run sharp.

The [detector](../../plugins/wren/script/listen.h) takes three windows
of 1024 samples at different rates. At a project rate of 48 kHz they
span 85, 171 and 341 ms. Only analysis is decimated. Each window uses
a squared Hann taper, a zero-padded transform and the phase change of
matched peaks. The slower windows resolve low partials that would
otherwise merge. Expect bass notes to take longer to settle.

The [fit](../../plugins/wren/script/comb.h) tests common divisors of
strong peaks and fits up to sixteen partials. It estimates the first
frequency even when the first partial is absent. For partial order
`h`, the string model is `(f_h / h)² = f_1² (1 + B (h² − 1))`.
Stiffness reports B in parts per million and needs at least two
partials. Clarity estimates the fraction of window power explained by
the fit. Neither is a measurement of the string material.

The keyboard spans C0 through C8. Use sustained, isolated notes. At the
edges of the range, extreme stretches and reference pitches can put a
note outside the detector's 15.4 to 4600 Hz range. Hammer noise, chords,
organ mixtures, fast vibrato and sympathetic strings can give an octave
error or no reading. Judge a short note while it still sounds.
