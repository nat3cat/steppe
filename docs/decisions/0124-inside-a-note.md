# ADR-0124. Listen inside a note

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md).

## The question

A small breath is audible on a single note. Did it come from the recording,
the resonance of the filter or the saturation after it? Play that strike at
several points in the instrument. Then leave out the suspected cause and
hear the difference with the rest of the sound in place.

## Decision

Observe one dry strike through the offline voice evaluator. Keep the actual
onset, pitch, articulation, offset, release and random streams. A test key
is a different performance and gets a separate label. The measured values
precede the note level, pan and end taper. Listening goes through those
settings. Echo, room and the rest of the project stay out of this test.

Keep the construction order and source lines before common expressions
are shared. Revisit only the operations reachable from this voice, in that
same order. Keep both sides of one stereo operation together. Bypass a
filter or a shaper at its own construction site, or mute a single input to
an addition or subtraction. A second use of that input stays connected.
Continue running other operations so the noise and drift keep their places
in the random sequence. The normal player and the generated DSP keep their
compact form.

Start with the operations on the way from each sound source to the output.
Show pitch, envelope, position and the other inputs as measurements.
A frequency of 440 is a useful reading and a terrible sample value. Check
the role of each signal, its actual movement and its level before a tap
can reach an audition. Attenuate loud comparisons and say when that
happens. A tap before a nonlinear stage cannot be subtracted from the
finished sound to recover the rest.

The text stays authoritative. An address belongs to a particular program
and wiring. An old address that might identify a different operation
must fail. Measurements and listening choices live only in the request.
No edit, file dependency, saved switch, second patch representation or
change to playback follows from inspecting an instrument.

## Cost and alternatives

The score checker runs as the musician types. Keep the extra evaluation
behind a separate action, cancellable like preview. Accumulate a bounded
number of waveform bins for each operation in a single pass. A bank of
full-length recordings at every wire would cost the product of note
length and voice size. Recompiling a smaller expression for a solo would
change how random sources sound and destroy the evidence we want.

[ADR-0145](0145-changing-a-stage.md) adds a comparison that returns
an independently checked source edit for the selected stage.
