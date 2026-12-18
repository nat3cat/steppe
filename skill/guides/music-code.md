# Music code

A music code program is a Lua 5.4 script (`lua/1`) that describes both a musical score and its synthesis graph. Evaluation runs offline in a fresh sandbox. A score can make stereo audio, editable MIDI, a drawing on a mixer lane or a report.

This core guide is enough to write, hear and keep a score. Load a task guide when the work calls for it:

| Task | Guide |
|---|---|
| Every built-in value and function, chord and scale names, all limits | [Reference](music-code-reference.md) |
| Find, revise and audition the scores already in a song | [Scores in a song](music-code-songs.md) |
| Read piano-roll notation into notes and shape timing and touch | [Phrases and feel](music-code-phrases.md) |
| Vowels, per-note slides, named words, ringing strings, pressure, mapped kits | [Shape a voice](music-code-voices.md) |
| Sample, measure or imprint a recording (`input`), grain clouds | [Recordings](music-code-recordings.md) |
| Pedals and controllers, answering a MIDI part, keeping a player's edits | [MIDI performances](music-code-midi.md) |
| Draw on a volume, pan or width lane | [Mixer lanes](music-code-lanes.md) |
| Make a playable instrument, share it, edit it on a track, use the library | [Instruments](music-code-instruments.md) |
| Play a rack voice, send notes to a patch, record gestures and share the song | [Music and racks](music-code-racks.md) |
| Hear inside one strike, find an event or an expensive voice | [Inspect a note](music-code-inspect.md) |
| A per-sample processor with its own state (`component`) | [Small processors](music-code-components.md) |
| Arrays computed once, offline (`buffer`) | [Music buffers](music-buffers.md) |

## The first minute

Ask MCP for `describe {"group":"music"}`. Send the following requests to
`exec`, using the same source for the check, the listen and the write.

```jsonl
{"command":"music.check","args":{"source":"play(sine(pitch)*decay(.18), 0, 'Bb4', 1)","outline":true}}
{"command":"music.preview","args":{"source":"play(sine(pitch)*decay(.18), 0, 'Bb4', 1)"}}
{"command":"music.write","args":{"source":"play(sine(pitch)*decay(.18), 0, 'Bb4', 1)","new_track":true,"name":"First drop"}}
```

The preview comes back as inline MP3 audio. Set `preview:false` for a
float WAV. Read the peak before you raise the level. Use `query` for
`music.examples` to find longer starters and for `music.get` with the
returned `item` ID to recover the exact source.

## How a program runs

A script works with two kinds of values.

- **Score values** are ordinary Lua numbers, strings, and tables. Loops, conditionals, `control()`, and helper calls run once at compile time to decide timings, pitches, and counts.
- **Signals** are opaque graph nodes returned by oscillators, filters, envelopes, `knob()`, `by_key()`, stereo helpers, and built-in voice inputs (`t`, `pitch`, `velocity`, `offset`, `pressure`). Arithmetic operators (`+`, `-`, `*`, `/`, `^`, unary `-`) combine signals with signals or finite Lua numbers.

Each distinct root signal passed to `play()` or `emit()` is lowered once into a voice graph and executed natively in 256-sample blocks. Binding a voice to a local variable and passing that same handle to every note reuses one compiled graph. Referencing a node twice inside one expression (such as `local n = noise()` then `n - n`, or sharing one `adsr` across filter cutoff and amplitude) evaluates that node once per note.

