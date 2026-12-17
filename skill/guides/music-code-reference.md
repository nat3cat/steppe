# Music code reference

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This page lists every built-in value and function with its arguments, defaults and limits.

## Built-in values and controls

| Name | Kind | Meaning |
|---|---|---|
| `beats` | number | Item length in quarter beats |
| `sample_rate` | number | Project sample rate in Hz |
| `seed` | number | Nonnegative integer seed for `rand()` and `noise()` |
| `pi`, `tau` | number | Circle constants (`tau = 2 * pi`) |
| `t` | signal | Elapsed time since event start in seconds |
| `pitch` | signal | Event frequency in Hz (`440` for `emit()`) |
| `velocity` | signal | Articulation from 0 to 1, independent of mix gain. Defaults to 1 |
| `offset` | signal | Per-hit time offset in seconds from `play()` or `emit()` options. Defaults to 0 |
| `control(name, init, min, max)` | number | Declares a score-time control and returns its finite value |
| `knob(name, init, min, max)` | signal | Declares a signal-time control and returns a signal node |

Declare each control name once outside loops (`min < max` and `min <= init <= max`). `control()` and `knob()` share one 64-entry control table.

## Signal generators, envelopes, and filters

All frequency and cutoff arguments are in Hz and accept signals or finite numbers. Oscillators clamp frequency to `[-sample_rate/2, sample_rate/2]` (negative runs backward). Filter cutoffs clamp to `[0, sample_rate/2]`.

