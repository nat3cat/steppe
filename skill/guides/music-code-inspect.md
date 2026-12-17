# Inspect a note

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide finds a strike, listens inside it stage by stage and finds the voices that cost the most to render.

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
