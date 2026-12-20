# Music Code examples

These are complete programs. [Music Code](music-code.md) describes the
execution model and [the reference](music-code-reference.md) lists signatures.
`music.examples` also returns scores and gestures through MCP.

- [Audio with a named instrument](#lyrical-bell), [audio without pitch](#rhythmic-texture),
  [MIDI](#native-midi) and [polyphonic audio](#filtered-chord-pad)
- Programs with an [audio input](#play-a-recording), a [MIDI part](#answer-a-midi-part)
  or an [envelope](#draw-on-a-mixer-lane)
- [Source files and portable instruments](#example-files) and [a component walkthrough](#walk-through-rainbell)

## Self-contained scores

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

## Walk through Rainbell

Rainbell is a bell whose pitch settles with its own stored energy,
written as one component with four inputs (`drop`, `hz`, `ring`, `bend`).
Its score is [rainbell.lua](#example-files). The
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
