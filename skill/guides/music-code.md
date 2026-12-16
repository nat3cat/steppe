# Music code

A music code program is a Lua 5.4 script (`lua/1`) that describes both a musical score and its synthesis graph. Evaluation runs offline in a fresh sandbox. A score can make stereo audio, editable MIDI, a drawing on a mixer lane or a report.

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
returned `item` ID to recover the exact source. Try the second pitch with
`music.preview` on that item and a new `source`. Pass the same arguments to
`music.write` to keep it as a second take. The original stays selectable.

### Hear it with the band

For a new phrase, add `"mix":true,"track":"tr_1"` to `music.preview`.
For another take, use `{"mix":true,"item":"it_1"}` and add your changes.
You hear the same span you would get by writing the result and rendering
that part of the arrangement. Track effects, sends, faders, solo and the
master are in play. MIDI needs an instrument on its channel. Leave out
`mix` and the destination track to listen to the score alone, with a
reference voice for MIDI. A single `event` always plays dry.

Use `job:true` for longer renders. Read the result from `job.get` and
use `path` to find the listening copy. For playback on the running device
use `play:true`, optionally with `loop:true`. Stop with `audition.stop`.
The project stays as it was.

## How a program runs

A script works with two kinds of values.

- **Score values** are ordinary Lua numbers, strings, and tables. Loops, conditionals, `control()`, and helper calls run once at compile time to decide timings, pitches, and counts.
- **Signals** are opaque graph nodes returned by oscillators, filters, envelopes, `knob()`, and built-in voice inputs (`t`, `pitch`, `velocity`). Arithmetic operators (`+`, `-`, `*`, `/`, `^`, unary `-`) combine signals with signals or finite Lua numbers.

Each distinct root signal passed to `play()` or `emit()` is lowered once into a voice graph and executed natively in 256-sample blocks. Binding a voice to a local variable and passing that same handle to every note reuses one compiled graph. Referencing a node twice inside one expression (such as `local n = noise()` then `n - n`, or sharing one `adsr` across filter cutoff and amplitude) evaluates that node once per note.

The sandbox exposes `assert`, `error`, `ipairs`, `select`, `type`, `tonumber`, and `math` (without `math.random` and `math.randomseed`). `pairs`, `print`, `tostring`, `table`, `string`, `io`, `os`, `package`, `load`, `dofile`, `debug`, `pcall`, `coroutine`, metatables, and `_G` are absent. Programs load as UTF-8 source text only.

## Units and timing

- **Beats** are item-relative quarter beats starting at `0`. Every event needs a positive duration with `beat + duration <= beats`. Audio needs at least one frame and MIDI needs one tick.
- **Seconds** apply to `t`, `attack()`, `decay()`, `adsr()`, `echo()`, `room()`, and the return value of `seconds()`. Convert musical durations to seconds with `seconds(dur_beats)` (or `seconds(dur_beats, start_beat)`) so delays and envelopes follow the project tempo map.
- **Frequency and pitch** use Hz for oscillators and filters (`sine(440)`), and either MIDI integers `0..127` or pitch strings (`"C4"`, `"Eb3"`, `"F#5"`, `"n60"`) for `play()`, `note()`, `midi()`, `hz()`, and `scale()`. `play()` and `hz()` also take fractional keys. For example, `69.25` is 25 cents sharp of concert A. Middle C is `"C4"` (`60`) and concert A is `"A4"` (`69`, `440` Hz).
- **Gain and pan** belong to `play()` and `emit()`. Default `gain` is `0.25` (range `0..4`) and default `pan` is `0` (range `-1..1`, left to right). Panning uses constant power (`left = gain * sqrt(1 - pan)`, `right = gain * sqrt(1 + pan)`). Output receives no automatic normalization, so keep summed peaks inside `-1..1`.
- **Envelope tails** behave differently for `adsr()` and `decay()`. An `adsr()` holds until note-off (`beat + duration`) and extends the event render window by its release time, clipped at the item end `beats`. A `decay()` starts at `t = 0` and ends at note-off, so include its ring time in the event duration. Every event gets a 2 ms linear end taper to prevent clicks while keeping sharp attacks.
- **MIDI and audio** stay in separate programs. Schedule at least one event to hear or write a score. A named instrument by itself is enough to check or export. Use `play` and `emit` for audio or `note` for MIDI. Keep `knob`, `instrument`, `master`, `echo`, and `room` in audio programs. MIDI notes quantize at 960 PPQ with 1-based channels `1..16` and velocities `1..127`.
- **Global stereo effects** (`echo()`, `room()`) process the stereo mix of the individual effect sends inside the item length, with `echo()` feeding `room()`. Both add their wet signal on top of the dry mix. Calling either function again replaces its previous settings.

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
local phrase = {
    { 0.00, notes[1], 2.00, 0.24, -0.35 },
    { 0.50, notes[3], 1.75, 0.20,  0.25 },
    { 1.25, notes[4], 1.50, 0.22, -0.15 },
    { 1.75, notes[5], 1.75, 0.18,  0.40 },
    { 2.50, notes[2], 1.50, 0.21,  0.00 },
}

