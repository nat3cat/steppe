# ADR-0152. Write a small processor once and use it in music code

**Status** Accepted for development on 2026-12-17. Contract:
[music-components](../specs/music-components.md).

## The musical problem

The built-in signals cover the common shapes, but a musician often wants
one small thing of their own: a one-pole with its cutoff clamped below
Nyquist, a soft clipper with a particular curve, a slew limiter. Today the
only way is a full Script Player plug-in, which leaves the score and cannot
be played by a note's pitch and velocity.

## Decision

Music code gains `component [[ ... ]]`, taking a `struct Name : Processor`
with literal-initialised `double` fields and one `double process(...)` of
1–4 `double` inputs. Its body is straight-line: `const double` locals,
state assignments, one `return`, arithmetic and Script Player's double
math functions, `rate`, `pi` and `twoPi`. The result is called like any
other signal: `soft(saw(pitch), 300 + 2000 * velocity)`.

The text is C++ so the same lines read naturally beside Script Player
scripts and in a source export. It is a strict subset so it can be checked
completely without a C++ compiler and run by a tiny interpreter offline.

- **Checked once, executed from instructions.** The parser produces a list
  of verified instructions and a canonical spelling. Offline rendering
  steps the instructions. The Script Player export prints the instructions
  with generated names. The musician's text is never pasted into a script,
  so no comment, string or name in it can change what the generated plug-in
  does; it travels only as a quoted Lua string holding the canonical text.
- **No conditions or loops.** Branches and loops would need a much larger
  checker and budget analysis, and cost per sample would no longer be a
  simple count. `min`, `max`, `clamp` and `sign` cover most musical choices.
  They can be added later behind the same instruction model.
- **Bounded.** 4 KiB of text, 128 instructions, 16 fields, 4 inputs and 32
  levels of nesting keep parse time, per-sample work and the register file
  fixed, so a step needs no allocation.
- **Same answer both ways.** Fields are stored together after the return
  value is computed. A non-finite output or field silences that sample and
  restores every field's starting value, and tiny fields settle to zero, the
  way built-in filters do. The interpreter and the generated code apply the
  same rule with the same operations in the same order. Whole voices are
  compared offline against Script Player with tolerances, away from end
  tapers that belong to the voice rather than the component (the spec lists
  what is measured).
- **Fresh state per note and per side.** Each note starts every component
  from its declared fields, and a stereo operand runs one processor per
  side with its own state, so notes and sides never leak into each other.
- **Bounded per program too.** One program may declare at most 16 distinct
  components and check at most 256 KiB of component text. The same bytes
  declared again, as in a loop, are free; a loop that rewrites the text
  each pass hits the byte budget instead of slowing compilation.
- **Cost the musician can predict.** A component node costs one node plus
  a quarter node per instruction and field, per side. The trace shows that
  cost beside the name, inputs, field and instruction counts and canonical
  text.
- **Errors at the musician's line.** Errors carry `music.component`, the line
  and column within the component text and a hint naming the supported
  alternative.

## Consequences

- The canonical text is what travels: in the trace, in a portable voice
  (an instrument file, `music.check` source, a collected song) and in the
  instrument's identity. Private comments in the program and unused
  components never leave it.
- Comments and spacing do not change a component; names do. The live
  script uses generated names only, so it cannot tell `OnePole` from a
  renamed copy. The instrument ID therefore also hashes the canonical text
  of each component the voice runs, in the voice's node order. A renamed
  processor installs as its own definition and gives back its own source,
  and a voice without components keeps the ID it had before.
- The language is deliberately smaller than Script Player's. A component
  that needs conditions, arrays or several methods is a Script Player
  effect instead.
