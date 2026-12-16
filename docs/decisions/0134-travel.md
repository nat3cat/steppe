# ADR-0134. A speed change starts here

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md) and [ADR-0124](0124-inside-a-note.md).

**Extension, 2026-12-16.** [ADR-0143](0143-wrap.md) adds an explicit
way to repeat a motion. The distance itself keeps accumulating.

## The musical problem

At C4 a recording plays at its original speed. At C5 it plays twice as
fast. What happens if I bend up an octave two seconds into the note?
Multiplying the elapsed time by the current rate jumps to four seconds.
I'd like to hear the rest of this syllable speed up.

A piano has the same problem. The two pickups of
[Tines](../demos/glasshouse/tines.lua) use different oscillators. The
one with phase modulation needs to bend with the other. Multiplying
the current pitch by elapsed time can put them half a cycle apart after
a one-cent bend.

## Decision

Give every voice `travel(rate)`. It reads the distance covered up to
the current frame and then takes a step at the new rate. Count the
steps in a double and divide by the sample rate on read. Each key starts
at zero. Either direction is allowed. The result keeps going through
the release and across render blocks.

- Read tape with `sample(start + travel(speed))`. Change `start` when
  you really want to jump.
- Get cycles from `travel(pitch)`. Change the phase of a harmonic
  explicitly in `sin(tau * n * cycles + shift)`.
- On a held note, turn up the damping with `exp(-travel(1/ring))`.
  Turning it back down won't restore the energy already lost.

The [score specification](../specs/music-code.md#keeping-a-moving-rate-continuous)
sets the order of operations. Tests cover movement across block edges,
reversal outside a sample, pedal-like release, automation, pitch bend,
an active keyboard knob and a stolen voice.

## Trade-offs

A speed argument on the sampler would solve the first example. A new
phase inlet would solve the second. The same small operation lets a
musician build either one and invent other gestures too. It adds no
sample buffers or callback allocations. Existing scores keep the
meaning of `t`, including deliberate scrubbing. The writer chooses
when to use the new operation.

A distance has no natural end. The recording reader still returns
silence outside the source. There is no built-in loop or crossfade.
Neither a jump in the start position nor an explicit phase discontinuity
is smoothed automatically.