The sandbox has the basic Lua functions, `math`, sorted `pairs`, `print` (to a report named `print`), `tostring`, and the common `table` and `string` functions. Every one is deterministic: `pairs` visits keys in order and `math.random` shares the seeded stream of `rand()`. `io`, `os`, `load`, `require`, `pcall`, `coroutine`, metatables, the string pattern functions and `_G` are absent, and the error names what to use instead. The [reference](music-code-reference.md#lua-functions) lists each function. Programs load as UTF-8 source text only.

## Units and timing

- **Beats** are item-relative quarter beats starting at `0`. Every event needs a positive duration with `beat + duration <= beats`. Audio needs at least one frame and MIDI needs one tick.
- **Seconds** apply to `t`, `offset`, `attack()`, `decay()`, `adsr()`, `oneshot()`, `echo()`, `room()`, and the return value of `seconds()`. Convert musical durations to seconds with `seconds(dur_beats)` (or `seconds(dur_beats, start_beat)`) so delays and envelopes follow the project tempo map.
- **Frequency and pitch** use Hz for oscillators and filters (`sine(440)`), and either MIDI integers `0..127` or pitch strings (`"C4"`, `"Eb3"`, `"F#5"`, `"n60"`) for `play()`, `note()`, `midi()`, `hz()`, and `scale()`. `play()` and `hz()` also take fractional keys. For example, `69.25` is 25 cents sharp of concert A. Middle C is `"C4"` (`60`) and concert A is `"A4"` (`69`, `440` Hz).
- **Gain and pan** apply on `play()` and `emit()`, and signal `pan()` balances a voice inside its graph. Default `gain` is `0.25` (range `0..4`) and default `pan` is `0` (range `-1..1`, left to right). Both event and signal panning use constant power (`left = gain * sqrt(1 - pan)`, `right = gain * sqrt(1 + pan)`). Output receives no automatic normalization, so keep summed peaks inside `-1..1`.
- **Envelope tails** behave differently for `adsr()`, `oneshot()`, and `decay()`. An `adsr()` holds until note-off (`beat + duration`) and extends the event render window by its release time, clipped at the item end `beats`. A `oneshot()` holds from `t = 0` for its fixed or per-key duration, fades out over its final 2 ms, and extends short hits to at least that length, clipped at `beats`. A `decay()` starts at `t = 0` and ends at note-off unless extended by `adsr()` or `oneshot()`, so include its ring time in the event duration when used alone. Every event gets a 2 ms linear end taper to prevent clicks while keeping sharp attacks.
- **MIDI and audio** stay in separate programs. Schedule at least one event to hear or write a score. A named instrument by itself is enough to check, export, or strike with `music.preview` and `key`. Use `play` and `emit` for audio or `note` for MIDI. Keep `knob`, `instrument`, `master`, `echo`, and `room` in audio programs. MIDI notes quantize at 960 PPQ with 1-based channels `1..16` and velocities `1..127`.
- **Global stereo effects** (`echo()`, `room()`) process the stereo mix of the individual effect sends inside the item length, with `echo()` feeding `room()`. Both add their wet signal on top of the dry mix. Calling either function again replaces its previous settings.

## Functions at a glance

Signatures, defaults and ranges are in the [reference](music-code-reference.md).

- **Voice inputs (signals):** `t`, `pitch`, `velocity`, `offset`, `pressure`. **Score numbers:** `beats`, `sample_rate`, `seed`, `pi`, `tau`.
- **Controls:** `control(name, init, min, max)` returns a score number; `knob(name, init, min, max)` returns a signal.
- **Sources:** `sine`, `saw`, `triangle`, `square`, `noise`, `drift`, `harmonics`, `formant`, `resonate`, `sample` (with `input`).
- **Echoes and tuned strings.** Mix the wet sound back in with `x + .4 * delay(x, .5, {feedback=.45, max=1})`. A moving tap stops at .05 seconds unless you supply a maximum. Allow 2 seconds per line and 8 seconds per voice including both stereo sides. See [delay examples](music-code-components.md).
- **Envelopes and motion:** `attack`, `decay`, `adsr`, `oneshot`, `travel`, `wrap`, `by_key`.
- **Filters and stereo:** `lowpass`, `highpass`, `bandpass`, `stereo`, `channels`, `pan`.
- **Signal math:** `+ - * / ^`, unary `-`, `sin`, `cos`, `tanh`, `exp`, `abs`, `min`, `max`.
- **Scheduling:** `instrument(name, sig [, settings])`, `play(sig, beat, pitch, dur [, opts])`, `emit(sig, beat, dur [, opts])`, `note(beat, pitch, dur [, opts])`, `master`, `echo`, `room`. `play` and `note` also take a list from `phrase()` or `part()`.
- **MIDI controllers:** `pedal`, `cc`, `midi_control`.
- **Pitch, harmony and time:** `midi`, `hz`, `chord`, `scale`, `chord_at`, `scale_at`, `phrase`, `song_bar`, `bar`, `seconds`, `beat_at`, `bpm`, `rand`.
- **Reading a recording or part:** `level`, `hits`, `pitches`, `partials`, `cycle`, `part`, `part_pedals`, `part_controls`. `report(name, value)` adds a reading to the check result.
- **Lane drawings:** `curve`, `base`.

## Examples

Each example is self-contained and fits the default 4 quarter beats at 120 BPM.

### Lyrical bell

A named inharmonic bell voice using `instrument()`, `knob()`, `chord()`, tempo-synced `echo()`, and `room()`.

```lua
local ring = knob("Ring", 0.32, 0.08, 0.9)
local sheen = knob("Sheen", 0.35, 0.0, 0.8)

local bell = instrument("Glass Bell",
    (sine(pitch)
     + sheen * sine(2.756 * pitch) * decay(0.14)
     + 0.45 * sheen * sine(5.404 * pitch) * decay(0.055))
    * attack(0.004) * decay(ring))

local notes = chord("Fmaj9", 4)
local steps = {
    { 0.00, notes[1], 2.00, 0.24, -0.35 },
    { 0.50, notes[3], 1.75, 0.20,  0.25 },
    { 1.25, notes[4], 1.50, 0.22, -0.15 },
    { 1.75, notes[5], 1.75, 0.18,  0.40 },
    { 2.50, notes[2], 1.50, 0.21,  0.00 },
}

for _, step in ipairs(steps) do
    play(bell, step[1], step[2], step[3], step[4], step[5])
end

echo(seconds(0.75), 0.28, 0.24)
room(1.8, 0.22)
```

### Rhythmic texture

Sixteenth-note percussion driven by a scalar `control()` for swing, per-event `noise()`, pitch-swept sine synthesis, and `emit()`.

```lua
local swing = control("Swing", 0.05, 0.0, 0.12)

local kick = instrument("Kick",
    tanh(1.5 * sine(48 + 150 * decay(0.03)) * decay(0.14)))
local hat = instrument("Brush",
    highpass(noise(), 4500) * decay(0.022))
local rim = instrument("Rim",
    lowpass(sine(540 + 280 * decay(0.008)) * decay(0.032)
            + 0.35 * highpass(noise(), 2200) * decay(0.007), 2600))

local kick_steps = { [0] = true, [6] = true, [10] = true }
local rim_steps  = { [4] = true, [11] = true, [14] = true }

for step = 0, 15 do
    local offbeat = (step % 2 == 1) and swing or 0
    local at = step * 0.25 + offbeat
    local accent = (step % 4 == 0) and 0.16 or 0.09
    emit(hat, at, 0.12, accent + rand(0.0, 0.04), rand(-0.4, 0.4))
    if kick_steps[step] then
        emit(kick, at, 0.45, 0.42, 0)
    end
    if rim_steps[step] then
        emit(rim, at, 0.18, 0.24, -0.25)
    end
end

room(0.45, 0.12)
```

### Native MIDI

Two-channel MIDI writing a bass line on channel 1 and a broken chord figure on channel 2, reading project harmony when present and falling back to `Dm9` and D Dorian.

```lua
local density = control("Density", 8, 4, 16)
local tones = chord_at(0, 4) or chord("Dm9", 4)
local keys = scale_at(0, 5) or scale("D5", "dorian")

local root = tones[1] - 12
local fifth = root + 7
note(0.0, root,  1.25, 108, 1)
note(1.5, fifth, 0.75,  92, 1)
note(2.5, root,  1.25, 104, 1)

local steps = math.floor(density)
local grid = beats / steps
for i = 0, steps - 1 do
    local at = i * grid
    local key = tones[(i % #tones) + 1]
    if i == steps - 1 then
        key = keys[3]
    end
    local vel = math.floor(72 + (i % 2) * 18 + rand(0, 12))
    note(at, key, grid * 0.85, vel, 2)
end
```

### Filtered chord pad

Rolled `Am7` to `Fmaj7` voicings with detuned saws, a sub-octave triangle, `adsr()` release tails, and a `velocity`-scaled `lowpass()` sweep.

```lua
local cutoff = knob("Cutoff", 900, 200, 4000)
local detune = knob("Detune", 0.004, 0.0, 0.015)

local env = adsr(0.05, 0.35, 0.65, 0.35)
local shimmer = 1 + 0.006 * sine(4.5)
local raw = (saw(pitch * (1 - detune))
             + saw(pitch * (1 + detune))
             + 0.6 * triangle(pitch * 0.5)) * 0.35
local pad = instrument("Warm Pad",
    lowpass(raw, cutoff + 3500 * velocity * env) * env * shimmer)

local progression = {
    { 0.0, "Am7",   1.75, 0.20 },
    { 2.0, "Fmaj7", 1.50, 0.18 },
}

for _, change in ipairs(progression) do
    local voicing = chord(change[2], 3)
    for i, key in ipairs(voicing) do
        local spread = -0.45 + 0.9 * (i - 1) / (#voicing - 1)
        local lag = (i - 1) * 0.03
        play(pad, change[1] + lag, key, change[3] - lag, change[4], spread, 0.85 - i * 0.1)
    end
end

room(2.2, 0.28)
```

## Recordings, MIDI parts and lane drawings

Each needs a binding on the request in addition to `source`.

### Play a recording

Pass an audio item as `input` (the editor calls it **Material**). Build a voice that reads the recording once, outside any loop, and read `offset` so each hit can start at a different point.

~~~~lua
local x = offset + t
local window = sin(pi * t / 0.12)^2 * oneshot(0.12)
local grain = instrument("Grain",
    stereo(sample(x, 1), sample(x, 2)) * window)
play(grain, 0, "C4", 0.05, { offset = 0.25, gain = 0.25 })
~~~~

More in [Recordings](music-code-recordings.md).

### Answer a MIDI part

Pass a MIDI item as `part` and an audio item as `input`. This plays the recording at its original speed on D4, follows the pianist's touch and holds each note through the sustain pedal.

~~~~~lua
local rate = pitch / hz("D4")
local key = instrument("Bellows", sample(travel(rate)) * adsr(.003, .3, .67, .12))
local tune = part()
for _, n in ipairs(tune) do
    play(key, n, {duration = n.ring, gain = .43})
end
report("First pedal or controller", part_controls()[1] or "none")
~~~~~

More in [MIDI performances](music-code-midi.md#answer-a-midi-performance).

### Draw on a mixer lane

Pass a volume, pan or width envelope as `env` with `position` and `length`. This dips the lane and returns, relative to the existing curve.

~~~lua
local depth = control("Depth", 4, 0, 12)
local turn = beats * 0.3
curve(0, base(0), "slow")
curve(turn, math.max(target_min, base(turn) - depth), "bezier", 0.45)
curve(beats, base(beats))
~~~

More in [Mixer lanes](music-code-lanes.md).

## Main limits

A program has 64 KiB of source, 8 MiB of Lua memory (4096 bytes per string), 2,000,000 Lua instructions, 32,768 signal nodes, 1,024 nodes per voice, 32 named instruments, 64 controls, 16,384 events and 800,000,000 node-samples of rendering. An item is up to 4096 beats. A playable instrument fits in 192 nodes. The full table is in the [reference](music-code-reference.md#limits).

Those are the interactive limits. For a bigger score, run `music.check`, a dry `music.preview` or `music.write` with `job: true` and `profile: "background"` (100× the Lua instructions, 20× the render work, 512 MiB of buffers) or `profile: "extended"` (up to 300 s through 192 kHz). Follow the job with `job.wait`. Use these profiles for scores without lanes or mix.

- Read `profile_renderable` and `profile_refusal` for a write under the chosen profile. The shorter fields `renderable` and `refusal` describe an interactive write. Retry `music.busy` after other large jobs finish.
- A written take keeps its Lua and profile. Use `job: true` to rewrite the item or revise it with `music.revise`. Checks and previews still need the explicit profile. To return to interactive limits, rewrite with `profile: "interactive"`.

## Common mistakes

- **Using `knob()` where a Lua number is required.** Passing a `knob()` into `adsr()`, `echo()`, `room()`, beat positions, durations, loop bounds, or `math.*` fails. Use `control()` for score-time numbers and `knob()` inside signal expressions.
- **Rebuilding noisy voices in a loop.** Build once before the loop and pass the handle to `play()` or `emit()`. Steppe can reuse repeated constructions at the graph limits. Each fresh `noise()` or `drift()` needs its own nodes.
- **Wrapping a named instrument handle at the call site.** Calling `play(bell * 0.5, ...)` creates an unnamed outer expression, dropping the `"Glass Bell"` label from the event. Adjust level with the `gain` argument of `play()`.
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

## Example files

The task guides refer to these complete scores and instruments.

- [The Stolen Eighth](../../docs/demos/stolen-eighth.lua): a whistle takes the last eighth of six bars and sings them back. 7/8 at 126 BPM, 56 beats.
- [The four-bar Glasshouse lead](../../docs/demos/glasshouse/mouth.lua): one playable instrument turning **Scoop**, **Vowel** and **Word** for fourteen syllables.
- [The Skater](../../docs/demos/house-on-the-water/skater.lua): a sliding loop over a recording that holds its pitch.
- [Water Piano](../../docs/demos/house-on-the-water/water-piano.instrument), a portable instrument, and its [original score](../../docs/demos/house-on-the-water/water-piano.lua).
- [Ovation](../../docs/demos/show-of-hands/ovation.instrument): three readings of one clap, playable without a recording.
- [Hush](../../docs/demos/nobody-moves/hush.instrument), a voice that answers per-key pressure, with [its source](../../docs/demos/nobody-moves/hush.lua) and [the seven pressure curves](../../docs/demos/nobody-moves/pressure.lua) of *Nobody Moves*.
- [Afterimage](../../docs/demos/afterimage/afterimage.lua) layers 336 strikes from captured buffers. Use 96 beats at 96 BPM and 44.1 or 48 kHz.
- [Threadwood](../../docs/demos/threadwood/threadwood.lua) uses five delay lines for a playable plucked string with sympathetic resonance. Use 32 beats at 72 BPM.
- [Rainbell](../../docs/demos/rainbell/rainbell.lua): a bell written as one `component`.
- Ripple Loom connects a [rack sequencer](../../docs/demos/ripple-loom/wheel.cpp) to a [reed with a Light inlet](../../docs/demos/ripple-loom/reed.lua). Its [answer](../../docs/demos/ripple-loom/answer.lua) needs the captured MIDI item as `part` and the muted Light recording as `input`. Use 16 beats at 108 BPM.
