# ADR-0132. Move a band across the harmonics of a note

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md) and [ADR-0124](0124-inside-a-note.md).

## The listening test

The *Glasshouse* lead moves three regions of strong harmonics as each
note opens. A direct translation into Lua works. It takes hundreds of
signal nodes per note, too many for a playable instrument. In a
level-matched shuffle, a saw through three moving band-pass filters
sounded more like brass, even with two filters per band. Keeping equal
phase and estimating the spectral slope once per band came close to
the original. This was an audio model's assessment of one phrase.

## Decision

Give the score one pitched oscillator, `formant(hz, centre, width)`.
The musician chooses how many bands to combine, their relative levels
and motion, the fundamental and any breath or noise. Each band remains
individually audible and measurable inside a note. Its frequency,
centre and width can move at every sample.

Sum only nearby sine harmonics. The precise limits, weights and phase
convention are in the [music code spec](../specs/music-code.md#a-moving-band-of-harmonics).
The width limit bounds the work even for an extremely low fundamental.
Two recurrences replace per-harmonic calls to the exponential and sine.

## Consequences

- Use the same source for the offline calculation and the function in
  generated scripts. Its syntax must stay within the DSP subset of C++.
  Changing the generated function, including its spelling, changes the
  identity of instruments using it.
- The cost of one signal operation can now exceed one node. A band
  counts as 16 in the audio and live budgets. This covers roughly the
  cost of the widest band compared with a sine in a release build on
  the development machine. It is a work estimate. It cannot guarantee
  a particular polyphony on a particular CPU.
- The language still permits a loop over arbitrary partials. Use one
  when their frequencies need to move independently. Use a filter or
  a [ringing mode](0131-ringing-modes.md) to respond to a recording.
