# Phrases and feel

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide reads piano-roll notation into Lua notes and shapes their timing and touch. The notation itself is in the [notation guide](notation.md).

## A bar you can play two ways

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

In [The Stolen Eighth](music-code.md#example-files), the little
whistle takes the last eighth note from each of six bars, then sings them
back as a tune. Set the project to 7/8 at 126 BPM from bar 1, paste the
code into a **56 beat** draft and press **Preview**. Change the last
note of bar 4 and hear what happens to the reply.

## Give two lines the same lilt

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
