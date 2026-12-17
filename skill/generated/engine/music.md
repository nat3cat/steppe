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
| `expect_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `name` | string |  |  |  | Name for a new drawing. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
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

## `music.automation.commit@1`

Attach verified automation points and their source without running it.



Kind: `edit`. Exposure: `internal`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `drawing` | object |  |  |  |  |
| `drawing.envelope` | string |  |  |  |  |
| `drawing.position` | number |  | 0.0.. |  |  |
| `drawing.length` | number |  |  |  |  |
| `drawing.source_length` | number |  |  |  |  |
| `drawing.loop` | boolean |  |  | true |  |
| `drawing.pool` | integer |  | 0.0.. | 0 |  |
| `drawing.points` | array |  |  | [] |  |
| `drawing.baseline` | number |  |  | 0.0 |  |
| `drawing.amplitude` | number |  |  | 1.0 |  |
| `drawing.name` | string |  |  | "" |  |
| `drawing.music` | object |  |  |  |  |
| `automation_item` | string |  |  |  |  |
| `base_hash` | string |  |  |  |  |
| `cover` | boolean |  |  | false |  |

### Result

```json
{}

```

### Examples

## `music.bring@1`

Install the project's collected instruments in this studio.

Check collected instruments for all branches. Inspect ready and instruments, then use dry_run=false with expect_hash from plan_hash. Installs verified local players and recordings without editing the song. Other plug-ins are listed separately. Check missing_plugins and catalogue_empty as well.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `dry_run` | boolean |  |  | true | Check without writing. Set false with expect_hash to carry out the approved plan. |
| `expect_hash` | string |  |  |  |  |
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

## `music.bring.commit@1`

Relink one installed instrument recording on an existing player.



Kind: `edit`. Exposure: `internal`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `fx` | string |  |  |  |  |
| `plugin` | string |  |  |  |  |
| `from` | string |  |  |  |  |
| `to` | string |  |  |  |  |

### Result

```json
{}

```

### Examples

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
| `expect_hash` | string |  |  |  |  |
| `edits` | string |  |  |  |  |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  |  |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  |  |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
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
| `job` | boolean |  |  | false |  |

### Result

```json
{}

```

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
| `expect_hash` | string |  |  |  |  |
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

## `music.commit@1`

Attach a rendered music take without evaluating its source.



Kind: `edit`. Exposure: `internal`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `track` | string |  |  |  |  |
| `item` | string |  |  |  |  |
| `previous` | string |  |  |  |  |
| `name` | string |  |  |  |  |
| `position` | number |  | 0.0.. |  |  |
| `recipe` | object |  |  |  |  |
| `recipe.language` | string |  |  | "lua/1" |  |
| `recipe.source` | string |  |  |  |  |
| `recipe.seed` | integer |  | 0.0..2147483647.0 | 1 |  |
| `recipe.length` | number |  | ..4096.0 | 4.0 |  |
| `recipe.controls` | array |  |  | [] |  |
| `recipe.origin` | number |  | 0.0..1e+09 | 0.0 |  |
| `recipe.tempo` | array |  |  | [] |  |
| `recipe.input` | object |  |  |  |  |
| `recipe.part` | object |  |  |  |  |
| `recipe.output_hash` | string |  |  |  |  |
| `audio` | object |  |  |  |  |
| `audio.path` | string |  |  |  |  |
| `audio.hash` | string |  |  |  |  |
| `audio.format` | string |  |  |  |  |
| `audio.sample_rate` | number |  | 0.0.. |  |  |
| `audio.channels` | integer |  | 0.0.. |  |  |
| `audio.frames` | integer |  | 0.0.. |  |  |
| `material` | object |  |  |  |  |
| `material.path` | string |  |  |  |  |
| `material.hash` | string |  |  |  |  |
| `material.format` | string |  |  |  |  |
| `material.sample_rate` | number |  | 0.0.. |  |  |
| `material.channels` | integer |  | 0.0.. |  |  |
| `material.frames` | integer |  | 0.0.. |  |  |
| `midi` | object |  |  |  |  |
| `midi.sequence` | object |  |  |  | MIDI item: ppq, length (ticks), notes [[start, length, channel, pitch, velocity, off_velocity, turns?]], optional turns [[knob index, amount]] referring to knobs [{key, name, min, max}], controls [[tick, kind, channel, number, value]], sysex [[tick, "F0 .. F7"]] |
| `midi.pooled` | boolean |  |  | false |  |
| `midi.music_base` | object |  |  |  | MIDI item: ppq, length (ticks), notes [[start, length, channel, pitch, velocity, off_velocity, turns?]], optional turns [[knob index, amount]] referring to knobs [{key, name, min, max}], controls [[tick, kind, channel, number, value]], sysex [[tick, "F0 .. F7"]] |
| `basis_hash` | string |  |  |  |  |
| `played_hash` | string |  |  |  |  |
| `offset` | number |  |  |  |  |
| `anchors` | array |  |  |  |  |
| `processing` | object |  |  |  |  |
| `processing.objects` | array |  |  |  |  |
| `processing.plugins` | array |  |  |  |  |
| `notes_only` | boolean |  |  | false |  |

### Result

```json
{}

