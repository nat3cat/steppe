# Inspect a note

`music.check` with `outline:true` identifies scheduled events.
`music.trace` can inspect an `event` by number, or strike a fresh `key`
on a named instrument. The latter has its own touch and randomness.

## Listen inside a note

A trace describes `stages` from source to output. Each stage's `inputs`
name the values it consumes, including filter cutoff in Hz and Q.
`at_start:true` marks an input sampled at note onset, such as a
resonator's strike.

- `seconds` selects an instant from note-on. `bins` gives the first sample,
  minimum and maximum for each interval. `window_seconds` narrows the view
  around that instant. `window.first_frame` counts from note-on. Stage IDs
  and overall levels still refer to the full performance.
- `connections:true` exposes `source.knobs` and `source.step`. A detailed
  page starting at that step shows how the signal was computed.
  `right_source` can differ for stereo. `feeds` lists downstream uses.
- In `music.preview`, `tap` takes a stage ID marked `listen:true`.
  Pitch and envelope readings have no audio tap. Omitting `tap` plays
  the dry event. `without` accepts a stage with `bypass:true` or the
  `mute` address of an input to a sum or difference. Muting one input
  leaves other uses of the signal intact.
- `swap` auditions a listed alternative operation. A single operation
  can feed several events and instruments. `stage_edit.events` and
  `stage_edit.instruments` identify the affected uses. `stage_edit.patch`
  applies to the exact source traced and can be previewed without a solo
  or swap. A saved revision can use `music.write` with `item` and
  `expect_hash`. A call generating several different stages may need
  a source edit instead.

The stages show raw levels. You hear them at the strike's level and pan,
without room or echo. A loud tap or bypass can be turned down for listening.
Check `listen_gain_db` and `dc_removed`. For all the arithmetic use
`detail:true`. A [component](music-code-components.md#write-a-small-processor) stage also carries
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
