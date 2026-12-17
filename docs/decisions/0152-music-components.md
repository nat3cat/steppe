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
  way built-in filters do. The interpreter and generated code apply the same
  rule in the same order and are bit-identical on one platform.
- **Errors at the musician's line.** Errors carry `music.component`, the line
  and column within the component text and a hint naming the supported
  alternative.

## Consequences

- Score files keep components as canonical text. Equal canonical text means
  equal behaviour, so instrument identity and caching can rely on it.
- The language is deliberately smaller than Script Player's. A component
  that needs conditions, arrays or several methods is a Script Player
  effect instead.
- Integration (Lua binding, plan node and cost, renderer, trace stages,
  Script Player export and the instrument identity) follows in separate
  changes against the interface in the spec.