```

### Examples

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

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. target source (default) returns checked DSP text. library installs a distinct script without replacing edits. track also adds a new channel with this instrument. fx revises that channel in one undo step. Pass fx and fx_hash from music.check. Patch its current voice or give source with the desired settings. Connected parameters must keep their name, key and range. copy_notes adds editable MIDI on a new track, folding gain into velocity. Each note keeps its knob turns. The channel and notes undo together. The library script stays. Only connected knobs become parameters. The player keeps by_key maps, formant, harmonics, resonate, travel, wrap and stereo signals. A formant band costs 16 nodes per channel. A harmonic series costs 2 plus half its length rounded up. cycle captures weights in the voice. Only sample needs the original recording. Nonzero sample offsets cannot be copied as MIDI. Echo, room and event pans stay in the original score. Track creation requires Script Player. A voice reading sample() reports requires_material. Installation saves the selected interval beside the script and returns its local path in properties.material. A new track stores sample_input in the patch. Pass it as input to borrow the recording independently. file creates a portable instrument at path, including the selected recording when sampled, with no library or project edit. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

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
| `expect_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  |  |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  |  |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `instrument` | string |  |  |  | The voice name. Omit for a single named instrument. |
| `target` | string |  |  | "source" |  |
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

## `music.instrument.commit@1`

Install one recorded instrument revision on its existing FX.



Kind: `edit`. Exposure: `internal`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `fx` | string |  |  |  |  |
| `basis_hash` | string |  |  |  |  |
| `sound` | object |  |  |  |  |
| `sound.plugin` | object |  |  |  |  |
| `sound.pins` | object |  |  | {} |  |
| `sound.label` | string |  |  | "" |  |
| `sound.bypass` | boolean |  |  | false |  |
| `sound.offline` | boolean |  |  | false |  |
| `sound.wet` | number |  | 0.0..100.0 | 100.0 |  |
| `sound.isolation` | string |  |  | "inherit" | One of: inherit, in_process, shared_bridge, dedicated. |
| `sound.oversampling` | integer |  |  | 1 | One of: 1, 2, 4, 8. |
| `sound.parallel` | boolean |  |  | false |  |
| `sound.pdc` | string |  |  | "compensate" | One of: compensate, ignore. |
| `sound.auto_bypass_on_silence` | boolean |  |  | false |  |
| `sound.midi_output` | string |  |  | "replace" | One of: replace, merge. |
| `sound.patch` | object |  |  |  |  |
| `sound.state` | string |  |  |  |  |
| `sound.params` | object |  |  | {} |  |
| `sound.learn` | array |  |  | [] |  |
| `compatible` | array |  |  |  |  |
| `displaced` | array |  |  | [] |  |
| `displaced[].key` | string |  |  |  |  |
| `displaced[].name` | string |  |  |  |  |
| `displaced[].min` | number |  |  |  |  |
| `displaced[].max` | number |  |  |  |  |

### Result

```json
{}

```

### Examples

## `music.library.get@1`

Read editable music source and settings, or just its functions.

The full score excludes the settings header. part functions returns the text before -- @example. The file hash guards a subsequent save. No music runs.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `name` | string |  |  |  | Program name without .lua. |
| `part` | string |  |  | "all" |  |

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
| `expect_hash` | string |  |  |  |  |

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
| `kind` | string |  |  |  |  |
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

## `music.preview@1`

Hear a Lua music score before editing, with inline audio.

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. MP3 at 48 kHz by default. preview false gives project-rate float WAV. Dry by default, with a neutral voice for MIDI. Try one instrument with key and optional word, velocity, pressure and hold, without installing it. With event, try a different word on that strike at its written touch and length. Check word_edit.events before applying word_edit.patch to this score. A chord or repeated bar can change several notes. Otherwise word_edit.reason explains. For one event or key, use tap or without from music.trace to listen inside it. listen_gain_db and dc_removed describe the audition treatment. To hear the arrangement with the proposed take, set mix true and give item, track or new_track. MIDI then needs an instrument on the track. Give env or automation_item to hear a drawing in the mix. No project edits. peak is linear before encoding. include_audio defaults to true except for jobs or play. Preview files go in renders/auditions. With play true, audition the source on the running device instead. Stop with audition.stop or replace with another audition. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. For a generated MIDI item, edits=keep carries the player's notes and entire changed controller lanes. midi_lanes shows the owner of each lane. Return individual lanes to the program with code_lanes. A conflict stops the operation. The default, leave, keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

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
| `expect_hash` | string |  |  |  |  |
| `edits` | string |  |  |  |  |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  |  |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  |  |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `env` | string |  |  |  | An existing lane for a new drawing. id, e.g. "en_1". |
| `automation_item` | string |  |  |  | Regenerate this automation item. id, e.g. "ai_1". |
| `cover` | boolean |  |  | false | Allow an item to mask a varying envelope. Underlying points remain intact. |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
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
| `job` | boolean |  |  | false |  |

