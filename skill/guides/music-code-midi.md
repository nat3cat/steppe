# MIDI performances

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide writes pedals and controller lanes, answers a played MIDI part and keeps a player's piano-roll edits when the program changes.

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

Try two held notes with [Wind](music-code-voices.md#bring-one-note-forward-in-a-chord)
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
(`input:"it_2"`) as well. Start from the **Bellows** score in
[Answer a MIDI part](music-code.md#answer-a-midi-part). It plays a recording
of a single pitched sound at its original speed on D4 and follows the
pianist's touch.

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

## Play a rack

A rack patch with a Notes module is an instrument too. Load one, such as
the factory **Init Voice** or a preset of your own, and name the rack
instead of a track:

```json
{"rack": "rk_2", "source": "note(0, 48, 1, 90) note(1, 55, 1, 80)", "length": 4}
```

The notes go where the Notes module already listens: its source
channel, else the rack's own channel. When it listens to none, or with
`new_track:true`, the write makes a channel and routes it into the
module in the same undo step. The result's `rack.wiring` says which.
Name the module (`mo_N`) when the rack has more than one. Revise the
item afterwards with `item` as usual; the rack is left alone.