for _, step in ipairs(phrase) do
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

## Reference

### Built-in values and controls

| Name | Kind | Meaning |
|---|---|---|
| `beats` | number | Item length in quarter beats |
| `sample_rate` | number | Project sample rate in Hz |
| `seed` | number | Nonnegative integer seed for `rand()` and `noise()` |
| `pi`, `tau` | number | Circle constants (`tau = 2 * pi`) |
| `t` | signal | Elapsed time since event start in seconds |
| `pitch` | signal | Event frequency in Hz (`440` for `emit()`) |
| `velocity` | signal | Articulation from 0 to 1, independent of mix gain. Defaults to 1 |
| `control(name, init, min, max)` | number | Declares a score-time control and returns its finite value |
| `knob(name, init, min, max)` | signal | Declares a signal-time control and returns a signal node |

Declare each control name once outside loops (`min < max` and `min <= init <= max`). `control()` and `knob()` share one 64-entry control table.

### Signal generators, envelopes, and filters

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
| `lowpass(sig, hz [, Q])` | signal, Hz, resonance | One pole by default. With Q, a resonant lowpass |
| `highpass(sig, hz [, Q])` | signal, Hz, resonance | One pole by default. With Q, a resonant highpass |
| `bandpass(sig, hz [, Q])` | signal, Hz, resonance | Resonant bandpass with Q defaulting to 1 |

Resonant filters accept signal-rate Q and clamp it to `0.1..80`. More Q makes a narrower peak. For a changing vowel try two bandpasses on a shared sawtooth and move their centre frequencies separately.

### Signal math

Signal operators `+`, `-`, `*`, `/`, `^`, and unary `-` work with signals and finite numbers. Unary functions `sin(x)`, `cos(x)`, `tanh(x)`, `exp(x)`, `abs(x)` and binary functions `min(a, b)`, `max(a, b)` operate sample-by-sample on signals or numbers (`sin` and `cos` take radians).

### Scheduling and effects

For `play`, `emit` and `note`, pass `nil` for any optional argument to keep its default. The last two arguments to `play` and `emit` default to 1. `velocity` supplies the voice with a value from 0 to 1. `send` sets how much of that strike reaches the shared effects, from dry at 0 to full at 1.

| Function | Arguments and defaults | Notes |
|---|---|---|
| `instrument(name, sig)` | `name` (1..64 UTF-8 bytes), signal | Names a voice once and returns `sig` |
| `play(sig, beat, pitch, dur [, gain, pan, velocity, send])` | `gain = 0.25` (`0..4`), `pan = 0` (`-1..1`) | Pitched stereo audio event |
| `emit(sig, beat, dur [, gain, pan, velocity, send])` | `gain = 0.25` (`0..4`), `pan = 0` (`-1..1`) | Unpitched audio event (`pitch = 440` Hz) |
| `note(beat, pitch, dur [, vel, ch])` | `vel = 96` (`1..127`), `ch = 1` (`1..16`) | MIDI note at 960 PPQ |
| `master(gain)` | `gain` `0..4`, default 1 | Linear gain for the whole performance, including sends |
| `echo(sec, fb, wet)` | `sec` `0.001..8`, `fb` `-0.99..0.99`, `wet` `0..1` | Stereo ping-pong delay (last call wins) |
| `room(sec, wet)` | `sec` `0.05..30`, `wet` `0..1` | Diffuse 8-line stereo reverb after `echo` (last call wins) |

