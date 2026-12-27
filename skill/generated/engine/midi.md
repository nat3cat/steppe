# `midi` commands

MIDI items and ports: edit notes and CCs, inputs and outputs.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `midi.edit@1`

Edit notes, CCs and key pressure. Move, resize, quantize or fit to a chord.

ops run in order and are one undo step. notes: indices into midi.notes' list as it was before this command (every op refers to that list, so later ops are not affected by earlier removals). Beats are from the item's start. add {pitch, start, length, velocity?, channel?, turns?} accepts the turns from midi.notes. turn {notes, knob, amount | delta | clear:true} uses the knob object from midi.notes with knobs:true. Give a signed amount in the knob's units, up to its full range. A delta stops at the range limits. Zero amount clears a turn. clear:true without knob clears every turn on those notes. word {notes, word, fx?, keep_others?} uses a name from midi.words. It resets other knobs in the vocabulary unless keep_others:true. Unrelated knobs stay untouched. set_turns {notes, settings:[{knob,amount}]} applies literal offsets together. Both refuse to merge unisons. The result lists the edited notes at their new indices. If identical notes combine, merged counts the duplicates removed. remove {notes}; move {notes, beats?, semitones?}; resize {notes, length? | length_delta? | start_delta?}; velocity {notes, velocity? and/or velocity_delta?}; quantize {notes? (all), grid (beats, on the project's grid, at the note's place in the item's roll), grid_from? (bar: lines count from each bar's start, so every bar line is one in any metre; song: from beat 0. A clip counts the song's bars from its own start), strength? 0-1, ends?}; cc.set {number, points [{beat, value}], channel?}; cc.clear {number, from?, to?, channel?}. poly_pressure.set {pitch, channel?, points:[{beat, value}]} writes values 0..127 on one key, last point at a tick wins. poly_pressure.clear {pitch, channel?, from?, to?} erases from inclusive to exclusive. Both default to channel 1. A point belongs to the last note of that key that has started by then, one at a note's start to that note. It goes along when an op moves or repitches the note. Scale ops read the context track (key.set, chord.set) at the project beat each note starts, in the order of the ops: transpose_degrees {notes, degrees, key?} moves notes by scale degrees (a pitch outside the scale first goes down to the scale); snap_to_scale {notes? (all), mode? nearest|down|up, key?} moves notes outside the scale to it (nearest: a tie goes down); fit_to_chord {notes? (all), chord?} moves each note to the nearest tone of the chord (a tie goes down; a slash bass counts). key is "Eb major", chord is "Cm7"; given, they replace the context. A note that is looped or shared by another item in a different key or chord is refused with midi.context_varies; none holding is midi.no_key or midi.no_chord. On a clip they read the clip's own context (the key and chords it was written against, clip.set {context}) at the clip beat each note sounds, never the project's. On an item whose take follows (take.set {follow}) they read the take's own context at each note's context beat, and act on the notes as written: the answer says acts_on: "written" when some heard note sounds otherwise (take.bake writes what sounds). Returns the new indices of the notes the ops added or changed (to keep a selection).

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `ops` | array |  |  |  |  |
| `ops[].op` | string |  |  |  | One of: add, remove, move, resize, velocity, turn, word, set_turns, quantize, cc.set, cc.clear, poly_pressure.set, poly_pressure.clear, transpose_degrees, snap_to_scale, fit_to_chord. |
| `ops[].notes` | array |  |  |  |  |
| `ops[].pitch` | integer |  | 0.0..127.0 |  |  |
| `ops[].start` | number |  |  |  |  |
| `ops[].length` | number |  |  |  |  |
| `ops[].velocity` | integer |  | 1.0..127.0 |  |  |
| `ops[].channel` | integer |  | 1.0..16.0 |  |  |
| `ops[].beats` | number |  |  |  |  |
| `ops[].semitones` | integer |  | -127.0..127.0 |  |  |
| `ops[].length_delta` | number |  |  |  |  |
| `ops[].start_delta` | number |  |  |  |  |
| `ops[].velocity_delta` | integer |  | -127.0..127.0 |  |  |
| `ops[].turns` | array |  |  |  |  |
| `ops[].knob` | object |  |  |  |  |
| `ops[].amount` | number |  |  |  |  |
| `ops[].delta` | number |  |  |  |  |
| `ops[].clear` | boolean |  |  |  |  |
| `ops[].word` | string |  |  |  |  |
| `ops[].fx` | string |  |  |  | Player to read for word. Defaults to turn_fx. id, e.g. "fx_1". |
| `ops[].keep_others` | boolean |  |  |  |  |
| `ops[].settings` | array |  |  |  |  |
| `ops[].grid` | number |  |  |  |  |
| `ops[].grid_from` | string |  |  |  | One of: bar, song. |
| `ops[].strength` | number |  | 0.0..1.0 |  |  |
| `ops[].ends` | boolean |  |  |  |  |
| `ops[].number` | integer |  | 0.0..127.0 |  |  |
| `ops[].points` | array |  |  |  |  |
| `ops[].from` | number |  |  |  |  |
| `ops[].to` | number |  |  |  |  |
| `ops[].degrees` | integer |  | -127.0..127.0 |  |  |
| `ops[].mode` | string |  |  |  | One of: nearest, down, up. |
| `ops[].key` | string |  |  |  |  |
| `ops[].chord` | string |  |  |  |  |

