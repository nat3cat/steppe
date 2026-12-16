# ADR-0146. Play a handful of harmonics from a recording

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md) and [ADR-0128](0128-portable-instruments.md).

## What can you hold from a clap?

The clap in *Glasshouse* contains three little strikes. Playing each
one as a sample makes a set of short percussion sounds. Repeating a
piece of the recording at the frequency of a key makes a surprisingly
good reed. That approach already works with `sample` and `wrap`.

I wanted to tune the balance of the harmonics before giving that reed
to a musician. I tried holding the strongest peaks from `partials`.
Most of the upper ones landed around harmonics 35 to 38. What I heard
was a small bell. Taking the first 34 harmonics **in order** from each
of the three strikes and shifting the emphasis towards the fifth
harmonic gave me a much more convincing change from hands into brass.
That version kept the phase of each harmonic. Written as individual
sines, the instrument cost 793 nodes. A playable voice has 192.

## Decision

Keep two operations independent.

- `cycle` takes a piece of a recording and treats it as one period.
  It returns ordinary Lua numbers, a sine and a cosine coefficient
  for each harmonic. The chosen length determines what constitutes
  one repetition. It can be much shorter than a recognisable note.
- `harmonics` plays a list of weights with one moving pitch. The author
  can write the numbers directly, calculate them, take them from
  `cycle`, or edit the resulting list in Lua before making the signal.
  Each voice keeps a snapshot. Two such signals on the same pitch
  stay in phase when the musician moves between them.

A short direct Fourier sum needs no transform of the rest of the
recording. Leave out the mean, the unpaired Nyquist component and
anything above the requested count. With no amplitude window the
endpoints meet exactly as they would in a loop. Choosing different
endpoints changes the timbre, which is particularly useful on noise.
During playback fade each harmonic before the output Nyquist frequency.
The exact rules and bounds are in [music code](../specs/music-code.md#playing-the-harmonics-of-a-cycle).

## Consequences

The score keeps its recording and can take a fresh reading. A portable
instrument made solely from these readings keeps numbers. Its player
does no file I/O or spectrum analysis. An instrument using `sample`
too still takes the recording with it. Even a short list of weights
can reproduce much of a short excerpt. Treat it as derived audio when
deciding what to share.

One bounded loop implements the oscillator in the native renderer and
in generated DSP. The same experiment now costs 175 weighted nodes.
The budget counts each harmonic pair even on keys where it fades out.
This gives a useful bound for slow or reversed motion and changing
pitch. Render times depend on the machine and polyphony.

It is still possible to choose the wrong period. A very short cycle
may contain hardly any signal. Repeating two periods as one puts most
of the energy at twice the requested pitch. Picking the length and
checking the result are creative choices. Do not silently infer a root
or try to follow the recording's changing pitch.