| Function | Arguments | Output |
|---|---|---|
| `sine(freq)` | Hz | Sine oscillator (`-1..1`) |
| `saw(freq)` | Hz | Band-limited rising sawtooth (`-1..1`) |
| `triangle(freq)` | Hz | Triangle oscillator (`-1..1`) |
| `square(freq)` | Hz | Band-limited 50% pulse (`-1..1`) |
| `noise()` | none | Deterministic white noise (`-1..1`), unique per event and node |
| `drift(rate)` | changes per second | Smooth seeded movement in `-1..1`. Use `drift(0)` for a value held for the strike |
| `attack(tau)` | seconds | Exponential rise `1 - exp(-t / max(1e-9, tau))` |
| `decay(tau)` | seconds | Exponential fall `exp(-t / max(1e-9, tau))` |
| `adsr(a, d, s, r)` | finite numbers | Linear ADSR (`a`, `d`, `r` in `0..60` s, `s` in `0..1`), extends event by `r` s |
| `oneshot(sec)` | `0.002..30` s or `by_key` map | One-shot gate (`1`, then 2 ms end fade), extends event to at least `sec` |
| `by_key(table [, fallback])` | pitch-keyed table, optional number | Number at the event's nearest MIDI key. Sparse without `fallback` |
| `stereo(left, right)` | two mono signals | Stereo pair carried through math, oscillators, filters, envelopes, and `sample()` |
| `travel(rate)` | units per second, either sign | Distance since note-on, starting at zero. Use for tape, phase or progress through a gesture |
| `wrap(x)` | turns | Position within the current turn, from zero up to but excluding one. `wrap(-.25)` is `.75` |
| `channels(sig)` | signal | Returns mono `left, right` (duplicates mono input) |
| `pan(sig, pos)` | signal, mono `-1..1` | Constant-power stereo balance inside the voice graph |
| `lowpass(sig, hz [, Q])` | signal, Hz, resonance | One pole by default. With Q, a resonant lowpass |
| `highpass(sig, hz [, Q])` | signal, Hz, resonance | One pole by default. With Q, a resonant highpass |
| `bandpass(sig, hz [, Q])` | signal, Hz, resonance | Resonant bandpass with Q defaulting to 1 |
| `harmonics(hz, weights)` | Hz, list of 1–64 numbers or sine and cosine pairs | One oscillator playing a [harmonic series](music-code-recordings.md#hold-a-few-milliseconds-on-the-keyboard) |
| `formant(hz, centre, width)` | Hz for all three | One moving band of phase-locked sine harmonics |
| `resonate(x, hz, ring [, strike])` | drive, Hz, seconds, starting level | One vibrating mode. A key can strike it and a recording can keep it ringing |
| `component [[...]]` then `name(a, ...)` | 1–4 signals or numbers | Your own per-sample processor in a small C++ subset. See [Write a small processor](music-code-components.md#write-a-small-processor) |
| `b:play(position)` | seconds | A computed [buffer](music-buffers.md), offline only |
| `buffer.render(sig, seconds [, opts])` | signal, seconds, `{key, velocity, pressure, offset, gate}` | One note of `sig` as a buffer (two for stereo). See [Render a note into a buffer](#render-a-note-into-a-buffer) |

Resonant filters accept signal-rate Q and clamp it to `0.1..80`. More Q makes a narrower peak. For a changing vowel try two bandpasses on a shared sawtooth and move their centre frequencies separately.

Stereo pairs evaluate left and right independently while sharing mono inputs, so computing shared envelopes or read positions in mono avoids duplicating nodes. Split a stereo pair with `local left, right = channels(sig)` before feeding one side into `stereo()`, and pass a mono position signal to `pan()`. Signal `pan()` lives inside the voice graph, can follow `by_key()`, a `knob()`, or modulation, and travels into a live Script Player instrument. Event `pan` on `play()` or `emit()` places one scheduled hit and stays in the audio score. When both are used, their left and right gains multiply.

## Signal math

Signal operators `+`, `-`, `*`, `/`, `^`, and unary `-` work with signals and finite numbers. Unary functions `sin(x)`, `cos(x)`, `tanh(x)`, `exp(x)`, `abs(x)` and binary functions `min(a, b)`, `max(a, b)` operate sample-by-sample on signals or numbers (`sin` and `cos` take radians).

## Scheduling and effects

After `dur`, `play`, `emit`, and `note` accept either positional optional arguments (passing `nil` to keep a default) or one named options table. Mixing positional values and a table in one call, in either order, is an error. A misspelt option or a bad value names the option, as in `bad option 'pan' to 'play' (pan must be -1..1)`. For `play` and `emit`, the table keys are `gain` (`0..4`, default `0.25`), `pan` (`-1..1`, default `0`), `velocity` (`0..1`, default `1`), `send` (`0..1`, default `1`), `offset` (`0..86400` s, default `0`), `word` (an instrument's name for a gesture) and `turn` (a table of knob amounts). `send` sets how much of that strike reaches the shared effects, from dry at 0 to full at 1. `offset` is set through the table and supplies the voice's `offset` signal, so a nonzero `offset` requires a voice that reads `offset`. For `note`, the table keys are `velocity` (`1..127`, default `96`) and `channel` (`1..16`, default `1`).

| Function | Arguments and defaults | Notes |
|---|---|---|
| `instrument(name, sig [, settings])` | `name` (1..64 UTF-8 bytes), signal, optional keyboard settings | Names a voice once and returns `sig` |
| `play(sig, beat, pitch, dur [, ... or opts])` | `gain = 0.25`, `pan = 0`, `velocity = 1`, `send = 1`, `offset = 0` | Pitched stereo audio event |
| `emit(sig, beat, dur [, ... or opts])` | `gain = 0.25`, `pan = 0`, `velocity = 1`, `send = 1`, `offset = 0` | Unpitched audio event (`pitch = 440` Hz) |
| `note(beat, pitch, dur [, vel, ch or opts])` | `velocity = 96` (`1..127`), `channel = 1` (`1..16`) | MIDI note at 960 PPQ |
| `master(gain)` | `gain` `0..4`, default 1 | Linear gain for the whole performance, including sends |
| `echo(sec, fb, wet)` | `sec` `0.001..8`, `fb` `-0.99..0.99`, `wet` `0..1` | Stereo ping-pong delay (last call wins) |
| `room(sec, wet)` | `sec` `0.05..30`, `wet` `0..1` | Diffuse 8-line stereo reverb after `echo` (last call wins) |

## Pitch, harmony, time, and randomness

| Function | Arguments and defaults | Returns |
|---|---|---|
| `midi(pitch)` | pitch string or `0..127` | MIDI integer `0..127` |
| `hz(pitch)` | pitch string or `0..127` | Frequency in Hz |
| `chord(sym [, oct])` | chord symbol, `oct = 4` (`-1..9`) | 1-based table of MIDI integers (slash bass first at `oct - 1`) |
| `scale(root, name)` | pitch, scale name | 1-based table of one octave of MIDI integers |
| `chord_at(beat [, oct])` | beat `0..4096`, `oct = 4` (`-1..9`) | Project chord pitches at `beat`, or `nil` |
| `scale_at(beat [, oct])` | beat `0..4096`, `oct = 4` (`-1..9`) | Project key scale pitches at `beat`, or `nil` |
| `song_bar(beat)` | Item-relative beat | Project bar from 1 and quarter beats since its start from 0 |
| `bar(n)` | 1-based bar `1..65536` | Item-relative beat of bar `n` (`bar(1) == 0`) |
| `seconds(dur [, start])` | beats `0..4096`, `start = 0` | Elapsed seconds across the tempo map |
| `beat_at(seconds [, start])` | `0..86400` seconds, `start = 0` beats | Beat reached after that interval. Across a tempo ramp, `beat_at(seconds(2, 3), 3)` is still 5. |
| `bpm([beat])` | beat `0..4096`, default `0` | Project BPM at `beat` |
| `rand([a [, b]])` | 0, 1, or 2 numbers (`min <= max`) | Uniform float in `[0, 1)`, `[0, a]`, or `[a, b]` |

Accepted chord qualities are major (empty or `maj`), `m` (`min`), `dim`, `aug` (`+`), `sus2`, `sus4` (`sus`), `6`, `m6`, `7`, `maj7` (`M7`), `m7` (`min7`), `mMaj7`, `dim7`, `m7b5` (`ø`), `7sus4`, `add9`, `9`, `maj9`, `m9`, `7b9`, `7#9`, `11`, `m11`, `13`, and `5`, with optional `/Bass` such as `"C/E"`.

Accepted scale names are `major`, `minor`, `harmonic_minor`, `melodic_minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `locrian`, `major_pentatonic`, `minor_pentatonic`, `blues`, and `chromatic`.

## Render a note into a buffer

`buffer.render(sig, seconds [, {key, velocity, pressure, offset, gate}])`
plays one note of `sig` while the score compiles and returns its dry output
as a [buffer](music-buffers.md) of `seconds` at `sample_rate`. A stereo
signal returns two buffers. `key` defaults to `A4`, `velocity` to 1 and
`gate` (seconds to note-off, for `adsr`) to `seconds`. The note has no gain,
pan, taper or effects, adds nothing to the score and costs buffer work.

```lua
local hit = buffer.render(sine(pitch) * decay(.08), .25, {key = "E5"})
emit(buffer.concat(hit:reverse(), hit):play(t), 0, 2)
```

## Lua functions

Beyond the music functions, a program has `assert`, `error`, `ipairs`,
`select`, `type`, `tonumber` and `math`, plus:

| Name | Notes |
|---|---|
| `pairs(t)` | Keys in order: numbers ascending, then strings byte by byte, then `false`, `true`. Other key types are an error |
| `print(...)` | Adds one line to the report named `print`. Don't also call `report("print", ...)` |
| `tostring(v)` | `5.0`, `2.5`, `1e+15`, `table`, `signal`. Never an address or a locale's digits |
| `table.insert`, `remove`, `concat`, `unpack`, `sort` | As Lua 5.4. `sort` is stable |
| `string.format`, `len`, `sub`, `rep`, `upper`, `lower` | Also as methods, `s:upper()`. `format` takes `%d %i %x %X %o %c %f %e %g %s %%` with flags, width and precision up to two digits. No `%q` or `%a` |
| `math.random([m [, n]])` | As Lua 5.4, drawing from the seeded stream that `rand()` uses |
| `math.randomseed(n [, m])` | Restarts that stream. `math.randomseed(seed)` repeats the score's own sequence |

Not available: `next`, `raw*`, `pcall`, `load`, `require`, `io`, `os`,
`debug`, `coroutine`, `utf8`, metatables, `_G`, `string.find`, `match`,
`gmatch`, `gsub`, `byte`, `char`, `table.move` and `table.pack`. Calling one
gives a hint, such as `use table.unpack(list)` for `unpack`. These functions
count against the instruction budget and the 4096-byte string limit.

```lua
local levels = {kick = .5, rim = .2, hat = .12}
local hit = noise() * decay(.03)
local beat = 0
for name, gain in pairs(levels) do -- hat, kick, rim
    emit(hit, beat, .5, {gain = gain})
    print(string.format("%s at beat %d", name, beat))
    beat = beat + 1
end
emit(hit, 3 + math.random(0, 1) / 2, .25)
```

## Limits

| Resource | Limit |
|---|---|
| Source text | 1 to 65,536 UTF-8 bytes without NUL |
| Lua memory | 8 MiB total including Lua overhead, 4096 bytes of content per string |
| Lua VM instructions | 2,000,000 |
| Tables read by music functions | 4,194,304 slots scanned in total. Rebuild large emptied tables before reusing them, since they keep their old storage. |
| Signal nodes created | 32,768 |
| Nodes per voice | 1,024 |
| Nodes across distinct voices | 131,072 |
| Named instruments | 32 |
| `by_key` calls | 32 per program (declare outside note loops) |
| Nodes in one playable instrument | 192 after sharing repeated expressions (16 per `formant`, `2 + ceil(n/2)` for `n` harmonic weights, stereo counts both sides) |
| Distinct lists of harmonic weights | 32 |
| Controls (`control` + `knob`) | 64 |
| Control or instrument name | 1 to 64 UTF-8 bytes without NUL |
| MIDI part | Up to 4,096 notes and 4,096 controller events, counting repeats. Read at most 65,536 entries in 256 calls. |
| Notation | 256 calls sharing 16,384 parsed notes and a work limit on bar expansion. Schedule up to 65,536 list entries including skipped voices and up to 256 empty lists. |
| Events per item | 16,384 |
| Total node-samples rendered | 800,000,000 |
| Item length | `(0, 4096]` beats. Rendering audio or auditioning MIDI also requires `1..12,000,000` frames |
| Sample rate | `8,000..384,000` Hz |
| Voice sample magnitude | Finite and `<= 1e6` before gain and pan |
| Buffers | 128 MiB live, 600 million work units, 64 played buffers. See [music-buffers.md](music-buffers.md#limits) |
| One component | 4096 bytes of text, 1–4 inputs, 16 fields, 128 instructions (each operator, call and distinct constant), 32 levels of nesting, names up to 63 bytes |
