# Components, delays and exported modules

A component is a small per-sample processor that a musician writes inside a [score](music-code.md), in a straight-line
part of C++:

```lua
local soft = component [[
struct OnePole : Processor {
    double y = 0;
    double process(double in, double hz) {
        const double g = 1 - exp(-twoPi * clamp(hz, 1, 0.49 * rate) / rate);
        y += g * (in - y);
        return y;
    }
};]]
play(soft(saw(pitch), 300 + 2000 * velocity), 0, 60, 1)
```

The [guide](../../skill/guides/music-code-components.md) teaches it and
[ADR-0152](../decisions/0152-music-components.md) says why it is not Lua and not all of C++. This page is the contract
of the checked core (`libs/music/src/component.h`), its uses in scores and live instruments, delays, and the export of
a component as a rack module.

## Three texts

| Text | What it is | Where it goes |
|---|---|---|
| the program | what the musician wrote, comments included | the score, and so the project |
| the canonical text | the component written again from what was checked: no comments, one spacing, every number in its shortest exact form | traces, portable voices, exported modules, the instrument's id |
| the script | printed from the checked instructions, with generated names | the Script Player |

No character of a component is ever pasted into a script, so nothing in it, a name or comment included, can change
what the script does. Comments never leave the program.

Two components are equal when their canonical texts are. The canonical text always parses back to the same component;
one that would grow past a limit when written out is refused at the start.

## The language

```
component  := "struct" Name ":" "Processor" "{" field* method "}" ";"
field      := "double" Name "=" ["-"] number ";"
method     := "double" "process" "(" input ("," input)* ")" "{" statement* "return" expr ";" "}"
statement  := "const" "double" Name "=" expr ";" | Field ("=" | "+=" | "-=" | "*=" | "/=") expr ";"
expr       := + - * / unary minus, parentheses, numbers, names, rate, pi, twoPi, function "(" args ")"
```

Functions mean what they mean in a [DSP script](../../skill/guides/dsp-language.md), including
`clamp(x, lo, hi)`, `min` and `max` on ties and NaN; both take them from
`plugins/suite/runtime/include/supple/script_scalar.h`. There are no conditions, loops or arrays, so the cost of a
sample is a count. The limits are the `kMax…` constants in `component.h`; every refusal has a hint and points at the
line and column in the score.

## One sample

1. Inputs and fields are read, and the statements run in order. An assignment is seen by the statements after it.
2. All fields are stored together after the return value is known.
3. If the result or a field is not finite, the output is 0 and every field returns to its declared value.
4. A field below 1e-30 becomes 0.

`Component::step` interprets this offline and `writeBody` prints it for the player: the same operations, in the same
order, with constants in place. `host/engine/tests/music/test_music_component.cpp` compares whole voices, to 1e-4 away from
the ends of a note. The ends differ by one frame of the fade in `oneshot`; that belongs to the voice, and the test pins
it.

`step` allocates nothing and cannot throw. The caller gives each use its own state and delay lanes.

## In a voice

- Every strike starts from the declared values, and a stereo input runs one processor for each side.
- Two calls of a component on the same inputs are one processor, as two equal oscillators are.
- It weighs one node, plus a quarter for each instruction and field, plus one for each delay, per side.
- An instrument's id includes a digest of the canonical texts the voice runs, in order, because the script cannot
  tell a renamed component from the original. A voice that runs none has the id it always had.
- A program may declare 16 different components. The same text declared again, in a loop say, costs nothing; new
  text is charged before it is parsed.

Given [buffers](music-buffers.md) instead of signals, the same function runs over data and returns a buffer: from the
declared values, once per frame, at the buffers' rate.

## Delays

`delay(in, seconds, maxSeconds [, feedback])` inside a component, and `delay(signal, seconds [, feedback [,
maxSeconds]])` in a score, are one implementation: the score's form builds a component from its maximum
(`libs/music/src/signal_delay.h`), so tracing, export and limits need nothing of their own.

- A read is linear between two samples and at least one sample back. It comes before the write.
- With feedback the line stores `in + clamp(feedback, -0.999, 0.999) * read`, so echoes come at exact multiples and
  always die away. A value that is not finite is stored as 0.
- The output is the delayed signal alone.
- One line holds up to 2 s and all lines of a voice up to 8 s, counted at 384 kHz so that a voice accepted at one rate
  is accepted at all. The error points at the delay that does not fit.
- A signal as `seconds` needs a maximum; without one it is 50 ms.

### Delay memory

- **Offline** each player of the renderer holds one note's lines. They count towards the
  [render memory](music-code.md#memory-shared-by-jobs), or the buffer memory for `buffer.render` and buffers.
- **Live** the script prepares its memory for the sample rate (`libs/music/src/delay_pool_source.cpp`). Voices with up
  to 131,072 values at 384 kHz share one buffer for 64 voices. Longer ones get a buffer for each voice the
  instrument allows, so raising its polyphony means installing it again. Past the player's 1 GiB the script stops with
  an error; it never plays shortened or dry.
- **A strike never hears the voice before it.** Each line counts how much was written since its strike, and
  reads 0 beyond that.

That count is also why the long lines are a `ScratchBuffer`, which a reset of the plug-in leaves as it is. Clearing them
took 34 ms at 48 kHz, and a block lasts 5. A hand-written script has no such guard, so the type is not part of the DSP
language. `tests/music_delay_reset.cpp` plays filled lines after a reset against a new
instance.

## Exported modules

`module(name, component, ports)` in a score declares that a component can be a rack module. It checks and records
the declaration; the score sounds and costs the same with or without it. `music.module` compiles the program and
installs the module like `module.write` ([racks](rack.md#modules-as-files)).

- Every input is a port, in the order of `process()`; there is one output and there are no knobs. Keys are the
  parameter names in snake case.
- Each of the 16 channels of a cable has its own fields and delays. The module runs as many channels as its widest
  input. A sample is [the same sample](#one-sample) as in a voice, at the rack's rate.
- The source is a pure function of the program, export and id, written from the canonical text.
- The id is `<vendor>.music-module.<name>`; installing again replaces the module with that id and the racks that
  play it change at once. A hand edit is overwritten.
- What is not supported (knobs, stereo ports, several outputs) is refused with a hint, never dropped.

## Shared numerical code

There are two families of DSP code, and code flows one way between them.

| Family | Where | May use |
|---|---|---|
| the DAW | `libs/core-dsp` and everything that links it | itself, and the header below |
| plug-ins and scripts | `plugins/template/framework`, `plugins/suite`, `modules` | nothing of the DAW: every export must build alone |

- A window, sinc, Bessel function, interpolation or phase design on the DAW's side is in
  `libs/core-dsp/include/supple/dsp/kernels.h`, once. The framework has its own copies.
- A kernel replaces code only where the result is the same bit for bit; the build has `-ffp-contract=off`, and
  `libs/core-dsp/tests/test_kernels.cpp` keeps the former formulas and compares with `==`. Where an expression rounds
  in another order the caller keeps its own: the engine's tape table, the framework's `hermite`.
- Both families use the namespace `supple::dsp` and can be in one program. A new name in `core-dsp` must not exist in
  the framework, or the linker picks one body for both. That is why scalar kernels are in `supple::dsp::kernel`.
- Kernels are real-time safe, except `RealFft` and `resample`: those allocate and stay offline.
- `besselI0` has 29 terms: exact to double precision up to 15 and too short above 20. Our Kaiser windows use at most
  11.
- The one header taken from the plug-in side is `script_scalar.h`, so that a component means the same in a score and
  a script.