### Result

```json
{}

```

### Errors

- `midi.word`: unknown word or player Hint: read midi.words for this item and player
- `midi.word_merge`: a word would merge notes Hint: keep the strikes different or use individual turn operations
- `midi.turn`: invalid knob or offset for these notes Hint: read midi.notes with knobs:true and use a matching knob and signed amount

### Examples

**Add a note and move the first one up an octave** (`song_with_item`)

```json
{
  "item": "it_1",
  "ops": [
    {
      "op": "add",
      "pitch": 64,
      "start": 0.5,
      "length": 0.5
    },
    {
      "op": "move",
      "notes": [0],
      "semitones": 12
    }
  ]
}

```

Result:

```json
{
  "notes": "<any>"
}

```

**Move the first note up two degrees of C major** (`song_with_item`)

```json
{
  "item": "it_1",
  "ops": [
    {
      "op": "transpose_degrees",
      "notes": [0],
      "degrees": 2,
      "key": "C major"
    }
  ]
}

```

Result:

```json
{
  "notes": "<any>"
}

```

## `midi.file@1`

What a MIDI file holds: its tracks, parts, tempos, meters and length.

tracks are all of the file's, with how many notes each has and on which channels; index is item.add's midi_track. parts are what one instrument each plays: the tracks that have notes, or the channels of a file whose notes are all in one track (an MPE file is one part). item.import with midi_parts makes a project track of each. Nothing is imported.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `path` | string |  |  |  |  |

### Result

```json
{
  "type": "object",
  "title": "midi_file",
  "properties": {
    "format": {
      "type": "integer"
    },
    "length": {
      "type": "number",
      "description": "Quarter beats from the file's start."
    },
    "tracks": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "midi_file_track",
        "properties": {
          "index": {
            "type": "integer"
          },
          "name": {
            "type": "string"
          },
          "channels": {
            "type": "array",
            "items": {
              "type": "integer",
              "minimum": 1.0,
              "maximum": 16.0
            }
          },
          "notes": {
            "type": "integer"
          }
        },
        "required": ["index", "name", "channels", "notes"],
        "additionalProperties": false
      }
    },
    "parts": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "midi_file_part",
        "properties": {
          "name": {
            "type": "string"
          },
          "track": {
            "type": "integer"
          },
          "channel": {
            "type": "integer",
            "minimum": 1.0,
            "maximum": 16.0
          },
          "notes": {
            "type": "integer"
          }
        },
        "required": ["name", "track", "notes"],
        "additionalProperties": false
      }
    },
    "tempos": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "midi_file_tempo",
        "properties": {
          "beat": {
            "type": "number",
            "description": "Quarter beats from the file's start."
          },
          "bpm": {
            "type": "number"
          }
        },
        "required": ["beat", "bpm"],
        "additionalProperties": false
      }
    },
    "meters": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "midi_file_meter",
        "properties": {
          "beat": {
            "type": "number",
            "description": "Quarter beats from the file's start."
          },
          "meter": {
            "type": "string"
          }
        },
        "required": ["beat", "meter"],
        "additionalProperties": false
      }
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["format", "length", "tracks", "parts", "tempos", "meters"],
  "additionalProperties": false
}

```

### Errors

- `midi.smf_invalid`: the file is damaged, or of format 2 or SMPTE time Hint: export it as format 0 or 1 with PPQ timing
- `file.*`: the file cannot be read Hint: check the path

### Examples

**A song that comes with several instruments** (`midi_file`)

```json
{
  "path": "band.mid"
}

```

Result:

```json
{
  "format": 1,
  "length": 7,
  "tracks": "<any>",
  "parts": [
    {
      "name": "Bass",
      "track": 1,
      "notes": 2
    },
    {
      "name": "Drums",
      "track": 2,
      "notes": 3
    }
  ],
  "tempos": "<any>",
  "meters": "<any>"
}

```

