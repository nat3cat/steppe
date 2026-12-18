# `music` commands

Lua scores, playable instruments, MIDI, audio and automation.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `music.automate@1`

Draw or regenerate an editable automation item from a music program.

Give env for an active mixer lane with an underlying point, source or library, position or bar and length in beats. Or give automation_item to regenerate that drawing. Pass its recipe_hash from music.get as expect_hash to guard against another author's edits. Use curve(beat,value,shape) in the lane's units, base(beat) for the underlying value, and control for adjustable settings. Use music.check with the same target to see the points and any write restrictions. An item masks the lane over its span. A varying lane needs cover true. Never overwrites hand edits, a pool or another drawing. One undo step. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `name` | string |  |  |  | Name for a new drawing. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `job` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready

### Examples

**Dip a fader for one bar** (`music_lane`)

```json
{
  "env": "en_1",
  "source": "curve(0,base(0),'slow') curve(2,-6,'slow') curve(4,base(4))"
}

```

Result:

```json
"<any>"

```

## `music.bring@1`

Install the project's collected instruments in this studio.

Check collected instruments for all branches. Inspect ready and instruments, then use dry_run=false with expect_hash from plan_hash. Installs verified local players and recordings without editing the song. Other plug-ins are listed separately. Check missing_plugins and catalogue_empty as well.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `dry_run` | boolean |  |  | true | Check without writing. Set false with expect_hash to carry out the approved plan. |
| `expect_hash` | string |  |  |  | The plan_hash from a successful check of this selection. |
| `only` | array |  |  |  | Limit to these instrument keys from a check. Check again with this list before writing. |
| `job` | boolean |  |  | false | Run file and voice checks in a cancellable job. |

### Result

```json
{}

```

### Examples

**Check the song before installing any instruments** (`saved`)

```json
{}

```

Result:

```json
"<any>"

```

## `music.check@1`

Compile a music score, list controls and trace notes at a beat.

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. No audio render. at is a relative beat. active lists up to 64 sounding events, including release but excluding shared echo and room tails. Line and event numbers start at 1. MIDI note_index is the zero-based position in midi.notes after writing. Use phrase('1: C4:q D4:q G4:h') with play or note to read a bar of piano-roll notation. instrument_material lists voices that read the recording. instrument_keys lists playable MIDI keys for sparse by_key maps. instrument_keyboard gives each voice's starting gain, touch response and polyphony. pressure:true means it reads per-key pressure. instrument_words lists named turns per voice. Play C4:q(oh) in a phrase, or audition a key with word 'oh'. Use play(v,0,60,1,{turn={Ring=.1}}) to add .1 to a voice knob for one strike. turns counts affected events and events clamped at a knob limit. See outline or active for each knob's base, amount and value. Try a strike with music.preview and key. report(name, value) adds results under report, even with no notes. With input, try report('Chord', pitches(0)) or report('Attacks', hits(.5, .1)). Give env or automation_item to check a drawing and inspect points, lane, blocked and the value at an optional beat. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. For a generated MIDI item, edits=keep carries the player's notes and entire changed controller lanes. midi_lanes shows the owner of each lane. Return individual lanes to the program with code_lanes. A conflict stops the operation. The default, leave, keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `edits` | string |  |  |  | Matches `^(keep\|leave)$`. |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  | midi_hash from music.get to guard the current performance |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  | Guard fx with the hash returned by music.check. |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  | Guard voice_file with the hash from music.check. |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `include_source` | boolean |  |  | false | Return the complete program after any patch. |
| `outline` | boolean |  |  | false | List the first 1024 strikes and first 1024 MIDI controls separately, or sample the underlying automation lane at 257 beats. |
| `at` | number |  | 0.0.. |  | Trace notes or inspect a curve at this item-relative beat. |
| `profile` | string |  |  |  | Limits for a job (default interactive). background allows about 100x the Lua, 20x the render work and 4x the buffer memory. extended also allows items up to 300 s. A write job can use the same profile. One of: interactive, background, extended. |
| `job` | boolean |  |  | false |  |

### Result

The result schema is 39 KB, so this lists each of its 2 shapes' top-level fields. Every nested field: [`music.check@1` in `music.results.md`](music.results.md#musiccheck1). The exact JSON Schema: `registry.describe {command: "music.check@1"}` or `registry --markdown`.