### Pitch, harmony, time, and randomness

| Function | Arguments and defaults | Returns |
|---|---|---|
| `midi(pitch)` | pitch string or `0..127` | MIDI integer `0..127` |
| `hz(pitch)` | pitch string or `0..127` | Frequency in Hz |
| `chord(sym [, oct])` | chord symbol, `oct = 4` (`-1..9`) | 1-based table of MIDI integers (slash bass first at `oct - 1`) |
| `scale(root, name)` | pitch, scale name | 1-based table of one octave of MIDI integers |
| `chord_at(beat [, oct])` | beat `0..4096`, `oct = 4` (`-1..9`) | Project chord pitches at `beat`, or `nil` |
| `scale_at(beat [, oct])` | beat `0..4096`, `oct = 4` (`-1..9`) | Project key scale pitches at `beat`, or `nil` |
| `bar(n)` | 1-based bar `1..65536` | Item-relative beat of bar `n` (`bar(1) == 0`) |
| `seconds(dur [, start])` | beats `0..4096`, `start = 0` | Elapsed seconds across the tempo map |
| `beat_at(seconds [, start])` | `0..86400` seconds, `start = 0` beats | Beat reached after that interval. Across a tempo ramp, `beat_at(seconds(2, 3), 3)` is still 5. |
| `bpm([beat])` | beat `0..4096`, default `0` | Project BPM at `beat` |
| `rand([a [, b]])` | 0, 1, or 2 numbers (`min <= max`) | Uniform float in `[0, 1)`, `[0, a]`, or `[a, b]` |

Accepted chord qualities are major (empty or `maj`), `m` (`min`), `dim`, `aug` (`+`), `sus2`, `sus4` (`sus`), `6`, `m6`, `7`, `maj7` (`M7`), `m7` (`min7`), `mMaj7`, `dim7`, `m7b5` (`ø`), `7sus4`, `add9`, `9`, `maj9`, `m9`, `7b9`, `7#9`, `11`, `13`, and `5`, with optional `/Bass` such as `"C/E"`.

