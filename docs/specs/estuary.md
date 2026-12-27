# Estuary

[Estuary](../../plugins/estuary/script/estuary.cpp) paints a rhythm once and
feeds the **whole pattern** back. With Blur off, four taps with feedback
make four more echoes on each turn. They never branch into sixteen. This
keeps the loop gain independent of the number of taps. The effect runs in
mono or stereo at the host rate, with zero reported latency.

## Reading the grid

Cycle sets the duration `T` of one turn. Sync reads a note value at the host
tempo, falling back to 120 BPM. Free reads milliseconds. Switching keeps
both settings. The cycle lasts at most eight seconds. Each of its `N` steps
needs at least 1 ms and enough room for the earliest read to be 16 samples
old, even at 45% early. When a limit applies, the header shows it and Cycle
Length reports the effective duration.

Count steps from one. Step `k` has a nominal delay of `T × (k + u) / N`.
The offset `u` adds Nudge and Swing, then stops at ±0.45. Only the first step
of a complete pair receives Swing. A late last tap can fall after the cycle
boundary. Its next repeat still comes exactly one cycle later with Blur off.
With eight steps in a half note at 120 BPM, the third tap lands at 375 ms
and its first repeat at 1,375 ms.

The crest sits over its time diamond. Its height gives the painted level,
its tint follows Colour and its contours lean with Pan and Motion. The low
trace shows input peaks by age. It starts afresh when the grid changes
scale. A violet bar shows the sweep when it is wide enough to see. The two
points on it follow the left and right reads. Selecting Time or Motion
shows that tap's reach across neighbouring steps.

A stroke on Level, Pan, Colour or Motion fills every step it crosses, even
between pointer events. A diamond moves one tap horizontally. Shift makes
fine adjustments and Alt erases. The numbers mute and restore individual
levels. Clear remembers the levels for Recall in the open editor. The arrows
rotate all five lanes together. Reverse changes the order of the steps
and leaves the audio playing forwards. Reducing Steps hides later taps and
keeps their values. Edits affect what enters the return. Echoes already
circulating keep playing.

## Two ways to move in time

**Time edits preserve pitch.** A change of tempo, division, time, step count,
swing or nudge can move a read. Each affected tap crossfades between two
fixed base delays over 24 ms, rounded to whole samples. The return does the
same when the cycle changes. The incoming weight is `u² × (3 − 2u)` at
fraction `u` of the fade. The two timings can overlap briefly. A new edit
during the fade replaces the pending destination. It takes effect when the
current fade finishes, so neither audible read has to jump. Initial settings
and the first host tempo apply before the first sample.

**Motion changes pitch.** Each tap starts at its own phase. Drift mixes in
a slower sine at about 0.618 times Rate, up to an equal blend. Motion scales
the travel and its sign reverses the sweep. Spread sets the phase between
channels, with zero giving identical pitch movement. These oscillators run
continuously from reset, independent of transport position and block size.

Travel stops at half the base delay and leaves at least 16 samples of input
history ahead of each reader. The steady sweep changes the delay by at most
0.16 samples per sample. Automation can use up to 0.20. Each moving read
keeps its own displacement during a splice. Motion acts on the new sound
entering the pattern. The return repeats that bend without bending it again.

The [readers](../../plugins/estuary/script/heads.h) take an integer delay
directly from the ring. At fractional delays they interpolate between 256
phases of a 32-point windowed sinc, normalized for unity DC gain. An impulse
can ring on either side of its centre. The [response check](../../plugins/stock/response/estuary.py)
holds the half-sample read within 0.003 dB at 1, 8, 16 and 19 kHz at 48 kHz.
It also measures the timing of twelve fractional repeats and the waveform
through two consecutive splices.

## Image and level

Each tap filters its own read. Negative Colour softens the highs and positive
Colour thins the lows. At zero it passes the sample unchanged. Centre Pan
preserves both channels. Away from centre the mid follows an equal-power
pan law and the side falls linearly to zero at either end. In mono the left
sweep drives one reader and Pan, Spread and Cross have no effect.

Painted levels are linear strengths. Divide each by the greater of one and
the square root of their sum of squares. This keeps a quiet single echo
quiet and leaves room for dense patterns. Positive strengths glide in dB
with a 20 ms time constant. A separate fade takes a muted echo to exact zero.
Coincident echoes can still add. The output meters show the combined peaks.

## Return and decay

The return stores the filtered wet sum before Duck, Mix and Output. On the
next turn, Blur blends each channel with four allpasses of unequal lengths.
This scatters repeats while leaving the first pattern sharp. Cross blends
the result with its channel swap. Halfway gives identical returns on both
sides and full swaps them on every turn. Feedback scales this pair before
it joins the new taps. Low Cut and High Cut act on this sum on every pass,
including the first. Their outer settings are flat.

Feedback stops at 94%. The write to the return is linear through ±0.75.
Above that, a soft knee with slope at most one approaches ±1. It bounds the
circulating signal while preserving the first transient at the output.
Nonfinite inputs become zero before either path. The wet input has a guard
at ±8. The final mix can exceed full scale.

Duck follows the louder input with a 2 ms attack and a 100 ms release. It
attenuates both wet channels together, so gaps reveal the existing tail.
Mix uses equal-power weights. At zero Mix and unity trim the original
finite samples pass through exactly.

Decay gives the time for feedback alone to lose 60 dB,
`T × log(0.001) / log(Feedback)`, or zero with feedback off. The finite
tail reported to the host budgets the last tap and its travel, the decay
to 120 dB below full scale at the set Output, filter and fade time, and
extra time for diffusion. The
allowance per turn grows with Blur. This estimate never gates the audio.
The plug-in [rests](stock-plugins.md) only once both its lines are empty: the
11.63 seconds of input it keeps, and the eight seconds of returns after the
tail. A longer cycle, or a slower song, would bring back what is left there.
The [processor tests](../../plugins/estuary/tests/processor_test.cpp)
check the release at maximum feedback, both ring wraps and sample-for-sample
agreement across resets, block sizes and metering modes.
