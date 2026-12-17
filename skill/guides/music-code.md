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
returned `item` ID to recover the exact source.

### Give a note a room

Find a reverb with `plugin_list {"feature":"reverb"}`. In the DAW,
try this with Ghyll installed. Send the first line to `query`. It
checks the setting without touching the song. The filter finds
both the physical width of the room and the stereo width of the output.
Check units before turning a knob.

```jsonl
{"command":"plugin.describe","args":{"plugin":"Ghyll","filter":"width","patch":{"params":{"room_width":7}}}}
{"command":"fx.add","args":{"track":"tr_1","plugin":"Ghyll","patch":{"params":{"room_width":7}}}}
```

For the second line use `exec` with your own track ID. A partial
patch is enough. After adding, inspect the running instance with
`fx_describe {"fx":"fx_1","full":true}`. Use `describe {"group":"route"}`
for sends. The main master is track `tr_0`.

### Find the scores in a song

Send `query {"command":"music.list","args":{}}` to see the active scores
and automation drawings in beat order. Pass `next` as `first` for another
page. Filter by `track`, by `kind` (audio, midi or automation) or by
`part` (the id of a MIDI item).

In Glasshouse, ask for the Tines track. Nine scores have the same
`functions_hash`, so the instrument code ahead of `-- @example` agrees
even though their phrases differ. Look at `adjusted` before deciding
which settings to change. After moving a kick on the Foot item, use
that item's id as `part` to find the drum and two volume curves. Each
keeps the old performance until refreshed. Look for `part.status` equal
to `changed` and guard a fresh reading with `part.current_hash`.

### Make one change across a song

In Glasshouse, turn **Tone** down on **Tines · 29** and write a take.
Now try a brighter piano everywhere else. Read the nine Tines rows
with `music.list`. Take the id and recipe hash of each section you want
to hear, including the dark bridge. Build the request like this in
your MCP client.

```python
scores = [{"item": r["item"], "expect_hash": r["recipe_hash"]} for r in tines]
change = dict(scores=scores,
              patch=[{"old": 'knob("Tone", .64,', "new": 'knob("Tone", 1.25,'}])
```

Send `change` as the arguments of `music.revise`. By default this only
checks. Compare `before.Tone` and `after.Tone` for each row. The
bridge keeps the value you chose, even if one patch brings the default
to that value and another moves it away. Set the control explicitly to
its current default to let it follow the code again.
To give every selected section the
same setting, send `controls:{"Tone":1.25}` in place of the patch.
When `ready` is true and the changes look right, repeat with
`dry_run:false, job:true`. Follow the returned job with `job.wait`.
One Undo restores all the old takes.

After moving a footstep, get the answers with `music.list` again.
To update the drum and both dips in the same step, send
`refresh_part:true` with the following `scores`. A changed source
makes a stale request fail, so check the new timing before retrying.

```python
scores = []
for r in answers:
    key = "automation_item" if r["kind"] == "automation" else "item"
    ref = {key: r[key], "expect_hash": r["recipe_hash"],
           "expect_part_hash": r["part"]["current_hash"]}
    if r["kind"] == "midi":
        ref["expect_midi_hash"] = r["midi_hash"]
    scores.append(ref)
```

For a new vocal take, list its answers with `music.list {input:"it_7"}`.
Choose the scores whose `input.status` is `changed`. Use the same loop
with `"expect_input_hash": r["input"]["current_hash"]` in place of the
part guard, and give `music.revise` `refresh_input:true`. The hash
covers the actual interval. Using `input.hash` would miss a trim.
On a single score, choose `input:"it_7"` again to sample today's take,
or omit `input` to keep the old recording. A check gives you
`input.range_hash` to guard that choice with `expect_input_hash`.
After a write, check `pending_answers`. If the echo itself has readers
still using an earlier take, find them with `music.list` on the echo's
item ID. Leave them alone unless you want a second update.

Choose up to 32 scores. MIDI always keeps the player's edits. The
whole change stops if a note conflicts, a drawing has been edited
by hand or a patch would lose a control setting. Read the affected
row's `error` and work on that section separately.

### Change just one thing

Try the first drop a fourth higher. Substitute your own item ID.

```jsonl
{"command":"music.preview","args":{"item":"it_1","patch":[{"old":"'Bb4'","new":"'Eb5'"}]}}
```

Send the same arguments to `music.write` to keep the result as a second
take. Add `expect_hash` with the `recipe_hash` from the preview to make
sure you are revising the version you just heard. The first take stays
selectable. A patch keeps the musician's adjusted controls where they
still fit. A value left at its default follows a change in the code.
If the player turned a knob, editing its default leaves that setting
in place. Check `controls_dropped` before you write. It lists saved
values the new code cannot use, for instance after a rename or a
narrower range. Pass `controls` to choose a replacement.

- Use up to 32 replacements. Each `old` must match once. For a repeated
  passage, give `line` and optionally `column` (a byte position, from 1).
  Use the original locations for every entry. You can swap two pitches
  in one call. Empty `new` deletes the matched text.
- Use the same `patch` on `music.check` with `include_source:true` to see
  the full revised program. For library programs use `library_hash`.
  Writing a take keeps the library file untouched.
- After `music.trace`, look up a stage's line in `lines`. Copy the
  expression from there into `old`. If a long line was omitted, read it
  with `music.get`. Try the edit on just that event before playing the mix.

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
- **Signals** are opaque graph nodes returned by oscillators, filters, envelopes, `knob()`, `by_key()`, stereo helpers, and built-in voice inputs (`t`, `pitch`, `velocity`, `offset`, `pressure`). Arithmetic operators (`+`, `-`, `*`, `/`, `^`, unary `-`) combine signals with signals or finite Lua numbers.

Each distinct root signal passed to `play()` or `emit()` is lowered once into a voice graph and executed natively in 256-sample blocks. Binding a voice to a local variable and passing that same handle to every note reuses one compiled graph. Referencing a node twice inside one expression (such as `local n = noise()` then `n - n`, or sharing one `adsr` across filter cutoff and amplitude) evaluates that node once per note.

The sandbox exposes `assert`, `error`, `ipairs`, `select`, `type`, `tonumber`, and `math` (without `math.random` and `math.randomseed`). `pairs`, `print`, `tostring`, `table`, `string`, `io`, `os`, `package`, `load`, `dofile`, `debug`, `pcall`, `coroutine`, metatables, and `_G` are absent. Programs load as UTF-8 source text only.

## Units and timing

- **Beats** are item-relative quarter beats starting at `0`. Every event needs a positive duration with `beat + duration <= beats`. Audio needs at least one frame and MIDI needs one tick.
- **Seconds** apply to `t`, `offset`, `attack()`, `decay()`, `adsr()`, `oneshot()`, `echo()`, `room()`, and the return value of `seconds()`. Convert musical durations to seconds with `seconds(dur_beats)` (or `seconds(dur_beats, start_beat)`) so delays and envelopes follow the project tempo map.
- **Frequency and pitch** use Hz for oscillators and filters (`sine(440)`), and either MIDI integers `0..127` or pitch strings (`"C4"`, `"Eb3"`, `"F#5"`, `"n60"`) for `play()`, `note()`, `midi()`, `hz()`, and `scale()`. `play()` and `hz()` also take fractional keys. For example, `69.25` is 25 cents sharp of concert A. Middle C is `"C4"` (`60`) and concert A is `"A4"` (`69`, `440` Hz).
- **Gain and pan** apply on `play()` and `emit()`, and signal `pan()` balances a voice inside its graph. Default `gain` is `0.25` (range `0..4`) and default `pan` is `0` (range `-1..1`, left to right). Both event and signal panning use constant power (`left = gain * sqrt(1 - pan)`, `right = gain * sqrt(1 + pan)`). Output receives no automatic normalization, so keep summed peaks inside `-1..1`.
- **Envelope tails** behave differently for `adsr()`, `oneshot()`, and `decay()`. An `adsr()` holds until note-off (`beat + duration`) and extends the event render window by its release time, clipped at the item end `beats`. A `oneshot()` holds from `t = 0` for its fixed or per-key duration, fades out over its final 2 ms, and extends short hits to at least that length, clipped at `beats`. A `decay()` starts at `t = 0` and ends at note-off unless extended by `adsr()` or `oneshot()`, so include its ring time in the event duration when used alone. Every event gets a 2 ms linear end taper to prevent clicks while keeping sharp attacks.
- **MIDI and audio** stay in separate programs. Schedule at least one event to hear or write a score. A named instrument by itself is enough to check, export, or strike with `music.preview` and `key`. Use `play` and `emit` for audio or `note` for MIDI. Keep `knob`, `instrument`, `master`, `echo`, and `room` in audio programs. MIDI notes quantize at 960 PPQ with 1-based channels `1..16` and velocities `1..127`.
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