Accepted scale names are `major`, `minor`, `harmonic_minor`, `melodic_minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `locrian`, `major_pentatonic`, `minor_pentatonic`, `blues`, and `chromatic`.

## Limits

| Resource | Limit |
|---|---|
| Source text | 1 to 65,536 UTF-8 bytes without NUL |
| Lua memory | 8 MiB total, 4 KiB per string allocation including Lua overhead |
| Lua VM instructions | 2,000,000 |
| Signal nodes created | 32,768 |
| Nodes per voice | 1,024 |
| Nodes across distinct voices | 131,072 |
| Named instruments | 32 |
| Nodes in one playable instrument | 192 after sharing repeated expressions |
| Controls (`control` + `knob`) | 64 |
| Control or instrument name | 1 to 64 UTF-8 bytes without NUL |
| Events per item | 16,384 |
| Total node-samples rendered | 800,000,000 |
| Item length | `(0, 4096]` beats. Rendering audio or auditioning MIDI also requires `1..12,000,000` frames |
| Sample rate | `8,000..384,000` Hz |
| Voice sample magnitude | Finite and `<= 1e6` before gain and pan |

## Write from a recording

The editor calls this **Material**. For MCP pass `input:"it_1"` to
`music.check`, `music.preview`, `music.write` or `music.instrument`.
Try the scores **Turning tape** and **Follow the hits** from `music.examples`.

- `input_seconds`, `input_frames`, `input_channels` and `input_rate`
  describe one mono or stereo recording, up to 12 million frames. All
  four are zero with no input.
- `sample(t)` plays from the start. `sample(t * pitch / hz("C4"))` plays
  at the original speed on C4 and twice as fast on C5. For backwards
  playback use `sample((input_frames-1)/input_rate - t)`. The optional
  second argument picks the mean (0), left (1) or right (2). Outside
  the recording you hear silence.
- `local rms, peak = level(0.4, 0.1)` measures the 100 ms starting at
  400 ms. The default window is 20 ms. For example, set the brightness
  of a new voice from the RMS of the previous phrase.
- `local list = hits(0.5)` finds attacks. Sensitivity runs from 0 to 1.
  Call once and iterate with `ipairs`. Each entry has `seconds` from the
  beginning of the recording, `beat` at that time on the new score's tempo
  map and `strength` relative to the loudest detected attack.
  To thin out a flurry of hits, try `hits(0.5, 0.12)`. This drops any
  attack less than 120 ms after the previous one you kept.

To follow a performance, place the new score at the original item's beat.
Material reads the selected interval at the recording's original speed.
It skips leading silence outside the file and reads up to one turn of
a loop. A selection that crosses the loop boundary wraps through frame
zero. Consolidate first to hear the selected item's timing edits.

Omit `input` on an existing generator to keep its original interval, even
after the source item changes. Rebind explicitly with an item ID or use
`input:"none"` to clear it. `input:"saved:tk_1"` copies an existing
take's saved input while that take is available. `input:"saved:ai_1"` does
this for an automation item. No paths appear in Lua.

### What did the score hear?

Choose **Afterimage** and move **Listen**. You can turn one moment of a
recording into the tone of a playable instrument. Open **Report** to see
the frequencies it picked. The voice stores their ratios, so the live
instrument can travel without a sample.

Try `report("Chord", pitches(0.05))` on its own in the editor, or send it
to `music.check` as `source` along with an `input` item. The result appears
in `report.Chord`. This works before you write a single note. Once the
program has a phrase, the Report button sits above the notes.

- `pitches(0.05, 0.25, 4)` suggests up to four notes in the quarter second
  starting 50 ms into the recording. Moving past the first hammer noise
  often helps. `note(0, n.key, 1)` calls back one of these notes in MIDI.
- `partials(0.05, 0.25, 8)` gives up to eight strong frequencies, including
  overtones. Use `sine(p.hz) * p.amplitude` to rebuild one component.
- Both return a strongest-first list, possibly empty. Each entry has
  `hz`, fractional `midi`, nearest integer `key`, signed `cents` away
  from that key, linear `amplitude` and `strength` relative to the first
  entry. A partial can be above the piano roll's range. Use `hz` in
  that case. Ranking uses the level at the fundamental. Overlapping notes,
  wide vibrato, drum transients and octaves can fool pitch estimates.
  Try several windows and keep notes you hear twice.
- Default duration is 0.25 s, up to 1 s or 131,072 frames. The default
  counts are six notes and twelve partials, with limits of 16 and 64.
  Across a score you can inspect 512 windows and 8 million samples
  counting both channels.
- `report("Attacks", hits(.5, .12))` shows the detected rhythm.
  `report("Dynamics", level(.2))` gives the RMS and peak in one list.
  Give each reading a different name. You can report up to 32 names
  and 4096 numbers, booleans, short strings and tables together. Use a
  list without gaps, or a table with named fields, up to four levels deep.
  A knob or an oscillator produces a signal, so use a score value for
  measurements. The raw JSON view keeps full number precision.

## Draw a gesture

In the editor, right-click a volume, pan or width lane and choose **Draw
with music code…**. **Breathe** makes a single dip. **Pendulum** moves
from side to side. **Make room** follows the level of a recording chosen
in **Material**. Click a point in the preview to see its source line.

Give a sustained chord space to breathe. Choose its channel's volume
envelope from `env.list`. To make a lane at the current fader level,
send `env.add` the track, `param:"volume"` and a point at beat zero with
the fader value in dB. Here is a complete example for an existing lane.

~~~lua
local depth = control("Depth", 4, 0, 12)
local turn = beats * 0.3
curve(0, base(0), "slow")
curve(turn, math.max(target_min, base(turn) - depth), "bezier", 0.45)
curve(beats, base(beats))
~~~

1. Run `music.check` with `env`, `position`, `length` and that `source`.
   Read `points` and any `blocked` reason. Try `at:1` for the first
   beat after the start. Inspect `at.base` and `at.scaled` to compare
   the original envelope and your drawing.
2. Run `music.preview` with the same target, source and length. Omit `at`.
   Lane previews always play the mix. To dip under a recording instead,
   choose **Make room** from `music.examples` → `gestures`, give its
   item as `input` and align the drawing with that item's start.
3. Give those arguments to `music.automate` to keep the drawing as an
   automation item. If the original curve varies, inspect it first.
   Pass `cover:true` only when you intend to mask it. Deleting the
   automation item brings back the original curve.
4. Use `automation_item` with the returned ID in place of `env`, position
   and length to check, audition or revise the gesture. Give `music.automate`
   the `recipe_hash` from `music.get` as `expect_hash` to protect another
   author's changes since you read the drawing. After you edit the
   points by hand, `music.get` reports `modified:true`. You can borrow
   the code for another gesture or use `music.detach` to keep just the
   points. Pooled items must be unpooled before regeneration.

Use `curve(beat, value [, shape [, tension]])` in increasing beat order,
including the endpoint if you want. The shape leads to the next point.
Choose `linear`, `square` (hold), `slow`, `fast_start`, `fast_end` or
`bezier` with tension from −1 to +1. A drawing can have 1024 points.
`base(beat)` reads the underlying envelope without other automation items.
The chosen lane supplies `target_min`, `target_max` and `target_unit`.
Volume is in dB. Pan, width and left and right pan positions use percent.
A drawing has its own score, separate from any notes.

## From a sound to an instrument

Write the bell above, then try `music.instrument` with the returned `item`
and `target:"source"`. The result includes a complete DSP script, plus
parameter keys for the knobs the voice uses. If you named several voices,
choose one with `instrument:"Glass Bell"`. Use `target:"library"` to
install a copy in the script library. Use `target:"track", copy_notes:true`
to create a Script Player track with a piano-roll part. The track needs
Script Player on the plug-in search path. The new track and its notes are
independent. Keep the generated script with the project when sharing it.

A sampler reports `requires_material:true`. The library and track targets
save its excerpt as a WAV beside the script. A new track gets the absolute
path in `properties.material`. When adding an instance manually, select
that WAV in the Material field. Keep both the script and the WAV when
moving the live instrument to another machine and relink the recording.

Only the chosen voice goes to the keyboard. The room and echo belong to the
score. A piano-roll note carries one velocity. If both gain and articulation
vary, the copy preserves the accents and uses one articulation. Check
`warnings` for details about dynamics, tuning, pan or voice stealing. Add
track effects and automate the returned parameter keys just like any other
instrument.

## Keep the instrument and change the music

Here is an instrument you can lend to another score. The break between the
sound and its example is a single line containing only `-- @example`.

```lua
local function thumbPiano(bright)
    local bar = sine(pitch) + .38 * sine(pitch * 2.013) * decay(.18)
    local strike = bandpass(noise(), 2400, 2) * decay(.012)
    return (bar + bright * strike) * attack(.001) * decay(.32)
