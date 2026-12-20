# Music Code

A Music Code program is Lua 5.4 (`lua/1`) evaluated offline in a fresh
sandbox. The program describes a bounded span. A written take or automation
item keeps the source, settings and input snapshots used to produce it.

## Outputs and bindings

| Program | Result |
|---|---|
| `play(voice, beat, key, duration)` or `emit(signal, beat, duration)` | Stereo audio. `play` supplies pitch. `emit` schedules an unpitched event. |
| `note(beat, key, duration)` | Editable MIDI at 960 PPQ. Playback needs an instrument or rack. An isolated preview uses a reference voice. |
| `curve(beat, value)` | An automation drawing in the target envelope's units. `base(beat)` reads the underlying envelope. |
| `report(name, value)` alone | An analysis result available through `music.check` without creating an item. |

Audio, MIDI and automation are separate output modes. Reports can accompany
other results. A named instrument without events can be checked, exported
or struck with the `key` argument of `music.preview`.

An audio item bound as `input` supplies **Material** for sampling and
measurement. A MIDI item bound as `part` supplies notes and controller data.
Both can feed the same program. An existing score is addressed by `item`
or `automation_item`. The distinction matters when the original recording
has changed since the score was written.

## How a program runs

Lua executes once to calculate the score and build a signal graph. The
native renderer evaluates the graph for each event in 256-sample blocks.

```lua
local length = control("Length", 1, .25, 2)
local level = knob("Level", .5, 0, 1)
local voice = instrument("Tone", sine(pitch) * level)
play(voice, 0, 'Bb4', length)
```

`length` is a Lua number. It can determine a loop bound, event duration or
argument to `math.*`. `level` is a signal. Its value can change while a
voice plays. The graph can multiply by it, but Lua can't branch on its
sample value. `pitch` is a signal in Hz supplied by the event.

- `control` and `knob` take name, initial value, minimum and maximum.
  `inlet` takes name, minimum, maximum and **then** initial value.
- Each distinct root signal compiles once. Reusing it for multiple notes
  shares the graph definition. Each strike has its own state and time `t`.
  Within a strike, two uses of the same node share its output. For
  `local n = noise()`, `n - n` is silent.
- A named voice keeps its identity when passed directly to `play`. Wrapping
  it in a new expression makes the outer voice anonymous. Event `gain`
  changes the level while preserving the name. `velocity` is an input to
  the graph and affects sound where the graph uses it.
- `pairs` visits keys in order. `math.random` shares the seeded `rand` stream.
  The [Lua subset](music-code-reference.md#lua-functions) omits file access,
  module loading and metatables.

## Units and timing

- Positions are quarter beats from the start of the item. The default
  span is four beats. `beat + duration` must fit inside `beats`. Audio
  events need at least one frame and MIDI events at least one tick.
- `t` starts at zero for each strike. `t`, `offset`, envelope times and
  delay times use seconds. `seconds(duration, start_beat)` follows the
  tempo map over that interval. The start defaults to zero.
- Keys include `"C4"` and MIDI integers 0…127. `play` and `hz` also accept
  fractional keys. `69.25` is 25 cents above A4. MIDI channels are 1…16
  and MIDI velocities are integers 1…127.
- Event gain defaults to 0.25 (0…4), pan to 0 (−1…1). Left and right
  gains are `gain * sqrt(1 - pan)` and `gain * sqrt(1 + pan)`. There is no
  automatic normalization.
- `decay` ends with the event. `adsr` extends it by the release time.
  `oneshot` guarantees a minimum window with a 2 ms end fade. The item
  boundary clips all tails. Every event has a 2 ms end taper.
- `echo` and `room` mix the event sends inside the item. Echo feeds room.
  Each adds its wet output to the dry mix. Repeating either declaration
  replaces its settings.

## Checking, hearing and writing

`music.check` describes the compiled program. `music.preview` returns audio
without editing the project. Its `mix` option includes project routing.
`music.write` creates an item on a track, or adds a take to an existing item.
`music.automate` writes a lane. `music.instrument` converts a compatible named
voice to a playable instrument for a track or rack.

Large writes can run as jobs with a background or extended profile.
`profile_renderable` and `profile_refusal` apply to the selected profile.
`renderable` and `refusal` describe the interactive profile. A written take
remembers its profile. Checks and previews need the profile explicitly.

## References

- [Functions, limits and diagnostics](music-code-reference.md) and [signal ports and units](../generated/music-signals.md)
- [Revising saved scores](music-code-songs.md), [inspecting an event](music-code-inspect.md) and [automation](music-code-lanes.md)
- [Notation and phrasing](music-code-phrases.md), [MIDI and controllers](music-code-midi.md) and [recordings](music-code-recordings.md)
- [Voice inputs and expression](music-code-voices.md), [playable instruments](music-code-instruments.md) and [rack integration](music-code-racks.md)
- [Per-sample components](music-code-components.md) and [offline buffers](music-buffers.md)
- [Complete examples and source files](music-code-examples.md)