### A bar you can play two ways

Open **Little round** in the editor. One written line gives both hands
their notes. Change **Answer after** and listen to where the hands agree.
Or write your own bar with the [piano roll's notation](notation.md).

```lua
local line = phrase("1: f D4:q A4:e C5:e mf B4:q r:*")
local reed = instrument("Reed",
    lowpass(saw(pitch), pitch * (2 + velocity * 3), 1)
    * adsr(.021, .07, .64, .1))

play(reed, line, {pan=-.3})
play(reed, line, {at=.75, transpose=-12, pan=.3, gain=.17})
```

For editable MIDI, take the same line and change a note before giving it
to `note`. Here the high C arrives a little late but still ends on time.
Each entry is ordinary Lua data. Try `report("Line", line)` to see it.

```lua
local line = phrase("1: f D4:q A4:e C5:e mf B4:q r:*")
line[3].beat = line[3].beat + .08
line[3].duration = line[3].duration - .08
note(line)
note(line[1], {at=3, transpose=-12, channel=2})
```

`phrase(text [, first_bar])` starts notation bar 1 at the item's first
bar or the specified bar. It reads the project's meter there. A pickup
leads into that bar, so give it room with `phrase(text, 2)`. The
project sets tempo. Use `[[ … ]]` for several lines and `[=[ … ]=]`
if the contents themselves include two closing brackets.

- A note has `beat` and `duration` in quarter beats, `key` in MIDI
  semitones, `velocity` from 1 to 127, `channel` from 1 to 16, the
  notation `voice` name and a Lua source `line`. A hand-built note
  needs the first three. The default velocity is 96 and the channel is 1.
  `bar` (starting at 1) and `beat_in_bar` (starting at 0, in quarters)
  remember where the note was written even after you change `beat`.
- Pass one entry or the whole list. `at` adds a beat offset and
  `transpose` adds semitones. For MIDI, keep the resulting keys whole.
  Override `channel` for a whole part, or set it on individual notes.
- To give each player a part, use `play(bass, line, {voice="low"})`
  or `note(line, {voice="low", channel=3})`. The name must match a voice
  with notes in the notation.
- Give `step` to play the selected notes evenly in list order, starting
  at `at` (default 0). A note lasts one step unless you specify `duration`.
  Both are in quarter beats. `duration` works on its own too.
- Audio accepts `gain`, `pan`, `send`, `offset`, `word` and `turn`. The level and the
  voice's `velocity` both follow the written velocity divided by 127,
  just like a keyboard. To change all notes at once, pass `velocity`
  in the settings (0 to 1 for audio, 1 to 127 for MIDI). Use positional `play` when you want independent
  gain and articulation.
- A tie produces one long note. Duplicate notes merge as in the piano
  roll. A literal bar copy points to the original line. For generated
  strings and repeated literals, the editor uses the `phrase` call.
- You can write chords, rests, dynamics, tuplets, named voices and drum
  grids. Save controller lanes, raw events and release velocities for
  the MIDI editor. Split a long part into sections before it reaches
  the 4 KiB Lua string limit.

In [The Stolen Eighth](../../docs/demos/stolen-eighth.lua), the little
whistle takes the last eighth note from each of six bars, then sings them
back as a tune. Set the project to 7/8 at 126 BPM from bar 1, paste the
code into a **56 beat** draft and press **Preview**. Change the last
note of bar 4 and hear what happens to the reply.

### Give two lines the same lilt

Keep the feel at a position in the written bar. Here the middle triplet
arrives a little late and light. In the answer it's missing, so the
last A still gets its own touch. Change `r:e3` to `Bb4:e3` to hear it.

```lua
local tune = phrase([[
1: D4:e3 F4:e3 A4:e3 r:*
2: C5:e3 r:e3  A4:e3 r:*
]])
local feel = {
    [0]   = {late=0,    touch=96},
    [1/3] = {late=.04,  touch=52},
    [2/3] = {late=0,    touch=82}
}
for _, n in ipairs(tune) do
    local f = assert(feel[n.beat_in_bar], "Give this beat a touch")
    n.beat = (n.bar-1)*beats/2 + n.beat_in_bar + f.late
    n.duration = .28 - f.late
    n.velocity = f.touch
end
local bell = (sine(pitch) + .27*sine(pitch*2.71)*decay(.05))*decay(.3)
play(bell, tune, {gain=.26})
```

Try four beats for a quick answer, eight to give each line a full bar.
`beat_in_bar` stays put when you move `n.beat`. Keys such as `[1/3]` work
in later bars too, including on notes from a MIDI `part()`. Give new
positions a row or choose a fallback like `or {late=0, touch=72}` if
you want to play freely around the written pattern.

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
| `offset` | signal | Per-hit time offset in seconds from `play()` or `emit()` options. Defaults to 0 |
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
| `harmonics(hz, weights)` | Hz, list of 1–64 numbers or sine and cosine pairs | One oscillator playing a [harmonic series](#hold-a-few-milliseconds-on-the-keyboard) |
| `formant(hz, centre, width)` | Hz for all three | One moving band of phase-locked sine harmonics |
| `resonate(x, hz, ring [, strike])` | drive, Hz, seconds, starting level | One vibrating mode. A key can strike it and a recording can keep it ringing |
| `component [[...]]` then `name(a, ...)` | 1–4 signals or numbers | Your own per-sample processor in a small C++ subset. See [Write a small processor](#write-a-small-processor) |
| `b:play(position)` | seconds | A computed [buffer](music-buffers.md), offline only |

Resonant filters accept signal-rate Q and clamp it to `0.1..80`. More Q makes a narrower peak. For a changing vowel try two bandpasses on a shared sawtooth and move their centre frequencies separately.

Stereo pairs evaluate left and right independently while sharing mono inputs, so computing shared envelopes or read positions in mono avoids duplicating nodes. Split a stereo pair with `local left, right = channels(sig)` before feeding one side into `stereo()`, and pass a mono position signal to `pan()`. Signal `pan()` lives inside the voice graph, can follow `by_key()`, a `knob()`, or modulation, and travels into a live Script Player instrument. Event `pan` on `play()` or `emit()` places one scheduled hit and stays in the audio score. When both are used, their left and right gains multiply.

### Signal math

Signal operators `+`, `-`, `*`, `/`, `^`, and unary `-` work with signals and finite numbers. Unary functions `sin(x)`, `cos(x)`, `tanh(x)`, `exp(x)`, `abs(x)` and binary functions `min(a, b)`, `max(a, b)` operate sample-by-sample on signals or numbers (`sin` and `cos` take radians).

### Scheduling and effects

After `dur`, `play`, `emit`, and `note` accept either positional optional arguments (passing `nil` to keep a default) or one named options table. Mixing positional values and a table in one call, or misspelling an option name, raises an error. For `play` and `emit`, the table keys are `gain` (`0..4`, default `0.25`), `pan` (`-1..1`, default `0`), `velocity` (`0..1`, default `1`), `send` (`0..1`, default `1`), `offset` (`0..86400` s, default `0`), `word` (an instrument's name for a gesture) and `turn` (a table of knob amounts). `send` sets how much of that strike reaches the shared effects, from dry at 0 to full at 1. `offset` is set through the table and supplies the voice's `offset` signal, so a nonzero `offset` requires a voice that reads `offset`. For `note`, the table keys are `velocity` (`1..127`, default `96`) and `channel` (`1..16`, default `1`).

| Function | Arguments and defaults | Notes |
|---|---|---|
| `instrument(name, sig [, settings])` | `name` (1..64 UTF-8 bytes), signal, optional keyboard settings | Names a voice once and returns `sig` |
| `play(sig, beat, pitch, dur [, ... or opts])` | `gain = 0.25`, `pan = 0`, `velocity = 1`, `send = 1`, `offset = 0` | Pitched stereo audio event |
| `emit(sig, beat, dur [, ... or opts])` | `gain = 0.25`, `pan = 0`, `velocity = 1`, `send = 1`, `offset = 0` | Unpitched audio event (`pitch = 440` Hz) |
| `note(beat, pitch, dur [, vel, ch or opts])` | `velocity = 96` (`1..127`), `channel = 1` (`1..16`) | MIDI note at 960 PPQ |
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
| `song_bar(beat)` | Item-relative beat | Project bar from 1 and quarter beats since its start from 0 |
| `bar(n)` | 1-based bar `1..65536` | Item-relative beat of bar `n` (`bar(1) == 0`) |
| `seconds(dur [, start])` | beats `0..4096`, `start = 0` | Elapsed seconds across the tempo map |
| `beat_at(seconds [, start])` | `0..86400` seconds, `start = 0` beats | Beat reached after that interval. Across a tempo ramp, `beat_at(seconds(2, 3), 3)` is still 5. |
| `bpm([beat])` | beat `0..4096`, default `0` | Project BPM at `beat` |
| `rand([a [, b]])` | 0, 1, or 2 numbers (`min <= max`) | Uniform float in `[0, 1)`, `[0, a]`, or `[a, b]` |

Accepted chord qualities are major (empty or `maj`), `m` (`min`), `dim`, `aug` (`+`), `sus2`, `sus4` (`sus`), `6`, `m6`, `7`, `maj7` (`M7`), `m7` (`min7`), `mMaj7`, `dim7`, `m7b5` (`ø`), `7sus4`, `add9`, `9`, `maj9`, `m9`, `7b9`, `7#9`, `11`, `m11`, `13`, and `5`, with optional `/Bass` such as `"C/E"`.

Accepted scale names are `major`, `minor`, `harmonic_minor`, `melodic_minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `locrian`, `major_pentatonic`, `minor_pentatonic`, `blues`, and `chromatic`.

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

## Make a vowel

A voiced syllable has a pitch and several strong regions in the spectrum
called formants. Keep the pitch still and move the regions to change the
vowel. Tap this voice for a short "oo". Hold a louder note and listen for
the second band climbing over the first.

```lua
local open = velocity * min(1, t/0.32)
local f = pitch * (1 - 0.04*decay(0.035))
local low = formant(f, 450 + 280*open, 220)
local high = formant(f, 950 + 1150*open, 240)
local vowel = instrument("Syllable",
    (0.3*sine(f) + low + 0.25*high) * adsr(0.02, 0, 1, 0.09),
    {gain=0.14})
play(vowel, 0, "E4", 0.25, {gain=0.07, velocity=0.5})
play(vowel, 1, "E4", 1.8, {gain=0.14, velocity=1})
```

- The oscillator adds harmonics at `f`, `2*f`, `3*f` and so on. At a
  distance of one width from the centre a harmonic has about 37% of its
  full level. Identical pitch signals keep the harmonics in phase.
- A narrow band can go silent between two harmonics. A broad band
  on a low note can get loud. Start with low gain. Check a low, middle
  and high key with `music.preview` before installing.
- A band costs 16 nodes per channel in the render and keyboard budgets.
  For a recording or breath noise choose `bandpass`. To hear an actual
  string ringing in response to the recording choose `resonate`.
- **Mouth** in `music.examples` adds a third band, breath and an
  opening slide. Its first four notes come from *Glasshouse*.

### Give each note its own slide

A `turn` adds to a knob for one strike. In the next example the low
note bends up from three semitones below. While it rings, the high
note starts one semitone sharp. Move **Scoop** to change both gestures
together. A test key still starts at the knob setting.

```lua
local scoop = knob("Scoop", -1, -5, 5)
local f = pitch * 2^(scoop * decay(.09) / 12)
local reed = instrument("Reed",
    (sine(f) + .3*formant(f, 1200, 340)) * adsr(.01, .3, .55, .2))
play(reed, 0, "D4", 2, {turn={Scoop=-2}})
play(reed, 1, "A4", 2, {turn={Scoop=2}})
```

- Use `play` or `emit`. Turn up to eight knobs the voice actually
  uses. Give each exact name and a signed amount in that knob's units.
  A list call applies the same turns to every note. To shape notes
  individually, loop with `ipairs` and pass one entry at a time to `play`.
- The sum stops at the knob limits. `music.check` counts affected
  strikes in `turns.events` and those at a limit in `turns.clamped`.
  With `outline:true`, inspect `turn.Scoop` for the base, amount and
  resulting value. The knob in `music.trace` shows the same calculation.
- These gestures belong to the performance. A portable instrument
  carries the knob settings and any word definitions. With `target:"track", copy_notes:true`
  the piano roll keeps the turns on the individual notes. Move the
  instrument knob to change the whole phrase while the differences
  between notes stay audible. A MIDI file or a captured `part()` leaves
  out the turns. Share a render to let somebody hear the result.

To change the slide of just the second piano-roll note, call
`midi.notes {item, knobs:true}`. Find **Scoop** in `knobs` and copy its
`knob` object into the edit. For the reed above, this moves the slide
one semitone up from wherever it was.

```json
{"command":"midi.edit","args":{"item":"it_1","ops":[
  {"op":"turn","notes":[1],"knob":{"key":"scoop","name":"Scoop","min":-5,"max":5},"delta":1}
]}}
```

Use `amount` to set the offset directly, or `clear:true` to return
to the player's setting. Read the notes again after an edit. Identical
unisons can merge, changing their indices. The turn stays with the note
even if you move it to a track that cannot play it.

[The four-bar Glasshouse lead](../../docs/demos/glasshouse/mouth.lua)
turns **Scoop**, **Vowel** and **Word** together, keeping a single
playable instrument for all fourteen syllables.

### Give the instrument its own words

Try **Pane** in `music.examples`. In the editor choose **Examples → Pane**
and use the arrows beside **Word** to hear four shapes on the same key.

A note on this little pipe can be round, bright or breathy. Try changing
the first `oh` to `ah`. Then replace the rest in the middle with
`B4:e(oh)`. The chord still breathes in the same place.

```lua
local open = knob("Open", .2, 0, 1)
local air = knob("Air", .02, 0, .4)
local tone = sine(pitch) + open * sine(pitch*3) + air * noise()
local pipe = instrument("Pipe", tone * adsr(.012,.1,.8,.13), {
    words={oh={}, ah={Open=.6}, sigh={Open=.25, Air=.15}}
})
play(pipe, phrase([[
1: D4:q(oh) F4:e(ah) r:e [A4 D5]:h(sigh)
]]), {gain=.13})
```

- A word names a set of signed knob turns. `oh={}` plays an ordinary
  key. Move Open to change the whole line. A hard stop still applies
  to each strike.
- Put one word at the very end of the attack, as in `D4:q.>(ah)`
  or `D4:h~(oh) D4:h`. Copies and chords carry it with them. Read or
  set `n.word` on a Lua note. With a list, `{word="oh"}` fills only
  unmarked notes. A single `play` or `emit` accepts `word` too.
- Choose up to 32 names. Start with a letter, omit spaces and keep
  each within 32 UTF-8 bytes. An extra `turn` can move different knobs,
  up to eight in all.
- Read `instrument_words.Pipe` from `music.check`. Try
  `music.preview` or `music.trace` with `key:62, word:"sigh"`.
  Use `event:2, word:"sigh"` to hear the written F4 with that word
  at the same touch and length. Pass `word:""` to take off the word
  and leave any separate turns. Omit `word` to hear the original.
- On a note audition, check `word_edit.events` before using
  `word_edit.patch` with the same source in `music.check`. Trying
  `event:3, word:"oh"` on the A changes both keys of the chord if
  you write it. A repeated bar can change many more. If you get
  `word_edit.reason`, edit the code yourself. A generated note may
  have no single place to type the word.
- The words travel in the instrument file. To put that performance
  on the piano roll, use `music.instrument` with `target:"track",
  copy_notes:true`. The notes keep the turns. `note()` alone has no
  instrument to tell it what *sigh* means.

On the piano-roll copy, query `midi.words {item:"it_1"}` and
`midi.notes {item:"it_1",knobs:true}`. Use the actual item ID. To make
just the last key of the chord bright, leaving the other one breathy,
listen to the D5 alone. It has index 3 in the original four-note example.

```json
{"command":"midi.preview","args":{"item":"it_1","notes":[3],"word":"ah"}}
```

Omit `word` to hear it as played. Try `"keep_others":true` to hear
*ah* with the Air turn left in. You hear the take, all the track’s
layers, its automation and fader. A clip launches at beat zero. On a
looped item, give `pass` to choose a repetition, starting at zero.
Use `-1` for a note already ringing from the previous cycle at the
item's start. The preview lifts mute gates on the selected track and
leaves out incoming MIDI sends. If `midi.notes` gives `turn_warning`,
check that plug-in before choosing a later layer.
Check `changed`, `peak` and any `warnings`. Use `preview:false` for a
float WAV. To keep *ah*, put the same choice in an edit.

```json
{"command":"midi.edit","args":{"item":"it_1","ops":[
  {"op":"word","notes":[3],"word":"ah"}
]}}
```

This sets Open and clears the Air turn. To keep the breath, add
`"keep_others":true` to that op. Only knobs in this instrument's
vocabulary are affected. On a layered track, pass the same `fx` from
`turn_players` to `midi.words`, `midi.preview` and the word op. Other
layers with matching knobs hear the same turns. A change that would
combine two strikes is refused. Reread the notes for their new indices.

To let the player decide, leave the word unapplied. In the piano roll
they can right-click the D5, choose **Try a word… → ah**, then press
`A` to hear the breath and `B` to hear the new vowel. **Keep other
turns** brings the breath back. **Apply** writes the chosen amounts.

## Bend a string while it rings

Pluck a D and lower it a semitone without a second attack. The second
mode is a little sharp of an octave and dies out sooner. Listen first
to the high edge of each note, then to the low note left behind.

```lua
local ring = knob("Ring", 2.4, 0.2, 6)
local fall = min(1, max(0, (t - 0.14) / 0.23))
local f = pitch * 2 ^ (-fall / 12)
local low = resonate(0, f, ring, velocity)
local edge = resonate(0, 2.01*f, 0.52, velocity*0.38)
local wire = instrument("Slack", (low + edge) * oneshot(1.1))
play(wire, 0, "D4", 0.15, {gain=0.34, velocity=0.9})
play(wire, 1.8, "A3", 0.15, {gain=0.34, velocity=0.63})
```

- `strike` is the starting level of the ring. The voice reads it once
  at note-on. Omit it for a string moved solely by its surroundings.
- `ring` is the number of seconds to fall by 60 dB with no new drive.
  It can change mid-note. The range is 5 ms to 60 seconds. Use
  `oneshot` for a ringing pad or give an `adsr` enough release.
- `hz` moves the pitch without starting the ring again. The low limit
  is 10 Hz. New energy fades out from 45% to 49% of the sample rate.
  All four arguments accept signals and stereo pairs.

### Let another sound play the strings

Pass a recording as `input` and try the following source. One note stays
open on each string while the claps, consonants or key noises in the
recording pass through it. Change the first chord in the song and check
again to retune the strings.

~~~~lua
local x = highpass(sample(t), 100)
local air = knob("Air", 22, 0, 120)
local string = instrument("Wire", tanh(resonate(x*air, pitch, 1.6)))
local keys = chord_at(0, 3) or chord("Dm9", 3)
for i, key in ipairs(keys) do
    play(string, 0, key, beats, 0.8/#keys)
end
~~~~

A long sine at the right pitch builds up to roughly its own level.
A brief noisy hit needs more drive as the ring gets longer. Set **Air**
by ear and keep an eye on the peak. To hear both a finger and the room,
try **Lintel** in `music.examples`. Its drive compensates partly for ring
time and backs off for sustained recordings. Its fallback scales the
noise burst by `math.sqrt(sample_rate/48000)` to keep roughly the same
energy in the string's frequency band. Each played key starts the recording
from the beginning. In the example score, `offset` keeps the strings
with the performance as the chord changes.

## Write a pedal and a swell

Try this in a four-beat item. The fingers leave the first three keys
before the foot comes up. Move **Lift** across the last note to hear
how the chord clears.

```lua
local lift = control("Lift", 2.8, 1.5, 4)
note(0,   "A2", .5, 75)
note(.5,  "E4", .5, 64)
note(1,   "B4", .5, 67)
note(2.5, "C5", .5, 83)
pedal(0, lift)
cc("expression", {{0, 48}, {2, 112, "slow"}, {3.9, 54, "lin"}})
```

The reference sound follows the pedal. Use `mix:true` on a channel
with an instrument that responds to expression to hear the swell.
On a check, `outline:true` gives the finger `length` and, for a held
note, its longer `ring` in beats. `midi_outline` shows up to 1024
controller changes. Compare its size with `midi_controls`.

- `pedal(beat, duration, {channel=1, depth=127})` presses and lifts.
  Depth can be 64–127. Touching spans lift before the next press.
  Leave a tick for the lift, which falls on the last tick if the
  span reaches the end of the score. For half-pedalling write CC64
  directly. Use only one method on each channel.
- `cc(64, .5, 42)` sends a single change. For a sequence give pairs
  of beat and value (0–127) in time order. A third field shapes the
  approach to that point. Use `step` for a jump, `lin` for a straight
  ramp, `slow` to ease in or `fast` to ease out. Ramps take up to 16
  steps per beat. Use a CC number or a [piano-roll name](notation.md)
  such as `sustain`, `expression`, `breath` or `cutoff`.
- `midi_control(part_controls())` copies every controller from a MIDI
  part. It also accepts one entry, such as
  `midi_control({kind="bend", beat=2, value=-1024})`. Both `cc` and
  `midi_control` accept a final settings table, for example
  `{at=.5, channel=2}` to delay by half a beat and move to channel 2.
  Give different controller numbers separate ticks if order matters.
  For example, send a parameter number first and give its value at
  least `1/960` beat later. Steppe refuses a change that would put
  data entry before the selection.
- Stay inside the item. Include at least one note. At most 4096
  controller changes fit, counting both ends of each pedal and the
  steps in every swell. For a dense passage split the performance.

Try two held notes with [Wind](#bring-one-note-forward-in-a-chord)
or a Script Player with a `pressure` route to a knob. Press just the
upper one for a beat.

```lua
note(0, 62, 3, 90)
note(0, 66, 3, 90)
midi_control({kind="poly", beat=1, number=66, value=110})
midi_control({kind="poly", beat=2, number=66, value=0})
```

Use `mix:true` to hear the player. The number is the sounding MIDI key.
Put the first point after the attack. At the same tick Steppe sends
controllers first, then starts the new note at zero pressure. A key's
lane also affects unisons on the same channel. For pressure across the
chord, send `kind="pressure"` without a number and route `aftertouch`.

To reshape an existing lane, ask `midi.notes` for `poly_pressure:true`.
Use the actual item or clip ID. This edit softens F♯4 on channel 1
between beats 1 and 2. It keeps the point at 2 that lets go.

```jsonl
{"command":"midi.notes","args":{"item":"it_1","poly_pressure":true}}
{"command":"midi.edit","args":{"item":"it_1","ops":[
  {"op":"poly_pressure.clear","pitch":66,"from":1,"to":2},
  {"op":"poly_pressure.set","pitch":66,"points":[{"beat":1,"value":35},{"beat":1.5,"value":65}]}
]}}
```

Give `channel` on **both** operations for channels 2–16. These are
step values. Moving a note does not move a pressure lane. To restore
just this finger from the score on a later rewrite, use `edits:"keep"`
and `code_lanes:["ch1:poly66"]`.

## Answer a MIDI performance

Select a MIDI item and choose **Answer with music code…**. In **After
the pedal**, the player's keys make a soft knock and a whistle replies in
the gaps. Put the pedal down during the first gap, then choose **MIDI
part → Update from …** after writing. Listen for where the whistle enters.
Turn **Player** down if the original track is already playing.

Over MCP, pass `part:"it_1"` on a check, preview or write. To make a new
instrument from the same notes, choose an audio item as **Material**
(`input:"it_2"`) as well. Try a recording of a single pitched sound.
This plays it at its original speed on D4 and follows the pianist's touch.

~~~~~lua
local rate = pitch / hz("D4")
local key = instrument("Bellows", sample(travel(rate)) * adsr(.003, .3, .67, .12))
local tune = part()
for _, n in ipairs(tune) do
    play(key, n, {duration = n.ring, gain = .43})
end
report("First pedal or controller", part_controls()[1] or "none")
~~~~~

- `part()` returns a fresh list like `phrase()`. `note(part())` writes
  the played notes as editable MIDI with their note-off velocities.
  `play(key, part(), {voice="ch2"})` plays only channel 2. Give the program
  a tune to use when no part is bound with `part(phrase("1: F4:q C5:q A4:h"))`.
  The fallback expression runs either way. `part_beats` is zero if unbound.
- A note's `duration` is how long the finger held it. `ring` counts
  through a sustain pedal to pedal-up, another strike of the same key
  or the end of the part. The pedal is per channel. A release on the same
  tick as a pedal change goes first. A long ring costs real rendering
  time. Try `duration=math.min(n.ring, 3)` for a sound that dies away.
- `part_pedals()` gives each press in order with `beat`, `duration`,
  initial `depth` and `channel`. When `lifted` is true you can have
  another voice enter at `p.beat + p.duration`. A press held to the cut
  ends there with `lifted=false`. A press on the final tick leaves
  no room for `pedal()` to lift. Copy it with `midi_control` instead.
- `part_controls()` returns events with `beat`, `channel`, `kind`,
  `number` and `value`. For the damper, look for `kind == "cc"` and
  `number == 64`. A value of 64 or more holds notes. Other kinds are
  `program`, `pressure`, `poly` and `bend`. System-exclusive messages
  stay out of the score.
- The part follows the item's cut, speed, repeats and harmony. A note
  held across a cut starts again at zero. Only pedal changes inside the
  item count. Combine the items first if the foot went down earlier.
  A note's `bar` and `beat_in_bar` count from the start of the score.
  For a pickup, `local measure, offset = song_bar(n.beat)` gives its actual
  project bar and the number of quarter beats since the downbeat.
- A new score starts with the part's position and length unless you give
  your own. A library program keeps its saved length unless it has
  `uses_part:true`. A written answer keeps its own span. If a refreshed
  part has grown, check that the new ending still fits.
- On a written take or drawing, omit `part` to keep the captured notes
  even if the pianist edits or deletes the original. Look at `part.status`
  in `music.get` to see if it changed. Give the original item ID again
  to refresh. Pass the new `part.hash` from a check as `expect_part_hash`
  on the write to insist on the performance you tried. Use `part:"none"`
  to clear it or `part:"saved:tk_1"` to borrow another take's copy.
  A library program can request a part but never saves the pianist's notes.

## Write from a recording

The editor calls this **Material**. For MCP pass `input:"it_1"` to
`music.check`, `music.preview`, `music.write` or `music.instrument`.
Try the scores **Turning tape** and **Follow the hits** from `music.examples`.

- `input_seconds`, `input_frames`, `input_channels` and `input_rate`
  describe one mono or stereo recording, up to 12 million frames. All
  four are zero with no input.
- `sample(t)` plays from the start. `sample(travel(pitch / hz("C4")))` plays
  at the original speed on C4 and twice as fast on C5. For backwards
  playback use `sample((input_frames-1)/input_rate - t)`. The optional
  second argument picks the mean (0), left (1) or right (2). Combine left
  and right with `stereo(sample(x, 1), sample(x, 2))` to keep a stereo
  recording intact, and use `sample(offset + t)` when each hit starts at
  a different point. Outside the recording you hear silence.
- Repeat the half second starting at 1 s with
  `sample(1 + .5*wrap(travel(2)))`. Each wrap jumps to the start,
  which can click. For a smooth seam, take two reads half a turn
  apart. With `p = travel(rate)`, use `wrap(p)` and `wrap(p + .5)`.
  For each position `u`, play `sample(start + length*u)*sin(pi*u)^2`.
  Add the two. The weights sum to one, and each read is silent at
  its own jump. Tune by ear. Two reads can cancel if the vibrations
  are out of phase. For a pitched loop, fit an even number of
  vibrations in `length`. Use `saw` for a sawtooth tone.
  See [The Skater](../../docs/demos/house-on-the-water/skater.lua)
  for a sliding loop that holds its pitch.
- Use `t` for a fixed speed and `travel(rate)` when a hand can change
  it. A rate of zero holds the current position. Negative rates move
  backwards. The distance keeps changing during the release, even
  past the ends of a recording. To slow the tape on key-up, set
  `local hand = adsr(0,0,1,.4)` and play
  `sample(travel(pitch/hz("C4") * hand)) * hand`.
  For an oscillator with phase modulation, use
  `sin(tau * travel(pitch) + wobble)`. A pitch bend changes the
  speed of the phase from that moment on.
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

## Hold a few milliseconds on the keyboard

`harmonics(pitch, {1, 0, .3, 0, .12})` plays the first, third and fifth
harmonics together. Give any entry as a pair to set both sine and cosine
weights. For example, `{0, .3}` inside the list starts that harmonic at
its crest. Negative weights invert it. There is no automatic level change.
Listen at a few pitches before settling on a gain. High harmonics fade
before they could fold back into the sound.

Try a drum hit or a short syllable as Material. Use at least 20 ms of
recording and four beats. This takes a 5 ms imprint and makes a reed
whose even harmonics come in as you hold a key.

~~~~lua
local start = control("Print", .008, 0, input_seconds - .005 - 1/input_rate)
local h = cycle(start, .005, 32)
local full = harmonics(pitch, h)
for i = 2, #h, 2 do h[i] = 0 end
local hollow = harmonics(pitch, h)
local open = knob("Open", .85, 0, 1) * attack(.25)
local tone = hollow + (full - hollow) * open
local reed = instrument("Reed", tone * adsr(.005, .2, .8, .25))
play(reed, phrase([[
1: C#4:q E4:q [A3 C#4 E4]:h
]]))
~~~~

Move **Print** to choose a different piece of the hit. Change **Open**
on the instrument to hear how the even harmonics fill it out. Each call
to `harmonics` keeps the weights it saw. That is why editing `h` in the
loop leaves `full` unchanged.

Try [Ovation](../../docs/demos/show-of-hands/ovation.instrument) without a
recording. It carries three readings of one clap. On A3 (`key:57`),
compare `word:"mark"` with `word:"away"` at the same touch. Turn **Palm**
to move between the second and third readings.

To hear which overtone gives that second hand its bite, set
`controls:{"Palm":1}`. Find the second `harmonics` row in `music.trace`
with `detail:true` (follow `next` as `first`). Look for `weight_list:true`
on the row before trying an edit. Read its `harmonics`
from the fundamental up. Try the same key with this `music.preview`
argument. Replace the stage ID with the one you found.

```json
{"swap":{"stage":"<its id>","op":"harmonics",
         "levels":[{"harmonic":2,"level":0},{"harmonic":3,"level":0.011}]}}
```

The second harmonic goes quiet. The third keeps its phase at a new
linear level. A silent harmonic starts as a sine if you raise it again.
Use the returned `stage_edit.patch` to keep the change, after checking
which notes and instruments it affects. The levels are the weights you
wrote, before the high notes lose their upper harmonics. You can read
them on a calculated table too. To edit a calculated sound, change the
formula or open its exported instrument with those weights written out.

- `cycle(start, duration [, count, channel])` treats the given seconds
  as one repetition. For a steady A at 220 Hz, try `1/220` as the
  duration. For noise, tune the length by ear. Put the whole cycle
  inside the recording. Use at least three source frames and at most
  one second. Channel 0 (default) mixes both sides, 1 and 2 choose
  left and right.
- The result is a list of `{sine, cosine}` pairs in harmonic order.
  Ask for 1 to 64, default 32. Very short periods give you fewer.
  The average level and the component right at Nyquist are left out.
  Use `report("Print", h)` to see the numbers.
- `cycle`, `partials` and `pitches` share the 512 analysis windows.
  Across all cycles, the total of frames times returned harmonics
  must fit in 8 million.
- In the song you can change the recording and take a fresh imprint.
  **Make playable…** saves the weights in the voice. You can play it
  without sending the original file unless the voice also reads
  `sample`. A short waveform can still be recognizable in the weights.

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
independent. Use `music.collect` when sharing the project.

A sampler reports `requires_material:true`. The library and track targets
save its excerpt (up to 600 seconds) as a WAV beside the script.
`properties.material` in the command result tells you where the local WAV
is. A new track keeps `sample_input` in its patch. To add an instance
by hand, pass that reference in the patch's `properties.material`.

Only the chosen voice goes to the keyboard. Stereo signals, signal `pan()`,
`by_key()` maps, and `oneshot()` tails travel with the voice, and
`music.instrument` probes every mapped key before installation. A sparse
voice reports its playable keys in `mapped_keys`, while a chromatic voice
omits that field. Score effects (`echo()` and `room()`) and event `pan`
stay in the audio score. Per-event `offset` has no MIDI counterpart, so a
live voice reading `offset` compiles it as `0` and reports `live_offset:0`.
Calling `music.instrument` with `copy_notes:true` refuses when the chosen
voice has any sounding note with a nonzero `offset`. Map fixed slices with
`by_key()`, or export without `copy_notes` and use a `knob()` for a live
start position.

A piano-roll note carries one velocity. To copy changes in both loudness
and timbre, use `play(voice, line, {gain=0.2})` or give each strike
`{gain=0.2*touch, velocity=touch}`. With varying touch the copy uses
`dynamics="both"` and keeps the strike velocities. The gain at full touch,
including `master`, must fit in 0 to 1. If the two vary independently, the
copy preserves the accents and uses the strongest articulation throughout.
Check `warnings` for changes to very soft strikes and unisons as well as
dynamics, tuning, pan or voice stealing. Identical MIDI notes merge.
For a doubled line, layer the two sounds inside the instrument.
When calling `env.add`, use the parameter key from `parameters`
to write points in the knob's own units. For example, a knob named
**Speed** with a range of −2 to 2 and key `speed` stops the tape at
`param:"speed"` with `value:0`. Addressing it by display name
(`param:"Speed"`) uses the plug-in's 0 to 1 range. There, 0.5 stops
the tape and 0 runs it backwards at twice the original speed.

### Take a song to another studio

Keep the original instrument IDs so all the automation, knob settings,
internal routes and turns on the notes reach the right player. The
project must be saved. Use `job:true` for both steps with recordings.
Read the completed result with `job.get`.

1. Run `music.collect` with no other arguments. Check `ready` and
   `instruments`. The rows cover **all branch heads**, including alternate
   takes. Show the musician `recordings` and `recording_seconds` for the
   whole selection, then `new_recordings` and `new_recording_seconds` for
   the files you would add. Each recording goes in full.
2. After approval, repeat with `dry_run:false` and `expect_hash` set
   to that result's `plan_hash`. Set `include_recordings:true` only
   with permission to share every new recording. Declining leaves every
   existing file in place. Review `other_files` in the instruments folder
   and `media_files` outside it. Old recordings can remain in both.
   A null count means the contents couldn't all be checked.
   If `unsaved`, save the song. Send the project folder with its media.
3. At the destination, open the song and check `music.bring`. Inspect the
   instruments to install, including those on other branches. Apply with
   `dry_run:false` and **that check's** `plan_hash` as `expect_hash`.
   Installation needs Script Player. The song stays unchanged. A frozen
   player can be installed before you unfreeze it.

Check `other_plugins` at both ends. Look for `missing_plugins` and disabled
players. When `catalogue_empty` is true, availability is unknown. A ready
selection tells you only about the generated instruments. A musician
can make the same checks under **File → Project instruments…**.

If a row is blocked, read its error. To choose fewer instruments, check
again with `only` set to an array of row keys, and pass that selection
again on the write. Check again after a stale result or a failed install.
Already matching files are reused. The commands leave ordinary DSP scripts
and other plug-ins to their own installers.

### Take a voice to another studio

Use `music.instrument` with `item`, `instrument`, `target:"file"` and a
new absolute `path` ending in `.instrument`. You can also export a draft
from `source`. Turn the knobs first. Their current settings become the
defaults for the next player. A musician can drop the file on the main
window or choose **File → Open instrument…** and play the keys without
adding anything to the song.

Check `instrument_material` in `music.check` before sharing. If your
voice is on the list, the file will contain **the whole bound recording
interval**, even if the score plays a single short slice. Trim the input
first if you need to. The 64 MiB file limit allows about two minutes of
48 kHz stereo. The file leaves the written phrase, other voices and
comments behind. A table of pitches or sample starts can still reflect
the performance.

Try the [Water Piano](../../docs/demos/house-on-the-water/water-piano.instrument)
in a new project. The [original score](../../docs/demos/house-on-the-water/water-piano.lua)
shows how the string, hammer and water fit together.

1. Run `music.check` with `voice_file` set to the absolute filename and
   `include_source:true`. Save the returned `voice_hash` and pass it with
   `voice_file` on the following calls.
2. Try `music.preview` with `key:57`, `velocity:0.6` and `hold:1.2`.
   Compare `controls:{"Ripple":0.1}` with `controls:{"Ripple":0.95}`.
3. To play it yourself, call `music.instrument` with `target:"track"`.
   To compose, append a new line containing `play(voice, 0, 57, 2)` to
   the returned `source`. Send the combined text as `source` to
   `music.write` with `new_track:true`. Keep `voice_file` for a sampler
   so the engine can find the recording. You can replace it with a
   different recording by giving `input`.
4. Use the new `item` for later edits. Its take now has the program and
   its own copy of any recording. You can put the instrument file away.

### Start with the sound on a track

The player has turned **Ripple** down and made the keys more sensitive.
Get the `fx` of that instance. Run `music.check` with
`{"fx":"fx_1","include_source":true}`. Look for the new setting in
`source` and the key response in `instrument_keyboard`. Pass the returned
`fx_hash` with `fx` on each subsequent call. A change to the instrument
then stops the operation so you can check again.

To borrow just a sampler's recording, pass the returned `input.selector`
as `input` with your own `source`. Omit `fx` and `fx_hash`. The sound
stays available in this studio even if the original track is deleted.
Writing the take copies the recording into the project.

Try `music.preview` with `fx` and `key`. Append `play(voice,0,57,2)`
to the returned source to make a new take with `music.write`, `fx`
and `new_track:true`. Or call `music.instrument` with `fx`, `target:"file"`
and a new path to take the current settings to another studio. As with
any sampler export, this shares the full selected audio.
`includes_recording:true` confirms it. Channel effects, automation and
the performance stay in the song. For automated knobs the stored setting
travels, even during playback. Noise and drift keep their seed. Read
`warnings` for other mix settings left in the project. For an instrument
with internal modulation routes, save a plug-in preset instead.

This works for generated instruments installed with `editable:true`.
Keep their script folder together. If an older instrument lacks the
separate source, install it again from the original program. A sampler
needs its own installed recording.

### Change just this player's instrument

The left and right hands use the same glass piano on separate tracks.
To make the left hand darker, get that instance's `fx`, `source` and
`fx_hash` as above. Suppose a high partial in the extracted voice reads
`sine(pitch * 2.71)`. Try reducing its level with a small patch.

```json
{"fx":"fx_1","patch":[{"old":"sine(pitch * 2.71)","new":"sine(pitch * 2.71) * .4"}],"key":45}
```

Add the returned `fx_hash` to those arguments and run `music.preview`.
Try a soft and a hard key. When you like it, remove the key and velocity,
set `target:"fx"` and call `music.instrument` with the same patch and
hash. It returns the same effect ID and a fresh `fx_hash`. The right
hand keeps the original piano. Check `warnings` if the keyboard map
changed. Undo restores the old sound. Both library voices stay installed.

Keep the name and range of any knob connected to a lane, modulation or
MIDI learn. The generated key also has to stay the same. If the edit
would disconnect a control, try the idea on a separate channel with
`target:"track"`. To retain the player's settings, edit the code you
just read. Supplying a whole new score uses its own defaults.

In the FX window the musician can choose **Code…** on the same row
and **Update voice** after trying the change. A patch with a test
phrase may return `standalone:false`. The effect keeps the voice
alone. Offer to save the full program separately if those notes matter.

### Try a note before installing

Pass `key` (`0..127`) to `music.preview` to strike one note on a named
instrument, even when the program schedules no events and before installing
a plug-in. Pass `instrument` when the program names more than one voice,
plus optional `velocity` (`0..1`, default `1`) and `hold` (`0.01..8` s,
default `0.35`).

```jsonl
{"command":"music.preview","args":{"item":"it_1","key":50,"velocity":0.75,"hold":0.05}}
```

Try `instrument("Glass", sine(pitch) + .18*velocity*sine(4*pitch),
{gain=.3, voices=12, dynamics="articulation"})`. Press softly, then hard.
The high partial comes forward while the fundamental stays at the same level.

- `gain` sets full level (0 to 1, default .25). `voices` sets how many keys
  can ring at once (1 to 64, default 8 or 16 for a sparse map).
- When the voice reads `velocity`, `dynamics="both"` lets touch control both
  gain and the signal. This is the default. Choose `"level"` for gain alone,
  with fixed `articulation` (0 to 1, default 1). Choose `"articulation"` for
  the signal alone.
- Read `instrument_keyboard` in `music.check`. These settings travel with
  the instrument. `play` keeps its own gain and velocity. Copying notes can
  change the live settings to fit the phrase. Check the returned `keyboard`.

A key preview plays dry using the initial live patch (centered event pan,
`offset = 0`), independent of `master()`, `echo()`, and
`room()`. It cannot be combined with `mix`, `event`, or a lane, and `play:true`
auditions the strike on the audio device. Run `music.check` first to read
`instrument_keys` for any sparse voice and pick a mapped MIDI key.

### Bring one note forward in a chord

Give a player a sound at rest as well as one that answers a press.
Here the key starts out as a soft pipe. Put more weight on that finger
and a brighter note opens above it. The lowpass rounds off the changes
between incoming messages.

```lua
local air = lowpass(pressure, 9)
local pipe = instrument("Wind",
    (.28*sine(pitch) + air*.53*sine(pitch*2))*adsr(.01,.08,.8,.2))
play(pipe, 0, "D4", 2)
```

Check `instrument_keyboard.Wind.pressure`. Compare the same key with
two steady pressures and the same strike velocity. The **Pressure**
button in the Music window uses MIDI values. Divide by 127 for the
same level in a command.

```jsonl
{"command":"music.preview","args":{"item":"it_1","key":62,"velocity":0.7,"hold":1,"pressure":0}}
{"command":"music.preview","args":{"item":"it_1","key":62,"velocity":0.7,"hold":1,"pressure":0.8}}
```

`pressure` reads 0 in a scheduled audio note. To play a changing
gesture, use `music.instrument` with `target:"track"` and then
`music.write` the two-note [MIDI example](#write-a-pedal-and-a-swell) on that track.
Try `midi.preview` with both notes. In the piano roll, select them
and press `A` to hear the same performance. A keyboard with polyphonic
aftertouch can play the new sound directly. The response goes with
the `.instrument` file. A performance recorded in the song stays
there. On a voice with a knob, a player can also route ordinary channel
pressure to the knob in the plug-in. Its source is `aftertouch`.

In *Nobody Moves*, seven notes last the whole piece. Check the voice
[Hush](../../docs/demos/nobody-moves/hush.instrument) with
`voice_file` or read [its source](../../docs/demos/nobody-moves/hush.lua).
The difference between two filters on `pressure` makes a quick
push sound different from a slow one. Install it on a new track and
write [the seven curves](../../docs/demos/nobody-moves/pressure.lua)
with `music.write`, `length:116`. Try `midi.preview` on note index 4
for F4 and then on all seven for the whole phrase. To hear only the
turn in the middle, send the following to `midi.preview` with your item ID.

```json
{"item":"it_1","notes":[0,1,2,3,4,5,6],"from":56,"to":70,"preview":false}
```

Mark either or both ends in the same beats you read from `midi.notes`.
Keep the long notes selected even when they began much earlier. The
renderer plays the lead-in privately, so you hear the fingers already
pressing the keys and the room already ringing. On a long take use
`job:true` and read the file when the job completes.

### Mapped kits, per-key tails, and stereo voices

`by_key(table [, fallback])` turns a table of pitch names (`"C2"`, `"C#2"`,
`"Db3"`) or integer MIDI keys (`[36]`, `[38]`) into a signal. Values are
finite numbers frozen at compile time. Fractional pitches in `play()` look
up the nearest integer MIDI key while keeping their fine-tuned `pitch` in Hz.
Supplying `fallback` fills every unlisted key in `0..127` and keeps the voice
chromatic. Omitting `fallback` makes the map sparse, limiting the voice to
the listed keys.

When a voice uses several sparse `by_key()` maps, its playable keys are the
intersection of those maps (maps with a `fallback` add no restriction). If
sparse maps share no key, compilation fails. Sparse voices require `play()`
with a mapped key (`emit()` fails because it carries no key), and unmapped
keys are silent in Script Player. `music.check` lists each sparse voice's
keys under `instrument_keys`, and `music.instrument` returns them in
`mapped_keys`.

Pass a `by_key` map directly to `oneshot(lengths)` to give every pad its own
ring duration (`0.002..30` s). A short tap still plays the full pad tail, and
keeping `dur` short lets each hit pay `node_samples` only for its own key's
duration.

Here is a five-note handpan with per-key ring lengths, stereo detuning, and
per-key placement inside the voice. Save it to the library, try one of its
mapped keys (such as `key:50` or `key:64`) with `music.preview`, or export it
to a Script Player track.

```lua
local function handpan(brightness, width)
    local rings = by_key({ D3 = 1.1, A3 = 0.75, C4 = 0.65, D4 = 0.55, E4 = 0.45 })
    local seats = by_key({ D3 = 0, A3 = -0.6, C4 = 0.6, D4 = -0.28, E4 = 0.28 })
    local tone = sine(stereo(pitch, pitch * 1.003))
    local over = sine(pitch * 2) * 0.42 * decay(0.18)
               + sine(pitch * 3.01) * 0.18 * velocity * decay(0.06)
    local env = attack(0.004) * decay(rings * 0.45) * oneshot(rings)
    return pan((tone + brightness * over) * env, seats * width)
end

-- @example
local shine = knob("Shine", 0.55, 0, 1)
local width = knob("Width", 0.8, 0, 1)
local drum = instrument("Handpan", handpan(shine, width))

local pattern = {
    { 0.0, "D3", 0.24, 0.90 },
    { 0.5, "A3", 0.18, 0.60 },
    { 1.0, "C4", 0.20, 0.75 },
    { 1.5, "D4", 0.18, 0.65 },
    { 2.0, "E4", 0.20, 0.85 },
    { 2.5, "C4", 0.16, 0.55 },
    { 3.0, "A3", 0.18, 0.70 },
}

for _, step in ipairs(pattern) do
    play(drum, step[1], step[2], 0.08, { gain = step[3], velocity = step[4] })
end
room(1.4, 0.18)
```

For larger starters built around a recording, inspect **Pocket kit** (eight
drum pads cut from `hits()` with `by_key()` starts, trims, lengths, and
panning) and **Pollen** (a stereo grain cloud driven by `offset` and
`oneshot()`) in `music.examples`.

### Grain clouds and per-hit offsets

Build a grain voice once outside the scheduling loop and read `offset` so
hundreds of grains share one compiled graph. Supply an `input` recording when
checking or previewing a sampler cloud.

~~~~lua
local x = offset + t
local window = sin(pi * t / 0.12)^2 * oneshot(0.12)
local grain = instrument("Grain",
    stereo(sample(x, 1), sample(x, 2)) * window)
play(grain, 0, "C4", 0.05, { offset = 0.25, gain = 0.25 })
~~~~

Each grain pays `(end - start) * nodes` against the 800,000,000 `node_samples`
budget, and `oneshot()` sets the minimum grain length even when `dur` is tiny.
If a dense cloud grows costly or exceeds the budget, run `music.check` to read
`node_samples`, `render_budget`, and `voice_costs`. Keep the read position
`offset + t` and the window envelope in mono before combining with `stereo()`
so those nodes evaluate once per grain. Shorten the `oneshot()` length, lower
grain density, simplify filters or oscillators inside the grain, move shared
filtering onto track FX, or split a long cloud across shorter items. For heavy
renders that fit inside the budget, pass `job:true` to `music.preview` or
`music.write`.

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

## Listen inside a note

Suppose the third note sounds sharp at the front. You can hear what went
into its filter, what came out, and the whole note with the filter bypassed.
The change lasts for one preview. Your score stays intact.

1. Find the strike with `music.check` and `outline:true`. Run `music.trace`
   with the same item and `event:3`. For a fresh strike, substitute `key:60`
   and the instrument name. A test key has its own touch and random sounds.
2. Read `stages` from source to output. A filter's `inputs` give the signal,
   cutoff in Hz and Q when present. Pass `seconds:0.025` to measure 25 ms
   into the attack. Add `bins:64` to see how it changes across the note.
   If a fast oscillator fills every bin, add `window_seconds:0.01` to
   look at just 10 ms around that point. Each bin gives the minimum,
   maximum and first sample. `window.first_frame` counts from note-on.
   The levels and the stage IDs still cover the full performance.
   For a moving cutoff, add `connections:true`. Read the `cutoff`
   input's `source.knobs` to find which knobs can move it, then
   pass `detail:true` and `first` set to `source.step` to see how.
   A stereo filter can have a different `right_source`. Read the row's
   `feeds` to find the next operation or a second use of this signal.
   On a resonator, `strike` has `at_start:true` because the value that set
   it ringing was sampled at the beginning of the note.
3. Call `music.preview` with the same strike and `tap` set to a stage ID
   with `listen:true`. Try the oscillator first, then the filter. Pitch and
   envelopes are readings. You cannot send their numbers to the speakers.
4. Compare with the complete dry note by dropping `tap`. Give `without` the
   filter's ID if it has `bypass:true`. At an addition or subtraction, give
   `without` an input's `mute` address to leave out just that part. Other
   uses of the signal still play.
5. For a different sound, look for `alternatives`. If the oscillator is a
   saw, try the same event with `swap:{"stage":"<its id>","op":"triangle"}`
   in `music.preview`. Listen to the whole strike. Read `stage_edit.events`
   and `stage_edit.instruments` before you keep it. Six bars and a second
   keyboard might share that one oscillator.
6. Pass `stage_edit.patch` to `music.preview` on the same program with
   the solo and swap removed. Check the whole phrase. To change a saved
   score, pass the patch to `music.write` with the item and its
   `expect_hash`. Use the exact source you traced. If the call creates
   several different stages, change it in code and listen again.

The stages show raw levels. You hear them at the strike's level and pan,
without room or echo. A loud tap or bypass can be turned down for listening.
Check `listen_gain_db` and `dc_removed`. For all the arithmetic use
`detail:true`. A [component](#write-a-small-processor) stage also carries
`component` with its canonical C++ `source`. Continue at `first:next`
using the returned page number.
Trace again after editing the program.

## Find a note or an expensive voice

- Pass `outline:true` to `music.check` for the first 1024 events in score
  order (including each event's `offset`). Use `at:2.75` to ask what is
  sounding 2¾ beats into the item. Read `instrument_keys` to see the valid
  MIDI keys for any sparse voice. Pass an event's one-based `event` to
  `music.preview` to hear it alone with its own random stream. The `line`
  tells you where it was scheduled. For MIDI, `note_index` is the
  zero-based index `midi.edit` can use after that exact version is
  written. Event 1 can be in the middle of the piano roll when you
  schedule the melody before the bass. After edits, read `midi.notes`
  again to get the current positions.
- The check returns `node_samples`, `render_budget` and `voice_costs`, even
  when a score exceeds the render budget. If the performance is too expensive,
  shorten note durations, releases, or `oneshot()` lengths, simplify the
  busiest voice, or move one layer to its own item. Halving a long tail or
  giving each drum pad its own `oneshot(by_key(...))` length can save more
  than removing several oscillators from a short attack. `instrument_nodes`
  shows whether a named voice fits the 192-node live limit.
- When changing the code, pass `controls` as a map of names to values.
  Add `recall:true` to apply only values still in range for a declared
  control. Otherwise an unknown name or invalid value is an error.
- A write with `item` regenerates the complete original score, including
  its hidden start after a trim. To change the period, make a new item.
  `modified:true` from `music.get` means the take's material differs from
  the generated version.

## Keep the player's notes through a rewrite

A pianist retimes an E, adds a pedal change and skips a downbeat. You
want to change the bass underneath. Start with `music.get {item}`.
If `modified` and `can_keep_edits` are true, try `music.check` with
the following arguments. Substitute both hashes from that read and
use the control names in the score.

```json
{
  "item": "it_1",
  "edits": "keep",
  "controls": {"Swing": 0.07},
  "expect_hash": "<recipe_hash>",
  "expect_midi_hash": "<midi_hash>",
  "outline": true
}
```

The player's notes have `by_hand:true` and no code line. A changed
note counts as one removed and one added. An absorbed note is one
the score also picked up. The player keeps the attack, touch and
release. If `edits.unchanged` is true, this edit sounds the same on
the piano roll. Compare `edits.code_notes` with the addition count
to see how much the program still plays.

Look at `midi_lanes` too. Editing one pedal lift puts the whole
pedal lane in the player's hands. Its `owner` is `played` or, if the
player erased the lane, `cleared`. An untouched lane follows the
program. When `code_changed` and `player_changed` are both true, listen
to both alternatives. Add `"code_lanes":["ch1:cc64"]` to try just the
program's pedal on channel 1 with the player's other edits. Use the IDs
from the check. Coarse and fine messages share a lane, as do bank and
program changes.

Remove `outline` and listen with `music.preview`. Add `mix:true`
to hear how the channel's instrument responds to the controllers. Send the same revision
without `mix` to `music.write`. On `music.stale` read the item again.
The default `edits:"leave"` gives you the score alone on its own take.
The earlier take keeps all the edits either way.

A match uses key, channel and time. The player keeps the complete note
at the original position even when the score moves slightly. A bigger
change, two plausible hits or a longer gate colliding with an added
note can give `music.edits.conflict`. Check that line and listen before
choosing a clean take. For large shifts such as a new intro, assume
the edits will need to be moved by hand. Once the program itself drops
a deleted note, a later version can bring it back.

When `can_keep_edits` is false, the original sequence is unavailable.
That can happen after rewriting a trimmed part from the beginning.
The source library saves the program alone. Save the project to keep
the performance.

## Write a small processor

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

### Walk through Rainbell

Rainbell is a bell whose pitch settles with its own stored energy,
written as one component with four inputs (`drop`, `hz`, `ring`, `bend`).
Its score is [rainbell.lua](../../docs/demos/rainbell/rainbell.lua). The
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
- **Giving `decay()` too short a duration.** `decay()` cuts off at `beat + duration` unless extended by `adsr()` or `oneshot()`. Size `duration` to cover the decay tail within `beats`, or multiply by `oneshot()`.
- **Calling `emit()` or an unmapped key on a sparse `by_key()` voice.** Without a `fallback`, `by_key()` limits the voice to its listed keys and `emit()` carries no key. Use `play()` with a mapped key from `instrument_keys`, or supply a `fallback` number.
- **Using `offset` without reading it, or copying offset notes to MIDI.** Passing a nonzero `{offset=...}` requires a voice that references the `offset` signal, and `music.instrument` with `copy_notes:true` refuses nonzero offsets. Map fixed keyboard slices with `by_key()`, or export the voice without `copy_notes`.
- **Nesting stereo pairs or passing stereo to `pan()` position.** `stereo()` requires two mono signals and `pan()` requires a mono position. Split an existing pair with `local left, right = channels(sig)` first.
