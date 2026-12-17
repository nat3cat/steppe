# Instruments and the library

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide turns a voice into a playable instrument, takes instruments to another studio, edits the sound on a track and keeps reusable programs in the library.

## From a sound to an instrument

Write the [Lyrical bell](music-code.md#lyrical-bell), then try `music.instrument` with the returned `item`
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

Try the [Water Piano](music-code.md#example-files)
in a new project. The [original score](music-code.md#example-files)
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
