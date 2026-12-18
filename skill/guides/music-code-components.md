# Write a small processor

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide writes per-sample processors with `component [[...]]` and walks through Rainbell.

Three tools compute beyond the built-in signals. Pick by where the work
has to happen.

| You want | Use | Where it runs |
| --- | --- | --- |
| An array computed once: an impulse response, a spectrum edited bin by bin, a wavetable | [`buffer`](music-buffers.md), heard with `b:play(t)` | Offline only. A voice that plays a buffer previews, traces and renders, but `music.instrument` refuses it with `music.buffer` |
| A filter, clipper or resonator with its own state inside a playable voice | `component [[...]]` | Every sample of every strike, in previews and on Script Player keys |
| Spectral processing of a live signal: block convolution, correlation, peak picking | A DSP script with an `Fft` member ([dsp-language.md](dsp-language.md#spectral-work-fft)) | Inside the plug-in, on any track |

A component is a `struct Name : Processor` with `double` fields that
start from a number and one `double process(...)` taking 1 to 4 `double`
inputs. The body holds `const double` locals, assignments to fields and
one `return` at the end. There is no `if`, loop, comparison, array or
second method: choose with `min`, `max`, `clamp` and `sign`. Available
functions are Script Player's double math (`sin`, `exp`, `tanh`, `abs`,
`clamp`, `lerp`, `mtof` and the rest), plus `rate`, `pi` and `twoPi`. It
is not general C++. A processor that needs branches, loops, arrays or
several methods belongs in a [DSP script](dsp-language.md), which is a
wider but still restricted C++ subset: no pointers, `new`, `std::`,
templates or recursion (see
[Types and statements](dsp-language.md#types-and-statements)).

```lua
local soft = component [[
struct OnePole : Processor {
    double y = 0;
    double process(double in, double hz) {
        const double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate);
        y += g * (in - y);
        return y;
    }
};]]
local bright = knob("Bright", 2000, 200, 6000)
local velvet = instrument("Velvet",
    soft(saw(pitch), 300 + bright * velocity) * adsr(.004, .05, .7, .08), {gain = .3})
play(velvet, 0, 45, .5, {velocity = 1})
play(velvet, .5, 69, .25, {velocity = 100/127, turn = {Bright = -1500}})
```

Call the component like a function. Its arguments are ordinary signals,
so knobs, velocity, `t` and turns reach it. Each strike gets its own
copy, starting from the field values you wrote. A field read after an
assignment sees the new value, and all fields are stored together after
`return`, so `const double t = a; a = b; b = t;` swaps. If the output or a
field stops being finite, that sample is 0 and every field returns to its
starting value: a dropout means the maths needs fixing. Errors are
`music.component` with the line and column inside the component text and
a hint.

## Tune a string

In score Lua, try a pulse of noise through a line one period long.
Shorten the delay to raise the pitch. Increase feedback toward 1 for a
longer ring.

```lua
local pluck = noise() * decay(.003)
local stringTone = delay(pluck, 1 / pitch, .96, .04)
play(.15 * (pluck + stringTone) * adsr(.001, .1, .8, .2), 0, 57, 2)
```

### Name the feedback and maximum

In Lua prefer `delay(pluck, 1 / pitch, {max=.04, feedback=.96})`.
The positional forms put the maximum in different places.

| Where | Call | Third | Fourth |
| --- | --- | --- | --- |
| Score Lua | `delay(signal, seconds [, feedback [, maxSeconds]])` | feedback, default 0 | longest delay, optional |
| Inside `component [[...]]` | `delay(signal, seconds, maxSeconds [, feedback])` | longest delay, a literal number, required | feedback, default 0 |

So the Lua line above is `delay(pluck, 1 / hz, .04, .96)` inside a C++
body. Both forms return only the delayed (wet) sound, so mix the dry
signal yourself, and both start fresh on each strike.

### Dynamic lengths, clamps and the default

The longest delay is fixed when the score is compiled; `seconds` can
then move under it every sample. In Lua:

- A positive number `seconds` with no `maxSeconds` is its own maximum:
  `delay(x, .01)` holds 0.01 s.
- A signal `seconds` (or 0, or a negative number) gets 0.05 s unless you
  pass `maxSeconds`: `delay(x, 1 / pitch, .96)` covers pitches down to
  20 Hz. For a lower string or a slow sweep, name it:
  `delay(x, .01 + .005 * sine(.3), .3, .02)`.
- `maxSeconds` is a number in (0, 2]. A number `seconds` above it, or
  above 2 without it, is refused with `music.arguments`.

While playing, a length longer than the maximum reads at the maximum,
a length under one sample (0, negative or not finite) reads one sample
back, and feedback is clamped to ±0.999 so every loop decays.

### Stereo, and the voice's total

A stereo operand runs one line per side. A voice's delay memory is
shared by everything in it: every delay call, every use of a component
that delays, and each stereo side add their maximum to one total. Allow
up to 8 seconds across 64 lines, and up to 2 seconds per line.
This stereo echo reserves two seconds total. Try changing the delay
to `seconds(.75)` to hear dotted eighths at the project tempo.

```lua
local x = stereo(saw(220), saw(330)) * decay(.08)
emit(x + .5 * delay(x, .5, {max=1, feedback=.35}), 0, 4)
```

The refusal is `music.limit`, path `/source`, on the line of the delay
that tips the voice over. Lower `maxSeconds`, or delay once and reuse the
result. Distinct maxima are also limited: each is its own built-in
component, so round them up to a few shared values like 0.01 or 0.05.

A processor can use eight delay calls. When run directly over buffers it
has up to 16 seconds in all. For a playable instrument, the memory cost
also depends on the number of voices. Reduce `voices` for a long delay.
The
[Threadwood example](music-code.md#example-files) uses five short lines
for the pluck, the string and three open strings.

## Run it over data

Pass a buffer instead of a signal and the same function filters data:
`soft(x, 800)` returns a new buffer the length of `x`, at `x`'s rate.
This is the way to run a recurrence (IIR filter, envelope follower,
feedback comb) over a recording or a computed array.

Choose a recording as input. This score sweeps a filter up through it
and uses the original loudness to shape the result.

~~~~lua
local soft = component [[
struct OnePole : Processor {
    double y = 0;
    double process(double in, double hz) {
        const double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate);
        y += g * (in - y);
        return y;
    }
};]]
local x = buffer.input(0)
local smooth = soft(x:abs(), 20)        -- envelope follower
local swept = soft(x, buffer.linspace(200, 4000, #x):with_rate(x:rate()))
emit((swept * smooth):normalize(.5):play(t), 0, beats, 1)
~~~~

Numbers repeat for every frame. Buffers must be real and share one
length and rate, and signals cannot be mixed in: `soft(x, saw(220))`
fails with `music.buffer`. Each call starts from the field values you
wrote, and `rate` is the buffer's rate. It costs the component's
instructions plus fields, inputs and one, per frame, from the buffer
work budget.

## Walk through Rainbell

Rainbell is a bell whose pitch settles with its own stored energy,
written as one component with four inputs (`drop`, `hz`, `ring`, `bend`).
Its score is [rainbell.lua](music-code.md#example-files). The
notes beside it are `docs/demos/rainbell/README.md` in the Steppe source
tree.

1. **Hear it.** `music.check`, then `music.preview` with the text of
   `rainbell.lua` at 92 BPM. Use `"length":18` throughout this walkthrough.
   Strike one key loud and soft to compare the glide.
   `{"source":"<rainbell.lua>","length":18,"key":43,"velocity":1,"hold":1.5}`, then
   `velocity:0.3`.
2. **Look inside the note.** Run `music.trace` with the same key and
   `"instrument":"Rainbell"`. The stage with `op:"component"` has
   `component.name`, its `inputs` in `process()` order, `states`,
   `instructions`, `cost` and the canonical `source` (comments removed).
   Its `inputs` show what `drop`, `hz`, `ring` and `bend` read at the
   cursor. In the editor, open the key with **Inside key**, select the
   row marked **C++** and press **C** for the source.
3. **Listen to the stage.** Pass its `id` as `tap` to `music.preview`.
   Compare with the whole dry note by dropping `tap`.
4. **Change it.** Edit the text between `[[` and `]]`, for example the
   `2.76` mode ratio, and preview again. Trace again after editing: stage
   IDs follow the source.
5. **Take it with you.** `music.instrument` with `target:"track"` puts the
   voice on Script Player keys with its knobs and words.
   `target:"file"` writes a portable `.instrument`, and `music.collect`
   and `music.bring` carry the song to another studio. Each carries only
   the canonical component text the voice uses, never your comments or
   unused components. Equal canonical text makes the same instrument.
