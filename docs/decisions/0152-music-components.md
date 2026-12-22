# ADR-0152. Write a small processor once and use it in a score

A one-pole with its own clamp, a clipper with a certain curve, a slew limiter: small things that the built-in signals do
not have. The way out was a whole DSP plug-in, which leaves the score and does not know a note's pitch.

## Decision

- **`component [[ … ]]` takes a struct with fields and one `process()`**, in a straight-line part of the C++ that DSP
  scripts use. The same lines work in both.
- **It is checked once into a list of instructions.** Offline those are interpreted; for a live instrument they are
  printed as C++ with generated names. The musician's text is never pasted, so it cannot do more than it was checked for.
- **No branches or loops.** The cost of a sample is a count that a musician can foresee. `min`, `max`, `clamp` and `sign`
  cover most choices.
- **Every note and side has fresh state**, and one bad sample silences itself and resets the fields.
- **`delay()` in a score is a component**, so there is one kind of delay to trace, limit and export.
- **A component can be a rack module.** The score declares it; only `music.module` installs it, since checking a score
  must not change a library that racks play from.

The contract is in [components](../specs/music-components.md).

## Alternatives

- **Lua for each sample.** Too slow, and impossible in an audio callback.
- **All of the DSP language in a score.** It needs the compiler to check, and a budget for loops. What needs arrays or
  conditions is a DSP script.
- **Generated names in the identity.** Then `OnePole` and a renamed copy would share an installed definition, and one
  author would get the other's source back. So the id also covers the canonical text.