end

-- @example
local thumb = instrument("Tine", thumbPiano(knob("Nail", .6, 0, 1)))
for i, key in ipairs({"E4", "C5", "G4", "A4"}) do
    play(thumb, (i-1) * .61, key, 1.8, .28)
end
```

- Save the program with `music.library.save`. Give it a `name` such as
  `"Tine"` and the `source` above. You can also save an `item` or an
  `automation_item` that carries a program.
  Add an `about` line to remind yourself how to play it. Save accepts an
  unfinished draft. The library holds source and settings. Script Player
  instruments installed by `music.instrument` live separately.
- In MCP, `query` for `music.library.list` with optional `search`. Read
  `entries` and follow `next` with `after`. Query `music.library.get`
  with `{"name":"Tine","part":"functions"}` for just the definition. Copy it
  into a score and try `play(thumbPiano(.9), 0, "A3", 2)`. Keep knob names,
  effect settings and demo notes below the marker so combining functions
  doesn't create duplicates. Check for colliding local names after pasting.
- Preview the full example through `exec` with `music.preview` and
  `{"library":"Tine","controls":{"Nail":0.8}}`. Supply `input` if a program
  needs a recording. Use the same settings and pass the entry's `hash` as
  `library_hash` to `music.write` with `new_track:true`. Each take keeps a
  copy, so future revisions cannot change what it plays.
- To revise the file itself, get the complete source first, then send
  `expect_hash` with `music.library.save`. If it has changed, compare the
  new source with your draft or save under another name. Project undo
  leaves files in the library alone.

## Find a note or an expensive voice

- Pass `outline:true` to `music.check` for the first 1024 events in score
  order. Use `at:2.75` to ask what is sounding 2¾ beats into the item.
  Pass an event's one-based `event` to `music.preview` to hear it alone
  with its own random stream. The `line` tells you where it was scheduled.
- The check returns `node_samples`, `render_budget` and `voice_costs`.
  If the performance is too expensive, shorten the busiest voice or move
  one layer to its own item. Halving a long tail can save more than removing
  several oscillators from a short attack. `instrument_nodes` shows whether
  a named voice fits the live limit.
- When changing the code, pass `controls` as a map of names to values.
  Add `recall:true` to apply only values still in range for a declared
  control. Otherwise an unknown name or invalid value is an error.
- A write with `item` regenerates the complete original score, including
  its hidden start after a trim. To change the period, make a new item.
  `modified:true` from `music.get` means the take's material differs from
  the generated version. Keep that take for the hand edits.

## Common mistakes

- **Using `knob()` where a Lua number is required.** Passing a `knob()` into `adsr()`, `echo()`, `room()`, beat positions, durations, loop bounds, or `math.*` fails. Use `control()` for score-time numbers and `knob()` inside signal expressions.
- **Rebuilding a voice inside a loop.** Constructing `sine(pitch) * decay(0.2)` on every iteration creates fresh signal nodes and distinct voices, hitting the 32,768-node or 131,072-expanded-node budget. Build each voice once before the loop and pass the handle to `play()` or `emit()`.
- **Wrapping a named instrument handle at the call site.** Calling `play(bell * 0.5, ...)` creates an unnamed outer expression, dropping the `"Glass Bell"` label from the event. Adjust level with the `gain` argument of `play()`.
- **Calling `sin(440)` when you want an oscillator.** `sin(x)` is the sample-wise trigonometric function of radians, so `sin(440)` outputs a constant DC value. Use `sine(440)` for a 440 Hz oscillator, or `sin(tau * 440 * t)` for explicit phase math.
- **Dividing by `t` at note start.** `t` is `0` on the first sample of every event, so `1 / t` produces a non-finite sample and aborts the render. Add a small positive offset such as `1 / (t + 0.001)`.
- **Forgetting `nil` from `chord_at()` and `scale_at()`.** Both return `nil` when the project has no harmony or key marker at or before that beat. Provide a fallback such as `chord_at(0) or chord("Dm9")`.
- **Mixing `note()` with `play()` or `emit()`.** One program outputs either MIDI or audio. Keep them in separate scripts.
- **Passing floats to MIDI `velocity` or `channel`.** `note()` requires integer values (`1..127` and `1..16`). Wrap computed velocities with `math.floor()`.
- **Scheduling past `beats` or too short to quantize.** `beat + duration` must stay `<= beats`, and very short durations can round to zero frames or zero ticks at 960 PPQ.
- **Calling unavailable Lua libraries.** `pairs()`, `print()`, `table.insert()`, `string.format()`, and `math.random()` are absent in the sandbox. Use `ipairs()`, numeric `for` loops, `t[#t + 1] = v`, and `rand()`.
- **Expecting velocity to scale audio automatically.** Use `velocity` in a voice expression to control a partial or filter. Use `gain` to change the final level.
- **Giving `decay()` too short a duration.** `decay()` cuts off at `beat + duration` (only `adsr()` extends the render window for its release). Size `duration` to cover the decay tail within `beats`.