Shape 1 of 2: **`music_check`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `kind` | string | yes | audio or midi, analysis for a report with no notes, or automation. |
| `position` | number | yes | Start in quarter beats. With mix, the mixed span. |
| `length` | number | yes | Quarter beats including tails. |
| `seed` | integer | yes | Random seed. |
| `sample_rate` | number | yes | Project rate of the render. |
| `frames` | integer | yes | Frames rendered. |
| `seconds` | number | yes | Length in seconds. |
| `events` | integer | yes | Strikes scheduled. |
| `controls` | array of object | yes | Declared controls. |
| `instruments` | array of string | yes | Named voices. |
| `library_hash` | string |  | With library. Pass as library_hash. |
| `recipe_hash` | string |  | With item. Pass as expect_hash. |
| `item_position` | number |  | With item, its start in quarter beats. |
| `item_length` | number |  | With item, its length in quarter beats. |
| `input` | object |  | With input, the selected recording interval. |
| `buffers` | object |  | Only for a score that made buffers. |
| `env` | string |  | A drawing's lane. |
| `automation_item` | string |  | The drawing being regenerated. |
| `lane` | object |  | A drawing's lane. |
| `loop` | boolean |  | A drawing's item loops. |
| `baseline` | number |  | A drawing item's baseline. |
| `amplitude` | number |  | A drawing item's amplitude. |
| `blocked` | object |  | Why a drawing cannot be written. |
| `points` | array of object |  | A drawing's points. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `part` | object |  | With part, the performance read. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |
| `at` | object |  | A drawing's value at the requested beat. |
| `outline` | array of object |  | With outline, the first 1024 strikes. |
| `midi_outline` | array of object |  | With outline on MIDI, the first 1024 controller events. |
| `source_beat` | number |  | With at, the beat in the source. |
| `source_frame` | integer |  | With at, the frame in the source. |
| `active` | array of object |  | With at, up to 64 sounding strikes. |
| `active_count` | integer |  | With at, all sounding strikes. |
| `source` | string |  | With include_source, the program after any patch. |
| `report` | value |  | Values given to report(name, value). |
| `live_node_limit` | integer | yes | Nodes a live instrument may use. |
| `instrument_nodes` | object | yes | Nodes per named voice. |
| `instrument_keyboard` | object |  | Keyboard response per voice. |
| `instrument_words` | object |  | Named turns per voice and word. |
| `instrument_material` | array of string |  | Voices that read the recording. |
| `instrument_keys` | object |  | Playable keys of sparse by_key voices. |
| `node_samples` | integer | yes | Work of this score. |
| `render_budget` | integer | yes | Work allowed for a render. |
| `renderable` | boolean | yes | Fits the interactive limits for audio rendering. |
| `profile` | string |  | A background or extended check's profile. |
| `refusal` | object |  | With profile, why an interactive write refuses an unrenderable score. |
| `profile_renderable` | boolean |  | With profile, whether a write job under that profile renders the score. |
| `profile_render_budget` | integer |  | With profile, the work that profile allows a render. |
| `profile_refusal` | object |  | With profile, why a write under it refuses an unrenderable score. |
| `voice_costs` | array of object | yes | Most expensive voices first, at most 32. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready

### Examples

**Find the first note** (`empty`)

```json
{
  "source": "note(0,'C4',1)",
  "at": 0
}

```

Result:

```json
"<any>"

```

**Follow a written bar** (`empty`)

```json
{
  "source": "note(phrase('1: C4:q D4:q G4:h'))",
  "outline": true
}

```

Result:

```json
"<any>"

```

## `music.collect@1`

Pack the project's generated instruments with its media.

Check the generated players on every branch head. Inspect ready, instruments, unsaved, other_plugins, other_files and recording_seconds. With dry_run=false and expect_hash from plan_hash, create independent .instrument files under project media. Set include_recordings=true for new_recordings. Existing recordings and other media always travel with that folder. Save before sending.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `dry_run` | boolean |  |  | true | Check without writing. Set false with expect_hash to carry out the approved plan. |
| `expect_hash` | string |  |  |  | The plan_hash from a successful check of this selection. |
| `only` | array |  |  |  | Limit to these instrument keys from a check. Check again with this list before writing. |
| `include_recordings` | boolean |  |  | false | Permit copying the complete bound recordings into new instrument files. |
| `job` | boolean |  |  | false | Run file and voice checks in a cancellable job. |

### Result

```json
{}

```

### Examples

**Check what the project would share** (`saved`)

```json
{}

```

Result:

```json
"<any>"

```

## `music.detach@1`

Keep the sound, notes or automation and remove the music code.



Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | a music item id, e.g. "it_1". |
| `automation_item` | string |  |  |  | a generated automation item id, e.g. "ai_1". |

### Result

```json
{
  "type": "object",
  "title": "empty",
  "properties": {
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "additionalProperties": false
}

```

### Errors

