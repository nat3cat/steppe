# ADR-0150. Compute with arrays in a score, and hear them

A signal graph describes what happens in every sample of every note. Some sounds are easier as data that is computed
once: an impulse response, a spectrum edited bin by bin, a wavetable drawn from a formula. In plain Lua that is slow,
runs out of instructions long before it has a second of audio, and cannot be played.

## Decision

- **Immutable arrays of doubles in a `buffer` namespace**, kept natively, with the functions and values of NumPy where it
  has them. Whoever knows NumPy, a person or an agent, can write one without learning much.
- **One new signal**, `b:play(position)`. Everything else about playing, looping and shaping is an ordinary voice.
- **Pay before computing.** Each operation works out its cost and memory from its arguments and asks for them first, so
  a wrong size costs an error and not a wait.
- **No bad number gets out.** A result with NaN or infinity stops at the operation that made it, with the index.
- **Rates never mix silently.**
- **Offline only.** A voice that plays a buffer cannot become an instrument.

The contract is in [music buffers](../specs/music-buffers.md).

## Alternatives

- **Change arrays in place**, as NumPy does. Two names for one array make a score's result depend on order; masks and
  `where` cover the edits.
- **Put arrays into generated scripts.** They would need rules for size, identity and editing of their own. A component
  or a DSP script does live processing; `harmonics` carries a short cycle.
- **A list of grains or frames only.** A dense cloud then holds all of them at once, so `mix` and `istft` also take a
  function that makes one at a time.
