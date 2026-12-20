# Music code reference

[Execution and timing](music-code.md) · [Signal ports](../generated/music-signals.md) ·
[Scheduling](#scheduling-and-effects) · [Pitch and time](#pitch-harmony-time-and-randomness) ·
[Lua subset](#lua-functions) · [Execution profiles](#execution-profiles) ·
[Limits](#limits) · [Common mistakes](#common-mistakes)

## Built-in values and controls

| Name | Kind | Meaning |
|---|---|---|
| `beats` | number | Item length in quarter beats |
| `sample_rate` | number | Project sample rate in Hz |
| `seed` | number | Nonnegative integer seed for `rand()` and `noise()` |
| `pi`, `tau` | number | Circle constants (`tau = 2 * pi`) |
| `t`, `pitch`, `velocity`, `offset`, `pressure` | signal | The note's own inputs. See [note inputs](../generated/music-signals.md#note-inputs) |
| `control(name, init, min, max)` | number | Declares a score-time control and returns its finite value |
| `inlet(name, min, max, init)` | signal | A rack control. Cable to the player's parameter, e.g. `fx_3.light` for `inlet("Light", 0, 1, .45)`. The initial value comes last here. Extracted voices use the equivalent knob. |
| `knob(name, init, min, max)` | signal | Declares a signal-time control and returns a signal node |

Declare each control name once outside loops (`min < max` and `min <= init <= max`). `control()` and `knob()` share one 64-entry control table.

## Signals

The [signal reference](../generated/music-signals.md) lists every oscillator, envelope, filter, resonator and operator. Its **Lua call** column is what you write; its **graph ports** column is what stays in the voice graph and can move during a note. An argument with no port, such as the four of `adsr` or the weights of `harmonics`, is a fixed number read once when the voice is built.

All frequency and cutoff arguments are in Hz and accept signals or finite numbers. Oscillators clamp frequency to `[-sample_rate/2, sample_rate/2]` (negative runs backward). Filter cutoffs clamp to `[0, sample_rate/2]`. Resonant filters accept signal-rate Q and clamp it to `0.1..80`. `harmonics` plays a [harmonic series](music-code-recordings.md#hold-a-few-milliseconds-on-the-keyboard), a [component](music-code-components.md#write-a-small-processor) is your own per-sample processor, and `b:play(position)` reads a computed [buffer](music-buffers.md), offline only.

A few signal helpers are not stages of their own:

| Function | Arguments | Output |
|---|---|---|
| `channels(sig)` | signal | Mono `left, right` (duplicates mono input) |
| `buffer.render(sig, seconds [, opts])` | signal, seconds, `{key, velocity, pressure, offset, gate}` | One note of `sig` as a buffer (two for stereo). See [Render a note into a buffer](#render-a-note-into-a-buffer) |

Stereo pairs evaluate left and right independently while sharing mono inputs, so computing shared envelopes or read positions in mono avoids duplicating nodes. Split a stereo pair with `local left, right = channels(sig)` before feeding one side into `stereo()`, and pass a mono position signal to `pan()`. Signal `pan()` lives inside the voice graph, can follow `by_key()`, a `knob()`, or modulation, and travels into a live Script Player instrument. Event `pan` on `play()` or `emit()` places one scheduled hit and stays in the audio score. When both are used, their left and right gains multiply.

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

## Execution profiles

The [limits below](#limits) apply to the interactive profile.
With `job:true`, `music.check`, dry `music.preview` and `music.write`
also support `background` (100× the Lua instructions, 20× the render work,
512 MiB of buffers) and `extended` (up to 300 s through 192 kHz).
These profiles exclude lanes and mix previews. `job.wait` follows a job.
`music.busy` indicates contention with other large jobs.

`profile_renderable` and `profile_refusal` refer to the selected profile.
`renderable` and `refusal` refer to interactive limits. A written take keeps
its profile for rewrites with `job:true` and for `music.revise`. Checks and
previews require an explicit profile. Rewriting with `profile:"interactive"`
restores the interactive limits.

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
| Distinct lists of harmonic weights | 32 |
| Controls (`control` + `knob`) | 64 |
| Control or instrument name | 1 to 64 UTF-8 bytes without NUL |
| MIDI part | Up to 4,096 notes and 4,096 controller events, counting repeats. Read at most 65,536 entries in 256 calls. |
| Notation | 256 calls sharing 16,384 parsed notes and a work limit on bar expansion. Schedule up to 65,536 list entries including skipped voices and up to 256 empty lists. |
| Events per item | 16,384 |
| Item length | `(0, 4096]` beats. Rendering audio or auditioning MIDI also requires `1..12,000,000` frames |
| Sample rate | `8,000..384,000` Hz |
| Interactive render work | 800,000,000 node-samples |
| Nodes in a playable voice | 192 |
| Voice sample magnitude | Finite and `<= 1e6` before gain and pan |
| Buffers | 128 MiB live, 600 million work units, 64 played buffers. See [music-buffers.md](music-buffers.md#limits) |
| Playable instruments, rendering work, harmonic weights and components | See [signal limits](../generated/music-signals.md#limits) |

## Common mistakes

- **Using `knob()` where a Lua number is required.** Passing a `knob()` into `adsr()`, `echo()`, `room()`, beat positions, durations, loop bounds, or `math.*` fails. Use `control()` for score-time numbers and `knob()` inside signal expressions.
- **Rebuilding noisy voices in a loop.** Build once before the loop and pass the handle to `play()` or `emit()`. Steppe can reuse repeated constructions at the graph limits. Each fresh `noise()` or `drift()` needs its own nodes.
- **Wrapping a named instrument handle at the call site.** Calling `play(voice * 0.5, ...)` creates an unnamed expression and drops the instrument label from the event. Adjust level with the `gain` argument of `play()`.
- **Calling `sin(440)` when you want an oscillator.** `sin(x)` is the sample-wise trigonometric function of radians, so `sin(440)` outputs a constant DC value. Use `sine(440)` for a 440 Hz oscillator, or `sin(tau * 440 * t)` for explicit phase math.
- **Dividing by `t` at note start.** `t` is `0` on the first sample of every event, so `1 / t` produces a non-finite sample and aborts the render. Add a small positive offset such as `1 / (t + 0.001)`.
- **Forgetting `nil` from `chord_at()` and `scale_at()`.** Both return `nil` when the project has no harmony or key marker at or before that beat. Provide a fallback such as `chord_at(0) or chord("Dm9")`.
- **Mixing `note()` with `play()` or `emit()`.** One program outputs either MIDI or audio. Keep them in separate scripts.
- **Passing floats to MIDI `velocity` or `channel`.** `note()` requires integer values (`1..127` and `1..16`). Wrap computed velocities with `math.floor()`.
- **Scheduling past `beats` or too short to quantize.** `beat + duration` must stay `<= beats`, and very short durations can round to zero frames or zero ticks at 960 PPQ.
- **Mixing an options table with positional values.** `play(v, 0, "C4", 1, .5, {pan = 1})` is an error. Put every optional value in the table, `{gain = .5, pan = 1}`. A bad value names its option, as in `bad option 'pan' to 'play'`.
- **Expecting velocity to scale audio automatically.** Use `velocity` in a voice expression to control a partial or filter. Use `gain` to change the final level.
- **Giving `decay()` too short a duration.** `decay()` cuts off at `beat + duration` unless extended by `adsr()` or `oneshot()`. Size `duration` to cover the decay tail within `beats`, or multiply by `oneshot()`.
- **Calling `emit()` or an unmapped key on a sparse `by_key()` voice.** Without a `fallback`, `by_key()` limits the voice to its listed keys and `emit()` carries no key. Use `play()` with a mapped key from `instrument_keys`, or supply a `fallback` number.
- **Using `offset` without reading it, or copying offset notes to MIDI.** Passing a nonzero `{offset=...}` requires a voice that references the `offset` signal, and `music.instrument` with `copy_notes:true` refuses nonzero offsets. Map fixed keyboard slices with `by_key()`, or export the voice without `copy_notes`.
- **Nesting stereo pairs or passing stereo to `pan()` position.** `stereo()` requires two mono signals and `pan()` requires a mono position. Split an existing pair with `local left, right = channels(sig)` first.