## `midi.get@1`

Read an item's or clip's MIDI as notation, with its key and chords.

Pitch names follow the key and chord that hold at each note's start (a chord tone by its degree: G# over E, never Ab; none: the default spelling). context lists the key and the chords over the item's span, each from the bar of the item (item_bar, the notation's) and of the project (project_bar) where it starts; the first of each is the one already holding at the item's start. Omitted when the project has no key or chords there. A clip has no place in time: its pitch names follow its own key and chords, and its context is the key and chords it was written against: runs by clip bar (item_bar, no project_bar) and beat from its start, and text, its lead sheet in clip bars (clip.set {context} takes it back). follow (none, key, chords) is a clip's.

Kind: `query`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `sounding` | boolean |  |  | false | Answer what sounds (a following take's notes as they play), in item time, not what is written. A clip is refused: midi.sounding_clip. |
| `from` | number |  |  |  | With sounding: the first song beat; the heard notes of from..to answer, passes as they fall. |
| `to` | number |  |  |  | With sounding: the end song beat. |

### Result

```json
{
  "type": "object",
  "title": "midi_get",
  "properties": {
    "text": {
      "type": "string"
    },
    "ignored_turns": {
      "type": "integer",
      "description": "Notes whose knob turns the notation omits. Read them with midi.notes."
    },
    "context": {
      "type": "object",
      "title": "midi_context",
      "properties": {
        "keys": {
          "type": "array",
          "items": {
            "type": "object",
            "title": "context_run",
            "properties": {
              "item_bar": {
                "type": "integer"
              },
              "project_bar": {
                "type": "integer"
              },
              "beat": {
                "type": "number"
              },
              "what": {
                "type": "string"
              }
            },
            "required": ["item_bar", "what"],
            "additionalProperties": false
          }
        },
        "chords": {
          "type": "array",
          "items": {
            "type": "object",
            "title": "context_run",
            "properties": {
              "item_bar": {
                "type": "integer"
              },
              "project_bar": {
                "type": "integer"
              },
              "beat": {
                "type": "number"
              },
              "what": {
                "type": "string"
              }
            },
            "required": ["item_bar", "what"],
            "additionalProperties": false
          }
        },
        "text": {
          "type": "string"
        }
      },
      "required": ["keys", "chords"],
      "additionalProperties": false
    },
    "follow": {
      "type": "string"
    },
    "take_context": {
      "type": "string"
    },
    "sounding_differs": {
      "type": "integer"
    },
    "differs_by_pass": {
      "type": "boolean"
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["text"],
  "additionalProperties": false
}

```

### Errors

- `midi.sounding_clip`: a clip has no place in time, so what it sounds as is not defined Hint: ask launch.state how it follows, or lay it on the timeline first
- `midi.range_args`: from and to go with sounding Hint: give sounding: true, or leave from and to out

### Examples

**Read the bass line** (`song_with_item`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "text": "<any>"
}

```

**Read what a following take sounds as** (`song_following`)

```json
{
  "item": "it_1",
  "sounding": true
}

```

Result:

```json
{
  "text": "<any>",
  "context": "<any>",
  "follow": "key",
  "take_context": "1: key C major ~:w\n",
  "sounding_differs": 2
}

```

## `midi.inputs.get@1`

Hardware MIDI inputs, timing, settings, loss and startup warnings.

ports contains name, zero-based index (-1 absent), enabled, offset_ms, latency_ms, dropped and structured warnings. A disabled input feeds nothing, the sync chase included; offset_ms moves played and recorded MIDI, not the chase (sync.set has its own offset). Settings are machine preferences keyed by exact port name; they are not project state.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{}

```

### Examples

**No devices** (`empty`)

```json
{}

```

Result:

```json
{
  "ports": []
}

```

## `midi.inputs.set@1`

Change one machine MIDI port's enabled state and timing offset.

port is a unique case-insensitive match to a present or recorded name; settings use its exact spelling. Omitted members keep their values; a record back at every default is removed. offset_ms is signed -1000..1000 milliseconds. Positive offsets delay. Inputs retain the existing channel input mechanism. Machine settings: not an undo step, not saved in the project. Returns the updated ports list.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `port` | string |  |  |  |  |
| `enabled` | boolean |  |  |  |  |
| `offset_ms` | number |  | -1000.0..1000.0 |  |  |

### Result

```json
{}

```

### Examples

**Disable a recorded port** (`midi_ports`)

```json
{
  "port": "Test port",
  "enabled": false
}

```

Result:

```json
{
  "ports": "<any>"
}

```

## `midi.notes@1`

List MIDI notes, CCs and optional finger pressure in item or clip beats.

Notes are in a fixed order (by start, then pitch); midi.edit refers to them by their position in this list. start/length/beat are in beats from the item's start; channel is 1-16 (omitted for 1). pooled: other items share this MIDI, and edits change them too. poly_pressure_count counts polyphonic key pressure points when present. A note with per-strike settings has turns [{knob,amount}]. Ask for knobs to list the current instrument's knob descriptors and saved settings. Errors: midi.sounding_clip (sounding on a clip: what it sounds as depends on where it is launched).

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `knobs` | boolean |  |  | false | Include knobs [{knob:{key,name,min,max},base,fx}] and turn_fx when available. turn_players lists the instruments in playing order for midi.words. turn_warning explains where an unavailable plug-in prevented checking the remaining layers, or that the instrument is in a rack, where notes have no turns. Any turn whose knob is absent stays on the note but is inactive. |
| `poly_pressure` | boolean |  |  | false | Include poly_pressure [{pitch,beat,value,channel?}] for each key. A point affects all sounding notes on this key and channel (default 1). pitch is as written, and sounds where its note does. |
| `sounding` | boolean |  |  | false | Add each note's sounding pitch as `sounds` (a following take's notes as they play; the first pass of a looped item, and differs_by_pass when later passes differ). `pitch` stays the written one. A clip is refused: midi.sounding_clip. |

### Result

```json
{}

```

### Errors

- `midi.sounding_clip`: sounding was asked of a clip Hint: launch.state says how a launched clip follows; lay the clip on the timeline (item.add {clip}) to read what sounds

### Examples

**Notes of a MIDI item** (`song_with_item`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "item": "it_1",
  "ppq": 960,
  "length": "<any>",
  "position": "<any>",
  "notes": "<any>",
  "cc": "<any>"
}

```

**A following take's notes with the pitches they sound as** (`song_following`)

```json
{
  "item": "it_1",
  "sounding": true
}

```

Result:

```json
{
  "item": "it_1",
  "ppq": 960,
  "length": "<any>",
  "position": "<any>",
  "notes": "<any>",
  "cc": "<any>"
}

```

## `midi.outputs.get@1`

Hardware MIDI outputs: settings, clock/MTC, timing, loss, warnings.

ports contains name, zero-based index (-1 absent), enabled, offset_ms, reset_on_stop, latency_ms (audio minus MIDI), dropped (routed MIDI, clock and MTC, and device loss) and structured warnings. lead_ms is the shared lead added to all audio, including monitoring. Clock output: clock, transport, spp, mtc and clock_while_stopped as set; sends, what goes out now; suppressed, what is set but not sent back to the sync master's device; delay_ms (plan latency + latency + offset) and sent, the clock and MTC messages since the engine started. Settings are machine preferences keyed by exact port name; they are not project state.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{}

```

### Examples

**No devices** (`empty`)

```json
{}

```

Result:

```json
{
  "ports": []
}

```

## `midi.outputs.set@1`

Change one MIDI output: enabled, offset, reset, clock, SPP, MTC.

port is a unique case-insensitive match to a present or recorded name; settings use its exact spelling. Omitted members keep their values; a record back at every default is removed. offset_ms is signed -1000..1000 milliseconds. Positive offsets delay. reset_on_stop defaults true. clock sends MIDI clock (24 per quarter note) while playing; transport Start, Continue and Stop; spp Song Position before Continue and on locates; mtc MIDI time code at the project's timecode; clock_while_stopped keeps clocking at the tempo while stopped. Clock and MTC leave with the audio they belong to, after the plan's latency, the output's latency and offset_ms; nothing is sent during a count-in. Applying settings releases disabled/changed output routes. Machine settings: not an undo step, not saved in the project. Returns the updated ports list.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `port` | string |  |  |  |  |
| `enabled` | boolean |  |  |  |  |
| `offset_ms` | number |  | -1000.0..1000.0 |  |  |
| `reset_on_stop` | boolean |  |  |  |  |
| `clock` | boolean |  |  |  |  |
| `transport` | boolean |  |  |  |  |
| `spp` | boolean |  |  |  |  |
| `mtc` | boolean |  |  |  |  |
| `clock_while_stopped` | boolean |  |  |  |  |

### Result

```json
{}

```

### Examples

**Disable a recorded port** (`midi_ports`)

```json
{
  "port": "Test port",
  "enabled": false
}

```

Result:

```json
{
  "ports": "<any>"
}

```

## `midi.preview@1`

Hear selected notes on their own track, optionally trying a word.

Hear selected notes through their take and track, with layers, controllers, faders and automation. Ignores mute gates on that track and incoming MIDI sends. Omits downstream sends and master processing. A clip launches once at beat zero. Without pass, tries passes from zero in order, then notes held over the opening edge if no pass contains the selection. Limit what you hear with from and to in midi.notes beats. The earlier notes in the selection and their controllers still play into this window. Give a word as in midi.edit to try it, or omit word to hear the current turns. play true uses the running device, otherwise returns a preview file. job true renders in the background. Returns peak, seconds, frames, changed note count and any warnings.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `notes` | array |  |  |  | Indices from midi.notes, starting at zero. |
| `word` | string |  |  |  | Try a word from midi.words on the selection. |
| `fx` | string |  |  |  | Layer defining the word. All matching layers hear the turns. id, e.g. "fx_1". |
| `keep_others` | boolean |  |  | false | Keep offsets on vocabulary knobs omitted by this word. |
| `pass` | integer |  | -1.0.. |  | Loop pass from zero, or -1 for notes held across the opening edge. |
| `from` | number |  |  |  | Listen from this item or clip beat, as in midi.notes. |
| `to` | number |  |  |  | Stop before this beat, even during the release. |
| `tail_seconds` | number |  | 0.0..4.0 | 0.6 | Release in song seconds, stopping before the next repetition. |
| `play` | boolean |  |  | false |  |
| `preview` | boolean |  |  | true | MP3 by default. False returns project-rate float WAV. |
| `job` | boolean |  |  | false |  |
| `include_audio` | boolean |  |  |  | Return inline audio. Defaults to true only for synchronous file previews. |

### Result

```json
{}

```

### Errors

- `midi.preview`: the selected passage cannot be played Hint: choose a shorter selection inside the item or clip
- `midi.word_merge`: the trial would merge two notes Hint: keep a different touch or gate on each note
- `midi.stale`: song changed before playback Hint: reread the notes and try again

### Examples

**Hear the first note through the channel and its automation** (`song_with_env`)

```json
{
  "item": "it_1",
  "notes": [0],
  "preview": false,
  "include_audio": false
}

```

Result:

```json
{
  "item": "it_1",
  "track": "tr_1",
  "start_beat": 0.0,
  "pass": 0,
  "notes": 1,
  "changed": 0,
  "frames": "<any>",
  "seconds": "<any>",
  "peak": "<any>",
  "sample_rate": "<any>",
  "path": "<any>",
  "format": "wav",
  "file_sample_rate": "<any>"
}

```

## `midi.words@1`

Read a playing instrument's words and the knobs they change on notes.

Use a name from words with midi.edit op word. Each word lists signed offsets in the player's units. knobs lists the whole vocabulary's knobs. The default player is turn_fx from midi.notes with knobs:true. Choose fx for another layer. A roll without words returns empty words and knobs. If a plug-in on the note path cannot be checked, only earlier layers are available. An instrument in a rack is refused with midi.word, since gates play it. Checks the installed voice in the music sandbox without reading its recording. Does not guess the names of existing gestures from their amounts.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `fx` | string |  |  |  | Choose a layer from midi.notes turn_players. id, e.g. "fx_1". |

### Result

```json
{}

```

### Examples

**Look for gestures on the current instrument** (`song_with_item`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "words": {},
  "knobs": []
}

```

## `midi.write@1`

Replace an item's or clip's MIDI with notation (keeping its place and length).

The item or clip keeps its length: notation longer than it is stored but does not play past its end, and midi.beyond_length warns. Lengthen it first (item.set length, clip.set length), or write the notation to fit. The notes are stored as written: on a take that follows (take.set {follow}) its context and follow stay, so the new notes sound as the context says, and the answer's follows says key or chords. Chord symbols in the text do not change a take's context (take.set does). Notation has no knob turns. Use midi.edit on turned notes. Replacing them with notation requires discard_turns:true.

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `notation` | string |  |  |  |  |
| `discard_turns` | boolean |  |  | false | Allow replacing notes that carry knob turns. |

### Result

```json
{
  "type": "object",
  "title": "midi_write_result",
  "properties": {
    "follows": {
      "type": "string"
    },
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

- `midi.turn`: the original performance contains knob turns Hint: use midi.edit to preserve them, or discard_turns:true to remove them

### Examples

**Rewrite the bass line** (`song_with_item`)

```json
{
  "item": "it_1",
  "notation": "voice bass; 1: C2:e C2:e r:q G1:h"
}

```

Result:

```json
{}

```
