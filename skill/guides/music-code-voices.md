# Shape a voice

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide builds expressive voices: vowels, per-note slides, named words, ringing strings, per-key pressure and mapped kits.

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

## Give each note its own slide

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

[The four-bar Glasshouse lead](music-code.md#example-files)
turns **Scoop**, **Vowel** and **Word** together, keeping a single
playable instrument for all fourteen syllables.

## Give the instrument its own words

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

Pass a recording through the string in [Let another sound play the strings](music-code-recordings.md#let-another-sound-play-the-strings).

## Bring one note forward in a chord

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
`music.write` the two-note [MIDI example](music-code-midi.md#write-a-pedal-and-a-swell) on that track.
Try `midi.preview` with both notes. In the piano roll, select them
and press `A` to hear the same performance. A keyboard with polyphonic
aftertouch can play the new sound directly. The response goes with
the `.instrument` file. A performance recorded in the song stays
there. On a voice with a knob, a player can also route ordinary channel
pressure to the knob in the plug-in. Its source is `aftertouch`.

In *Nobody Moves*, seven notes last the whole piece. Check the voice
[Hush](music-code.md#example-files) with
`voice_file` or read [its source](music-code.md#example-files).
The difference between two filters on `pressure` makes a quick
push sound different from a slow one. Install it on a new track and
write [the seven curves](music-code.md#example-files)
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

## Mapped kits, per-key tails, and stereo voices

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
