# Recordings

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide reads a recording (**Material**, `input`): sampling, measuring, ringing strings, imprinting a cycle and grain clouds. Ringing modes are introduced in [Bend a string while it rings](music-code-voices.md#bend-a-string-while-it-rings).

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
  See [The Skater](music-code.md#example-files)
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

## What did the score hear?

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

## Let another sound play the strings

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

Try [Ovation](music-code.md#example-files) without a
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

## Grain clouds and per-hit offsets

Build a grain voice once outside the scheduling loop and read `offset` so
hundreds of grains share one compiled graph. Start from the grain voice in
[Play a recording](music-code.md#play-a-recording) and supply an `input`
recording when checking or previewing a sampler cloud.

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
