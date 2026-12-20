# Instruments and the library

This guide turns a voice into a playable instrument, takes instruments to another studio, edits the sound on a track and keeps reusable programs in the library.

## From a sound to an instrument

`music.instrument` accepts a program as `source` or an existing score's
`item` ID. `instrument` selects a named voice when several are present.

| Target | Result |
|---|---|
| `source` | Complete DSP script and the parameter keys of the connected knobs |
| `library` | A copy installed in the script library |
| `track` | A new Script Player track. `copy_notes:true` also transfers the part to editable MIDI. |
| `rack` | A plugin module with [ports and cable endpoints](music-code-racks.md) |
| `fx` | A revision of an existing generated instrument |
| `file` | A portable instrument file |

Track playback requires Script Player on the plugin search path. A copied
part and the new instrument are independent of the score.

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
When calling `env.add`, use the parameter key from `parameters`
to write points in the knob's own units. For example, a knob named
**Speed** with a range of −2 to 2 and key `speed` stops the tape at
`param:"speed"` with `value:0`. Addressing it by display name
(`param:"Speed"`) uses the plug-in's 0 to 1 range. There, 0.5 stops
the tape and 0 runs it backwards at twice the original speed.

### Take a song to another studio

Instrument IDs bind automation, settings, routes and note turns to a player.
Collection and installation preserve those IDs. Both require `job:true`
when recordings are involved. `job.get` returns the completed result.

- `music.collect` needs a saved project. Its plan covers **all branch heads**
  and alternate takes. `recordings` and `recording_seconds` count the full
  selection. `new_recordings` and `new_recording_seconds` count additions.
  `include_recordings:true` includes each new recording in full. This can include
  unused portions of a recording. Existing recordings can remain inside the instruments
  folder (`other_files`)
  and outside it (`media_files`). A null count means incomplete inspection.
  The project folder and media travel together. `unsaved` flags changes
  that still need saving.
- `music.bring` plans installation in the destination studio, including
  instruments on other branches. Installation requires Script Player and
  leaves the song unchanged. Frozen players can be installed before thawing.
- Each operation defaults to a check. `dry_run:false` with `expect_hash`
  set to that operation's `plan_hash` applies the checked plan.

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

`voice_file` takes the absolute path of a portable instrument.
`music.check` with `include_source:true` returns its definition as
`source` and a `voice_hash` that guards later uses of the file.
`music.preview` can strike a `key` with a given `velocity` and `hold`.
`music.instrument` with `target:"track"` installs a player.

The returned program binds the voice as `voice`. Appending a call such
as `play(voice, 0, 57, 2)` schedules it in a score. A sampler still needs
`voice_file` for its recording unless `input` supplies a replacement.
After `music.write` the take has its own copy. The [portable example
and source](music-code-examples.md#example-files) show both representations.

### Start with the sound on a track

`music.check` with `{"fx":"fx_1","include_source":true}` returns
`source` with the player's current settings and the key response in
`instrument_keyboard`. The returned `fx_hash` guards operations on
that instance against intervening changes.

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