### Result

```json
{}

```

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

Pass explicit scores and guards from music.list. Give patch, controls, refresh_part or refresh_input. By default check all rows and inspect ready, before, after and any error in scores. With dry_run=false render and attach every take and drawing together. A stale score, change of output kind, lost adjusted control or MIDI conflict stops the whole edit. MIDI always keeps the player's edits. Earlier takes remain available. For large edits use job=true. A write counts scores still reading an earlier version of a revised item in pending_answers. No automatic updates or links are created.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `scores` | array |  |  |  | Explicit destinations in reply order. Each must occur once. |
| `scores[].item` | string |  |  |  | The generated active take of this item. id, e.g. "it_1". |
| `scores[].automation_item` | string |  |  |  | A generated automation drawing. id, e.g. "ai_1". |
| `scores[].expect_hash` | string |  |  |  |  |
| `scores[].expect_midi_hash` | string |  |  |  |  |
| `scores[].expect_input_hash` | string |  |  |  |  |
| `scores[].expect_part_hash` | string |  |  |  |  |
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
| `expect_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  |  |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  |  |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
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

```json
{}

```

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

A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and optionally length (quarter beats, default 4), seed, controls by name and bar or position. Use library instead of source to copy a saved program and recall compatible settings, with explicit arguments taking priority. Or give item for its active music take. The full saved period uses the current tempo and harmony at the source origin, before trimming and looping. With unchanged source, controls override the saved values. New source starts from its own defaults. For long scores set job true and follow the job id with job.get. Give track for a new item, new_track true to make its channel too, or item for another take. Earlier takes and their FX stay available. One undo step. Audio uses a stereo float WAV. note() creates editable MIDI and needs a track instrument for playback. Use part with a MIDI item to read its played notes and pedal lengths via part(). A write saves those notes. Omit part to use that copy, or select the item again to update it. This works alongside an audio input. For small revisions use patch, an array of {old,new} replacements against the original text. Give line and optional byte column to disambiguate a match. An item patch keeps compatible settings the player changed. Guard it with expect_hash from music.get's recipe_hash. For a generated MIDI item, edits=keep carries the player's notes and entire changed controller lanes. midi_lanes shows the owner of each lane. Return individual lanes to the program with code_lanes. A conflict stops the operation. The default, leave, keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash. Read a portable .instrument with voice_file. Check with include_source to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file for its recording and guard the file with voice_hash. Or give fx to read a generated instrument on a track with its current settings. Use fx_hash to guard a later request against changes.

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
| `expect_hash` | string |  |  |  |  |
| `edits` | string |  |  |  |  |
| `code_lanes` | array |  |  |  | With edits=keep, use the program's version of these MIDI lanes. Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal. |
| `expect_midi_hash` | string |  |  |  |  |
| `library` | string |  |  |  | A saved program name instead of source. Choose material with input. |
| `library_hash` | string |  |  |  |  |
| `fx` | string |  |  |  | A music instrument on a track. Read its independent voice, current knob values, keyboard response and recording. id, e.g. "fx_1". |
| `fx_hash` | string |  |  |  |  |
| `voice_file` | string |  |  |  | Absolute path to a portable .instrument file. Reads the independent voice and its sample. Explicit source or input overrides either. |
| `voice_hash` | string |  |  |  |  |
| `item` | string |  |  |  | an item with music on its active take id, e.g. "it_1". |
| `part` | string |  |  |  | MIDI item to read with part() and part_controls(). A fresh item supplies the default placement for a new score. Omit to keep the saved notes, give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse. |
| `expect_part_hash` | string |  |  |  |  |
| `expect_input_hash` | string |  |  |  |  |
| `input` | string |  |  |  | Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep the saved input. Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. A score or instrument can borrow an installed sample with input.selector from music.check or sample_input from music.instrument. |
| `new_track` | boolean |  |  | false | Use a new channel for this performance. |
| `track` | string |  |  |  | a channel for a new performance id, e.g. "tr_1". |
| `name` | string |  |  |  |  |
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