- `music.missing`: the active take has no generator Hint: activate a music take

### Examples

**Detach a performance** (`song_with_music`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{}

```

## `music.examples@1`

Read the editor’s playable examples as complete music programs.

Run an example's source with music.check, music.preview or music.write. Each fits the default four quarter beats. The examples use beats to follow a different length. For gestures, give env and use music.automate to draw the result.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{}

```

### Examples

**Read the starters** (`empty`)

```json
{}

```

Result:

```json
"<any>"

```

## `music.get@1`

Read the source of a take or automation item without running it.

recipe holds the original generated length, seed and controls. length is the item's current span. Give item for a take or automation_item for a curve. modified compares the points and period, stored media identity or current MIDI against the original output hash. It ignores take FX and playback settings. Pass recipe_hash as expect_hash when changing a program. For MIDI, can_keep_edits reports whether the original notes are available. Guard the performance with midi_hash. part.status compares the saved part with its source item.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | a music item id, e.g. "it_1". |
| `automation_item` | string |  |  |  | a generated automation item id, e.g. "ai_1". |

### Result

```json
{}

```

### Errors

- `music.missing`: the active take has no generator Hint: activate a music take

### Examples

**Inspect an existing score** (`song_with_music`)

```json
{
  "item": "it_1"
}

```

Result:

```json
"<any>"

```

## `music.instrument@1`

Turn one named voice into a playable, polyphonic DSP instrument.

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. target source (default) returns checked DSP text. library installs a distinct script without replacing edits. track also adds a new channel with this instrument. rack adds a plugin module playing the named instrument to rack, returning its ports and the cable ends of its knobs, in one undo step. fx revises that channel or rack module in one undo step. Pass fx and fx_hash from music.check. Patch its current voice or give source with the desired settings. Connected parameters must keep their name, key and range. copy_notes adds editable MIDI on a new track, folding gain into velocity. Each note keeps its knob turns. The channel and notes undo together. The library script stays. Only connected knobs become parameters. The player keeps by_key maps, formant, harmonics, resonate, travel, wrap and stereo signals. A formant band costs 16 nodes per channel. A harmonic series costs 2 plus half its length rounded up. cycle captures weights in the voice. Only sample needs the original recording. Nonzero sample offsets cannot be copied as MIDI. Echo, room and event pans stay in the original score. Track creation requires Script Player. A voice reading sample() reports requires_material. Installation saves the selected interval beside the script and returns its local path in properties.material. A new track stores sample_input in the patch. Pass it as input to borrow the recording independently. file creates a portable instrument at path, including the selected recording when sampled, with no library or project edit. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  | Guard fx with the hash returned by music.check. |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  | Guard voice_file with the hash from music.check. |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `instrument` | string |  |  |  | The voice name. Omit for a single named instrument. |
| `target` | string |  |  | "source" | Matches `^(source\|library\|track\|file\|fx\|rack)$`. |
| `rack` | string |  |  |  | With target rack, the rack that receives the instrument id, e.g. "rk_1". |
| `path` | string |  |  |  | With target=file, create this new absolute .instrument path. A sampling voice includes the complete selected recording interval. |
| `copy_notes` | boolean |  |  | false | With target track, copy the voice's notes and per-strike knob turns to the piano roll. |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `job` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready
- `music.player`: Script Player did not list the script Hint: check the plug-in search path

### Examples

**Get DSP for an instrument without writing files** (`empty`)

```json
{
  "source": "instrument('Glass',sine(pitch)*decay(.35))"
}

```

Result:

```json
"<any>"

```

## `music.library.get@1`

Read editable music source and settings, or just its functions.

The full score excludes the settings header. part functions returns the text before -- @example. The file hash guards a subsequent save. No music runs.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `name` | string |  |  |  | Program name without .lua. |
| `part` | string |  |  | "all" | Matches `^(all\|functions)$`. |

### Result

```json
{}

```

### Errors

- `music.library.missing`: no such program Hint: choose a name from music.library.list

### Examples

**Read a saved phrase** (`music_library`)

```json
{
  "name": "First motif"
}

```

Result:

```json
"<any>"

```

## `music.library.list@1`

Browse saved music programs without running them.

Each entry gives its name, hash, length, seed, description and whether it has functions, a recording or a MIDI part. Check skipped for invalid files and pass next as after for another page.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `search` | string |  |  | "" | Part of a name, ignoring ASCII case. |
| `after` | string |  |  | "" | Continue after the previous next value. |
| `limit` | integer |  | 1.0..128.0 | 64 |  |

### Result

```json
{}

```

### Examples

**Find glass sounds** (`empty`)

```json
{
  "search": "glass"
}

```

Result:

```json
"<any>"

```

## `music.library.save@1`

Save a reusable Lua score or an active take’s program to the library.

Give source, item or automation_item. No execution or project edit. The library stores source, length, seed and controls. It leaves out recordings, MIDI parts and project references. Replacing different contents requires expect_hash from music.library.get. Project undo does not change library files.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `name` | string |  |  |  | Program name without .lua. |
| `source` | string |  |  |  |  |
| `item` | string |  |  |  | copy this take's program and settings without recordings or MIDI parts id, e.g. "it_1". |
| `automation_item` | string |  |  |  | Copy a drawing's program and settings. id, e.g. "ai_1". |
| `about` | string |  |  |  |  |
| `length` | number |  | ..4096.0 |  |  |
| `seed` | integer |  | 0.0.. |  |  |
| `controls` | object |  |  |  |  |
| `material` | boolean |  |  |  | Suggest choosing a recording. No binding is saved. |
| `uses_part` | boolean |  |  |  | Default to the selected MIDI part’s length. No notes are saved. |
| `expect_hash` | string |  |  |  | a program hash from music.library.get |

### Result

```json
{}

```

### Errors

- `music.library.exists`: a different program uses this name Hint: choose a new name or inspect it before replacing
- `music.library.changed`: the name no longer holds the expected file Hint: read the new source or save a copy

### Examples

**Keep a simple motif** (`empty`)

```json
{
  "name": "First motif",
  "source": "note(0,'D4',1)"
}

```

Result:

```json
"<any>"

```

## `music.list@1`

Find scores on active takes and automation items without running them.

Read scores in arrangement order. Each row includes the music.get guards and modified flag, current controls, adjusted names and source_hash. Equal functions_hash means identical text before -- @example. For a part or input with a known origin, status compares the stored copy with the source item and current_hash identifies the notes or samples available now. Use music.get for the whole recipe.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `track` | string |  |  |  | Take scores and automation directly on this track. id, e.g. "tr_1". |
| `input` | string |  |  |  | Scores that sampled this audio item, even if it is gone. id, e.g. "it_1". |
| `part` | string |  |  |  | Scores holding a copy of this MIDI item, even if it is gone. id, e.g. "it_1". |
| `kind` | string |  |  |  | Matches `^(audio\|midi\|automation)$`. |
| `first` | integer |  | 1.0.. | 1 | Row to start at, counting from 1. Pass next to continue. |
| `limit` | integer |  | 1.0..128.0 | 32 |  |

### Result

```json
{}

```

### Examples

**Find the scores in this song** (`song_with_music`)

```json
{}

```

Result:

```json
"<any>"

```

## `music.module@1`

Install a music program's module() export as a custom rack module.

source (a music program) or library (a saved one's name). Use a standalone program without a recording or MIDI part. A module('Name', component, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'}) declaration in it only marks an export, and only this command installs one. export picks a declaration by name (needed when there are several). The component becomes a poly module: one port per process() input and one output, each up to 16 channels, each channel with its own state. It is written into the module library as module.write does (name: its library name, default the export's in lower case, or the name it was installed under before; id: default <vendor>.music-module.<name>), so module.add takes its id and racks playing it are rebuilt. Installing again replaces the module with the same id. dry_run checks and compiles it and returns its source, saving nothing.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  |  |
| `library` | string |  |  |  | A saved music program's name. |
| `export` | string |  |  |  | The module() declaration's name; optional with one export. |
| `name` | string |  |  |  | Library name: lower case, digits, '_' or '-'. |
| `id` | string |  |  |  | ModuleInfo.id, a reverse-DNS name. |
| `dry_run` | boolean |  |  | false |  |
| `include_source` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `music.module`: no such export, a refused declaration, a bad id or a taken name Hint: the message names what to change
- `module.id_taken`: a built-in or another library module has the id Hint: give id your own reverse-DNS name
- `module.name`: not a library name Hint: lower case, digits, '_' or '-'

### Examples

**Install a saturator component as a rack module** (`empty`)

```json
{
  "source": "local clay = component [[\nstruct Clay : Processor {\n    double y = 0;\n    double process(double x, double heat) {\n        y += 0.1 * (tanh((1 + 4 * heat) * x) - y);\n        return y;\n    }\n};]]\nmodule('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})\n"
}

```

Result:

```json
{
  "name": "clay",
  "path": "<any>",
  "ok": true,
  "diagnostics": [],
  "type": "<any>",
  "reloaded": 0,
  "export": "Clay",
  "id": "<any>",
  "ports": "<any>",
  "installed": true
}

```

## `music.preview@1`

Hear a Lua music score before editing, with inline audio.

No project edits. See guides/music-code.md. Length in quarter beats (default 4). Dry by default, with a neutral MIDI voice. For mix, MIDI needs a track instrument. Try a word on an event at its written touch. Check word_edit.events before applying the patch to chords or repeats. Use music.trace for tap and without. Files in renders/auditions are 48 kHz MP3 or project-rate float WAV (preview false). Peak is linear before encoding. Inline audio defaults on except with job or play. Follow jobs with job.get. Stop device playback with audition.stop. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. For a generated MIDI item, edits=keep carries the player's notes and entire changed controller lanes. midi_lanes shows the owner of each lane. Return individual lanes to the program with code_lanes. A conflict stops the operation. The default, leave, keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `edits` | string |  |  |  | Matches `^(keep\|leave)$`. |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  | midi_hash from music.get to guard the current performance |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  | Guard fx with the hash returned by music.check. |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  | Guard voice_file with the hash from music.check. |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `instrument` | string |  |  |  | The voice name. Omit for a single named instrument. |
| `new_track` | boolean |  |  | false | Use a new channel for this performance. |
| `track` | string |  |  |  | a channel for a new performance id, e.g. "tr_1". |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `event` | integer |  | 1.0.. |  | Solo a dry event from music.check, 1-based. |
| `key` | integer |  | 0.0..127.0 |  | Try a MIDI key on one named instrument, even without a phrase. |
| `word` | string |  |  |  | With key or event, audition one of the instrument's words. An empty string removes the word for this audition. Other turns stay. |
| `velocity` | number |  | 0.0..1.0 |  | Strike velocity with key, default 1. |
| `pressure` | number |  | 0.0..1.0 |  | Constant finger pressure with key, 0..1. Default 0. See instrument_keyboard. |
| `hold` | number |  | 0.01..8.0 |  | Seconds to hold key before release, default 0.35. |
| `mix` | boolean |  |  | false | Audition in the arrangement on item, track or new_track. Always on for a lane. |
| `tap` | string |  |  |  | Hear a stage id with listen true from music.trace for this event or key. |
| `without` | string |  |  |  | Omit a sum input by its mute address or skip a stage with bypass true. From music.trace. |
| `swap` | object |  |  |  |  |
| `swap.stage` | string |  |  |  | Stage id from music.trace on this event or key. |
| `swap.op` | string |  |  |  | An alternative from that stage, or harmonics with levels. Hear the new strike. Returns stage_edit with a checked patch and all affected instruments and note count. |
| `swap.levels` | array |  |  |  | Only for harmonics. Set each chosen harmonic once in a literal list of weights. Omitted harmonics stay as written. |
| `preview` | boolean |  |  | true |  |
| `include_audio` | boolean |  |  |  |  |
| `loop` | boolean |  |  | false | Repeat an in-memory audition until stopped or replaced. |
| `play` | boolean |  |  | false | Audition in memory on the running device. No file or inline data. |
| `profile` | string |  |  |  | Limits for a job (default interactive). background allows about 100x the Lua, 20x the render work and 4x the buffer memory. extended also allows items up to 300 s. A write job can use the same profile. One of: interactive, background, extended. |
| `job` | boolean |  |  | false |  |

### Result

The result schema is 32 KB, so this lists each of its 2 shapes' top-level fields. Every nested field: [`music.preview@1` in `music.results.md`](music.results.md#musicpreview1). The exact JSON Schema: `registry.describe {command: "music.preview@1"}` or `registry --markdown`.

Shape 1 of 2: **`music_preview`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `kind` | string | yes | audio or midi, or automation for a drawing. audio for a key. |
| `position` | number | yes | Start in quarter beats. With mix, the mixed span. |
| `length` | number | yes | Quarter beats including tails. |
| `seed` | integer | yes | Random seed. |
| `sample_rate` | number | yes | Project rate of the render. |
| `frames` | integer | yes | Frames rendered. |
| `seconds` | number | yes | Length in seconds. |
| `events` | integer | yes | Strikes scheduled. |
| `controls` | array of object | yes | Declared controls. |
| `instruments` | array of string | yes | Named voices. |
| `library_hash` | string |  | With library. Pass as library_hash. |
| `recipe_hash` | string |  | With item. Pass as expect_hash. |
| `item_position` | number |  | With item, its start in quarter beats. |
| `item_length` | number |  | With item, its length in quarter beats. |
| `input` | object |  | With input, the selected recording interval. |
| `buffers` | object |  | Only for a score that made buffers. |
| `env` | string |  | A drawing's lane. |
| `automation_item` | string |  | The drawing being regenerated. |
| `lane` | object |  | A drawing's lane. |
| `loop` | boolean |  | A drawing's item loops. With play, whether the audition repeats. |
| `baseline` | number |  | A drawing item's baseline. |
| `amplitude` | number |  | A drawing item's amplitude. |
| `blocked` | object |  | Why a drawing cannot be written. |
| `points` | array of object |  | A drawing's points. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `part` | object |  | With part, the performance read. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |
| `key` | integer |  | With key, the MIDI key. |
| `hold` | number |  | With key, seconds held. |
| `velocity` | number |  | With key, 0..1. |
| `keyboard` | object |  | With key, the voice's response. |
| `pressure` | number |  | With key on a pressure voice, 0..1. |
| `word` | string |  | With key, the word auditioned. |
| `turn` | object |  | With key and word, its turns by control name. |
| `instrument` | string |  | With key, the voice. |
| `stage_edit` | object |  | With swap, the checked edit. |
| `word_edit` | object |  | With event and word, a source edit or the reason there is none. |
| `mix` | boolean |  | Heard in the arrangement. |
| `tap` | string |  | Stage heard. |
| `without` | string |  | Stage or input left out. |
| `listen_gain_db` | number |  | Trim applied to tap or without. |
| `dc_removed` | boolean |  | Offset removed for tap or without. |
| `solo` | object |  | With event, the strike heard. |
| `peak` | number | yes | Linear peak before encoding. |
| `reference_voice` | boolean | yes | MIDI heard through a neutral voice. |
| `reference_controllers` | array of string |  | Controllers the reference voice follows. |
| `audition` | string |  | With play, the audition ID. |
| `audition_seconds` | number |  | With play, seconds queued. |
| `truncated` | boolean |  | With play, the audition was shortened. |
| `path` | string |  | Without play, the preview file. |
| `format` | string |  | File format. |
| `file_sample_rate` | number |  | File rate. |
| `inline_audio` | array of object |  | Synchronous with include_audio, the attached file. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready
- `audition.loop`: the audition would be truncated Hint: shorten the score or set loop false

### Examples

**Audition a struck sine** (`empty`)

```json
{
  "source": "emit(sine(550)*decay(.16),0,1)",
  "length": 1
}

```

Result:

```json
"<any>"

```

**Tap a mapped pad** (`empty`)

```json
{
  "source": "instrument('Kit',sine(by_key({C2=110,D2=340}))*decay(.05)*oneshot(.3))",
  "key": 38,
  "hold": 0.02
}

```

Result:

```json
"<any>"

```

## `music.revise@1`

Check a change across scores or apply it in one undo step.

Pass explicit scores and guards from music.list. Give patch, controls, refresh_part or refresh_input. By default check all rows and inspect ready, before, after and any error in scores. With dry_run=false render and attach every take and drawing together. A stale score, change of output kind, lost adjusted control or MIDI conflict stops the whole edit. MIDI always keeps the player's edits. Earlier takes remain available. For large edits use job=true. Each score keeps the profile its take was written under. A background or extended score needs job=true. A write counts scores still reading an earlier version of a revised item in pending_answers. No automatic updates or links are created.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `scores` | array |  |  |  | Explicit destinations in reply order. Each must occur once. |
| `scores[].item` | string |  |  |  | The generated active take of this item. id, e.g. "it_1". |
| `scores[].automation_item` | string |  |  |  | A generated automation drawing. id, e.g. "ai_1". |
| `scores[].expect_hash` | string |  |  |  | The recipe_hash returned by music.list. |
| `scores[].expect_midi_hash` | string |  |  |  | Required on MIDI. Give midi_hash to keep the current piano-roll edits. |
| `scores[].expect_input_hash` | string |  |  |  | Required with refresh_input. Give input.current_hash from music.list. |
| `scores[].expect_part_hash` | string |  |  |  | Required with refresh_part. Give part.current_hash from music.list. |
| `patch` | array |  |  |  | Apply these replacements to each source. Preserve player-adjusted controls. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `controls` | object |  |  |  | Set these values on every score, including previously adjusted controls. |
| `refresh_input` | boolean |  |  | false | Read each score's original audio item again. |
| `refresh_part` | boolean |  |  | false | Read each score's original MIDI item again. |
| `dry_run` | boolean |  |  | true | Check all scores without rendering. Set false to write them together. |
| `job` | boolean |  |  | false | Return a cancellable background job. Recommended for writes. |

### Result

```json
{}

```

### Examples

**Catch an outdated recipe before moving a note** (`song_with_music`)

```json
{
  "scores": [
    {
      "item": "it_1",
      "expect_hash": "sha256:0000000000000000000000000000000000000000000000000000000000000000",
      "expect_midi_hash": "sha256:0000000000000000000000000000000000000000000000000000000000000000"
    }
  ],
  "patch": [
    {
      "old": "60",
      "new": "64"
    }
  ]
}

```

Result:

```json
"<any>"

```

## `music.trace@1`

Inspect the sound path, source lines and levels inside one note.

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. Choose one dry event by its 1-based outline number, or a test key on a named instrument. Give word to compare another gesture on that event or key. Give seconds from note-on for sample readings and bins for waveforms. Use window_seconds to see a few cycles near the cursor. Stages run from inputs to output. Read the corresponding code in lines. Set detail true for every operation, connections true to follow the wiring. Level readings precede the note gain and pan. A resonate stage measures its strike at note-on and frequency and ring at the cursor. To compare with music.preview on the same strike, give tap the id of a stage with listen true. Or give without the id of a stage with bypass true or an input's mute address. No project edit or audio file. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  | Guard fx with the hash returned by music.check. |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  | Guard voice_file with the hash from music.check. |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `instrument` | string |  |  |  | The voice name. Omit for a single named instrument. |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `event` | integer |  | 1.0.. |  | Solo a dry event from music.check, 1-based. |
| `key` | integer |  | 0.0..127.0 |  | Try a MIDI key on one named instrument, even without a phrase. |
| `word` | string |  |  |  | With key or event, audition one of the instrument's words. An empty string removes the word for this audition. Other turns stay. |
| `velocity` | number |  | 0.0..1.0 |  | Strike velocity with key, default 1. |
| `pressure` | number |  | 0.0..1.0 |  | Constant finger pressure with key, 0..1. Default 0. See instrument_keyboard. |
| `hold` | number |  | 0.01..8.0 |  | Seconds to hold key before release, default 0.35. |
| `bins` | integer |  | 0.0..128.0 | 0 | Waveform bins per stage. Each gives minimum, maximum and first sample. |
| `seconds` | number |  | 0.0.. | 0.0 | Read each stage this many seconds after note-on. |
| `window_seconds` | number |  | 0.0.. | 0.0 | With bins, zoom in around seconds. Zero shows the full strike. Levels always measure the full strike. |
| `detail` | boolean |  |  | false | Show all operations, including constants and arithmetic. |
| `connections` | boolean |  |  | false | Show the sources and knobs feeding each input and where the output goes. Follow a step with detail:true and first set to that step. |
| `first` | integer |  | 1.0..1024.0 | 1 | First row in the path, from 1. |
| `limit` | integer |  | 1.0..64.0 | 16 | Rows to return. Use next for another page. |
| `job` | boolean |  |  | false |  |

### Result

The result schema is 30 KB, so this lists each of its 2 shapes' top-level fields. Every nested field: [`music.trace@1` in `music.results.md`](music.results.md#musictrace1). The exact JSON Schema: `registry.describe {command: "music.trace@1"}` or `registry --markdown`.

Shape 1 of 2: **`music_trace`** (object). Synchronous result. With job true the reply is {job}; job.get returns this.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `instrument` | string | yes | Voice of the strike. |
| `kind` | string |  | audio for a test key. |
| `seconds` | number | yes | Cursor from note-on. |
| `sample_rate` | number | yes | Render rate. |
| `peak` | number | yes | Output peak. |
| `frames` | integer | yes | Strike length. |
| `cursor` | number | yes | Seconds read. |
| `first` | integer | yes | First row, from 1. |
| `total` | integer | yes | Rows in the path. |
| `stages` | array of object | yes | Inputs to output. Set detail for every operation. |
| `window` | object |  | With window_seconds. |
| `next` | integer |  | Pass as first for the next page. |
| `lines` | object | yes | Source text of the stages, by line number. |
| `lines_omitted` | boolean |  | Some lines exceeded 8192 bytes. |
| `recipe_hash` | string |  | With item. |
| `library_hash` | string |  | With library. |
| `key` | integer |  | With key, the MIDI key. |
| `hold` | number |  | With key, seconds held. |
| `velocity` | number |  | With key, 0..1. |
| `keyboard` | object |  | With key, the voice's response. |
| `pressure` | number |  | With key on a pressure voice, 0..1. |
| `word` | string |  | With key, the word auditioned. |
| `turn` | object |  | With key and word, its turns by control name. |
| `solo` | object |  | With event, the strike traced. |
| `controls_dropped` | array of object |  | After a patch, saved settings the new score cannot use. |
| `midi_lanes` | array of object |  | MIDI only. The owner of each controller lane. |
| `midi_controls` | integer |  | MIDI only. Controller events. |
| `turns` | object |  | Only when a strike turns a knob. |
| `edits` | object |  | With edits=keep, how the player's edits carried. |
| `part` | object |  | With part, the performance read. |
| `fx_hash` | string |  | With fx. Pass as fx_hash. |
| `voice_hash` | string |  | With voice_file. Pass as voice_hash. |
| `warnings` | array of string or object |  | Mix and installed-instrument notices. |

Shape 2 of 2: **`music_job`** (object). With job true. Follow it with job.get for the result.

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `job` | string | yes | Job ID. |
| `warnings` | array of object |  |  |

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready

### Examples

**Hear what set the string ringing** (`empty`)

```json
{
  "source": "play(resonate(saw(pitch)*decay(.03),pitch,1.8,velocity),0,'C3',2)",
  "event": 1,
  "seconds": 0.15
}

```

Result:

```json
"<any>"

```

**Follow a strike into a resonant filter** (`empty`)

```json
{
  "source": "play(lowpass(saw(pitch),850,2),0,'D4',1)",
  "event": 1,
  "seconds": 0.1
}

```

Result:

```json
"<any>"

```

## `music.write@1`

Generate an audio or MIDI item, or another take on a music item.

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. Give track for a new item, new_track true to make its channel too, or item for another take. Earlier takes and their FX stay available. One undo step. Audio uses a stereo float WAV. note() creates editable MIDI and needs a track instrument for playback, or give rack to write for its Notes module. If needed this creates a routed channel in the same undo step. A job may set profile background or extended for larger scores. Check profile_renderable first. The take records its profile and a later write of the item keeps it. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. For a generated MIDI item, edits=keep carries the player's notes and entire changed controller lanes. midi_lanes shows the owner of each lane. Return individual lanes to the program with code_lanes. A conflict stops the operation. The default, leave, keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `source` | string |  |  |  | Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1) |
| `patch` | array |  |  |  | Non-overlapping changes to the original program. Preserve compatible control settings. |
| `patch[].old` | string |  |  |  | Exact text to find once in the original source. |
| `patch[].new` | string |  |  |  | Text to put in its place, empty to delete. |
| `patch[].line` | integer |  | 1.0.. |  | Limit the start to this line, from 1. |
| `patch[].column` | integer |  | 1.0.. |  | With line, pin the start to this byte column, from 1. |
| `expect_hash` | string |  |  |  | The recipe_hash from music.get. Refuse if the saved recipe changed. |
| `edits` | string |  |  |  | Matches `^(keep\|leave)$`. |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  | midi_hash from music.get to guard the current performance |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  | the expected hash of the named program |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  | Guard fx with the hash returned by music.check. |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  | Guard voice_file with the hash from music.check. |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  | part.hash from music.check to guard the selected performance |
| `expect_input_hash` | string |  |  |  | input.range_hash from music.check to guard the selected samples |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `new_track` | boolean |  |  | false | Use a new channel for this performance. |
| `track` | string |  |  |  | a channel for a new performance id, e.g. "tr_1". |
| `name` | string |  |  |  |  |
| `rack` | string |  |  |  | Notes for this Notes module (mo_N), or a rack (rk_N) with one: on its source channel, its rack's channel, or a new channel routed into it. |
| `position` | number |  | 0.0.. |  | Start in quarter beats. |
| `bar` | integer |  | 1.0.. |  | Start bar, from 1. |
| `length` | number |  | ..4096.0 |  | Quarter beats including tails, default 4. |
| `seed` | integer |  | 0.0.. |  | Default 1. |
| `controls` | object |  |  |  | Values by control name. |
| `recall` | boolean |  |  | false | Start from declared defaults and recall only compatible supplied controls. Useful while editing a score with renamed or conditional controls. |
| `profile` | string |  |  |  | Limits for a job (default interactive, or for item the take's saved profile). background allows about 100x the Lua, 20x the render work and 4x the buffer memory. extended also allows items up to 300 s. The take records it and regenerates under it. One of: interactive, background, extended. |
| `job` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `music.*`: invalid program, timing, target or signal Hint: check the source line, controls and the available item span
- `job.cancelled`: a background render was cancelled Hint: run again when ready

### Examples

**Play a bell on a channel** (`song`)

```json
{
  "track": "tr_1",
  "source": "play(sine(pitch)*decay(.15),0,'D5',1)"
}

```

Result:

```json
{
  "item": "it_1",
  "take": "tk_1",
  "source": "md_1",
  "kind": "audio",
  "position": 0.0,
  "length": 4.0
}

```
