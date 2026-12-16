# ADR-0147. Shape a harmonic sound by ear

Accepted for development on 2026-12-16. Extends
[ADR-0145](0145-changing-a-stage.md) and
[ADR-0146](0146-play-a-cycle.md).

## One hand in a clap

The horn in *A Show of Hands* plays three different slices of the same
handclap. The exported instrument has 102 pairs of numbers. To hear what
happens when the second slice loses its octave, the player needs to find
one pair, change its size and keep the angle. That is easier to do with
one level per harmonic. The answer depends on the rest of the horn, so
play the whole note with its original touch and controls.

## Decision

Expose the written sine and cosine weights and their combined level
on each harmonic oscillator in the signal path. These values are
independent of the played key. A high note may lose upper harmonics
during playback. A filter or a second oscillator may hide them too.

Accept absolute levels for any subset in a single stage trial. Scale
both components together to keep the phase. Choose a positive sine
when raising a silent harmonic. The source patch can span several
numbers and preserves the text between them.

Prove the edit by recompiling as in ADR-0145. Compare the weights of
each oscillator individually. Two identical series can share storage
and a change can move all the later series in memory without changing
what they play. Report all the voices and strikes that use this call.

## Limits

Keep formulas intact. The original score takes new weights every time
the musician refreshes the recording. Replacing that calculation with
a drawing would lose the connection. Only a list written directly in
the call is eligible. A player who wants an independent sound can
export the instrument, open it and change its fixed weights there.

We can display a calculated series before we know whether a particular
change is safe. If the check fails, leave the draft alone and explain
how to reach the source. Nothing about this trial changes the format
of an instrument, the oscillator or the cost of playing it.
