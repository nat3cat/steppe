# `item` commands

Items on tracks: add, import, set, move, split, paste, export.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `item.add@1`

Add an item on a track: notation, a MIDI or audio file, or a clip's copy.

position in beats (quarter notes from the start) or bar (1-based). notation: e.g. "voice bass; 1: C2:q r:q C2:q r:q | F2:h G2:h" — every bar must add up; the item is as long as the written bars unless length (beats) is given. audio_file: a path at the project's sample rate; with the app's copy-imports setting on, the project keeps its own copy in its media folder. It is read before the command returns: for a long one, or the microphones of one recording, use item.import. midi_file: a Standard MIDI File (type 0 or 1, every track merged, channels kept, or only midi_track or midi_channel of it: midi.file lists them); its notes keep their beats and follow the project's tempo (the file's tempo and meter are not applied; a warning says when they differ), and the item is as long as the file unless length is given. clip: a copy of that clip's takes, as long as the clip, its loop and take envelopes converted at the tempo where the item lands; the item is named as the clip is (its active take's name) when the clip has a name. follow (none, key or chords; default: the clip's own) is set on the laid MIDI takes with the clip's context, so the notes sound as the key or chords under the item say, mapped from those they were written against: the notes stay as written, a context edit moves them, take.bake writes the sounding pitches, and notes on channel 10 and clips that cannot follow sound as written. The answer's followed says how they sound, by bar. With none context.mismatch warns when the clip's key, or in the same key its chord, is not the project's under the item. A master holds audio items only (prints, played after its fader); busses hold none.

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `track` | string |  |  |  | Track id, e.g. "tr_1". |
| `position` | number |  | 0.0.. |  | Beats. |
| `bar` | integer |  | 1.0..2147483647.0 |  | Start at this bar (1-based). |
| `length` | number |  |  |  | Beats. |
| `notation` | string |  |  |  |  |
| `audio_file` | string |  |  |  |  |
| `midi_file` | string |  |  |  |  |
| `midi_track` | integer |  | 0.0.. |  | One track of midi_file (midi.file numbers them), not all merged, with the controllers that tracks without notes send to its channels |
| `midi_channel` | integer |  | 1.0..16.0 |  | One channel of midi_file |
| `clip` | string |  |  |  | Lay a copy of this clip's takes here, as long as the clip: one item, or one for each pass of a loop that repeats a part of the content. |
| `follow` | string |  |  |  | How the clip's notes are mapped to the key (or chords) under the item: none, key or chords. Default: the clip's own follow. One of: none, key, chords. |
| `name` | string |  |  |  |  |
| `media` | object |  |  |  | Recorded in history: the audio file as it was imported, which a merge takes instead of what is at the path then. |
| `media.path` | string |  |  |  |  |
| `media.hash` | string |  |  |  |  |
| `media.format` | string |  |  |  |  |
| `media.sample_rate` | number |  | 0.0.. |  |  |
| `media.channels` | integer |  | 0.0.. |  |  |
| `media.frames` | integer |  | 0.0.. |  |  |
| `media.recording` | string |  |  | "" |  |
| `media.prints` | array |  |  | [] |  |
| `midi_data` | string |  |  |  | Recorded in history: the hash of the MIDI file, whose bytes the project keeps for a merge. |

### Result

```json
{
  "type": "object",
  "title": "item_add",
  "properties": {
    "item": {
      "type": "string"
    },
    "take": {
      "type": "string"
    },
    "source": {
      "type": "string"
    },
    "position": {
      "type": "number"
    },
    "length": {
      "type": "number"
    },
    "warnings": {
      "type": "array",
      "items": {
        "anyOf": [
          {
            "type": "string"
          },
          {
            "type": "object"
          }
        ]
      }
    },
    "followed": {
      "type": "object",
      "title": "followed",
      "properties": {
        "mode": {
          "type": "string",
          "enum": ["none", "key", "chords"]
        },
        "regions": {
          "type": "array",
          "items": {
            "type": "object",
            "title": "followed_region",
            "properties": {
              "from_bar": {
                "type": "integer",
                "description": "First project bar of the run."
              },
              "to_bar": {
                "type": "integer",
                "description": "Last project bar of the run (inclusive)."
              },
              "from_key": {
                "type": "string"
              },
              "to_key": {
                "type": "string"
              },
              "by": {
                "type": "string",
                "enum": ["transpose", "degree", "chords", "copy"]
              },
              "interval": {
                "type": "integer",
                "description": "Semitones, for transpose."
              }
            },
            "required": ["from_bar", "to_bar", "by"],
            "additionalProperties": false
          }
        },
        "folded": {
          "type": "integer"
        },
        "copied": {
          "type": "string",
          "enum": ["drums", "audio", "no_key", "no_notes"]
        },
        "mismatch": {
          "type": "object",
          "title": "followed_mismatch",
          "properties": {
            "kind": {
              "type": "string",
              "enum": ["key", "chord"],
              "description": "What differs: the key, or (in the same key) the chord."
            },
            "clip_key": {
              "type": "string",
              "description": "kind key: the clip's key."
            },
            "key": {
              "type": "string",
              "description": "kind key: the project's key there, which differs."
            },
            "clip_chord": {
              "type": "string",
              "description": "kind chord: the chord the clip was written over."
            },
            "chord": {
              "type": "string",
              "description": "kind chord: the project's chord there, which differs."
            },
            "bar": {
              "type": "integer",
              "description": "The first project bar where they differ."
            }
          },
          "required": ["kind", "bar"],
          "additionalProperties": false,
          "description": "Set with the context.mismatch warning: the notes play as written under a key, or in the same key over a chord, that is not the clip's."
        }
      },
      "required": ["mode"],
      "additionalProperties": false
    },
    "items": {
      "type": "array",
      "items": {
        "type": "string"
      },
      "description": "From a clip whose loop repeats a part of the content more than once: all the items it made, in order."
    }
  },
  "required": ["item", "take", "position", "length"],
  "additionalProperties": false
}

```

### Errors

- `notation.*`: the notation does not compile Hint: line:col and a hint in the error
- `item.source`: more than one source, a length with a clip, or a MIDI track or channel without a file Hint: give one of notation, audio_file, midi_file or clip
- `media.changed`: a file is not what media or midi_data says Hint: leave them out, to import what is there
- `item.follow`: follow with a source other than clip Hint: follow applies to a clip's copy: give clip, or leave follow out
- `clip.passes`: a clip repeats a part of its content more often than there may be items Hint: give it a longer loop, or a shorter length, with clip.set
- `track.unknown`: no such track Hint: see track.list
- `track.strip_type`: the track is a buss, or MIDI goes to a master Hint: name a channel; a master takes audio only
- `audio.open`: an audio file cannot be opened Hint: check the path
- `audio.read`: an audio file cannot be read Hint: check that the file is readable
- `audio.decode`: an audio file is damaged Hint: export it again where it was made
- `audio.format`: a file is in no audio format that can be read Hint: convert it to WAV, AIFF, FLAC, MP3 or Ogg Vorbis
- `media.missing`: a file is not there Hint: check the path
- `media.copy`: a file cannot be copied into the project's media folder Hint: check that the folder is writable, with free space
- `midi.smf_invalid`: a MIDI file is damaged, or of format 2 or SMPTE time Hint: export it as format 0 or 1 with PPQ timing
- `midi.track_range`: the MIDI file has no such track Hint: see midi.file for its tracks
- `file.*`: a file cannot be read, or the project's copy of it written Hint: check the path, the permissions and the free space
- `modulation.limit`: the copy's routes would pass the project's route limit Hint: remove routes first (modulation.list), for instance the copied chain's

### Examples

**A bass line at bar 1** (`song`)

```json
{
  "track": "tr_1",
  "bar": 1,
  "notation": "voice bass; 1: C2:q r:q C2:q r:q"
}

```

Result:

```json
{
  "item": "it_1",
  "take": "tk_1",
  "source": "mi_1",
  "position": 0.0,
  "length": 4.0
}

```

## `item.apply-fx@1`

Render an item through its take and track FX into a new audio take.

Renders the heard take alone (other items on the track silent) through its take FX and the track's main chain, before the fader and pan, over the item's span: MIDI becomes audio through the track's instrument. The file goes to the project's media folder. mode take: a new take, heard, beside the old one (MIDI stays a take). mode replace: the new take takes the old one's place. The item's fades and gain still apply when it plays; the track FX still process the result, so bypass or move them if they should not apply twice. It answers when the render is done: for long or many items item.render-fx does this in the background.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `mode` | string |  |  | "take" | Matches `^(take\|replace)$`. |

### Result

```json
{
  "type": "object",
  "title": "item_apply_fx_result",
  "properties": {
    "take": {
      "type": "string"
    },
    "source": {
      "type": "string"
    },
    "path": {
      "type": "string"
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["take", "source", "path"],
  "additionalProperties": false
}

```

### Examples

**MIDI through the instrument, as a new take** (`song_with_fx`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "take": "<any>",
  "source": "<any>",
  "path": "<any>"
}

```

## `item.consolidate@1`

Consolidate selected audio and MIDI per track in a background job.

Partitions by track and active source kind. Audio bakes active takes, item controls, warp and take FX/automation to float WAV; track processing remains live. MIDI items on a track become one item (each item's heard take, gaps empty, overlaps layered); a lone MIDI item with several MIDI takes layers them into one take; other lone MIDI stays unchanged. Select complete linked/warp bundles on matching lanes/groups. One undo step after successful job publication. job.get returns resulting items/files.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  |  |  |

### Result

```json
{}

```

### Errors

- `item.consolidate_stale`: the selection, or what its render read (a route's source, a track it hears), changed Hint: consolidate again once the edits are done
- `modulation.limit`: the consolidated takes' routes would pass the route limit Hint: remove routes first (modulation.list), for instance the copied chain's
- `item.consolidate_*`: invalid material, stale inputs or failed capture Hint: repair the selected sources/layout and retry consolidation
- `item.follow_merge`: merging following MIDI takes would change how a note sounds Hint: take.bake the following takes first, then consolidate
- `item.selection`: selection omits linked peers Hint: select the full group or suspend its edit link
- `warp.peers`: incomplete or invalid warp bundle Hint: select every bundle owner or detach it first

### Examples

**Consolidate the active audio take** (`song_with_audio`)

```json
{
  "items": ["it_1"]
}

```

Result:

```json
{
  "job": "<any>"
}

```

## `item.duplicate@1`

Copy an item and its takes to a new position (default: right after).

track puts the copy on another track. A copy of a locked item is locked as well, so where it goes and how it fades is said here.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `bypass_groups` | boolean |  |  | false |  |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `to` | number |  | 0.0.. |  |  |
| `track` | string |  |  |  | Track id, e.g. "tr_1". |
| `fade_in` | number |  | 0.0.. |  | Seconds, in place of the item's own. |
| `fade_out` | number |  | 0.0.. |  | Seconds, in place of the item's own. |

### Result

```json
{
  "type": "object",
  "title": "item_duplicate_result",
  "properties": {
    "id": {
      "type": "string"
    },
    "linked": {
      "type": "array",
      "items": {
        "type": "string"
      },
      "default": []
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["id"],
  "additionalProperties": false
}

```

### Errors

- `modulation.limit`: the copy's routes would pass the project's route limit Hint: remove routes first (modulation.list), for instance the copied chain's

### Examples

**Repeat** (`song_with_item`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "id": "it_2"
}

```

## `item.explode-takes@1`

Spread an item's takes onto new tracks, or in turn on its track.

In recording order. mode tracks: the first take stays on the item's track and each other take gets a new channel right below it (named after the take) at the same time. mode serial: the takes follow each other on the item's own track, each as long as the item. Every take becomes a one-take item with its FX and envelopes.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `mode` | string |  |  | "tracks" | Matches `^(tracks\|serial)$`. |

### Result

```json
{
  "type": "object",
  "title": "item_explode_takes_result",
  "properties": {
    "items": {
      "type": "array",
      "items": {
        "type": "string"
      }
    },
    "tracks": {
      "type": "array",
      "items": {
        "type": "string"
      }
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["items", "tracks"],
  "additionalProperties": false
}

```

### Errors

- `modulation.cycle`: the move puts a modulated take or FX where its rack hears it Hint: remove the route, or use mode serial

### Examples

**Takes onto tracks** (`song_with_takes`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{
  "items": ["it_1", "<any>", "<any>"],
  "tracks": ["<any>", "<any>"]
}

```

**Takes one after another** (`song_with_takes`)

```json
{
  "item": "it_1",
  "mode": "serial"
}

```

Result:

```json
{
  "items": ["it_1", "<any>", "<any>"],
  "tracks": []
}

```

## `item.export@1`

Write an item's raw audio (WAV) or its MIDI (SMF) to a file.

Exports the active take over the part the item covers (trims and splits respected). Audio: the source's own samples, rate and channels, from the source position at the item's start to the one at its end (playrate, unpreserved pitch and stretch markers decide that span but are not applied; a looping item repeats its source as heard; outside the source is silence). No gain, fades, pan, channel mode, FX or track processing. 16/24-bit PCM WAV sources keep their format; others are 32-bit float. MIDI: what the item plays (loops unrolled, notes ending by its end) from 0, at the source PPQ, with the tempo and meter at the item's start. Relative paths resolve against the work directory; a missing extension is added; existing files are replaced, the project's media never. A clip exports as the items it would make at the start: one period, with its loop as often as it repeats in that. With job:true a long file is written in the background: the answer is {job, status}, and job.get returns the rest.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | Item or clip id, e.g. "it_1" or "cl_1". |
| `path` | string |  |  |  |  |
| `job` | boolean |  |  | false |  |

### Result

```json
{
  "type": "object",
  "title": "item_export_result",
  "properties": {
    "job": {
      "type": "string"
    },
    "status": {
      "type": "string"
    },
    "path": {
      "type": "string"
    },
    "format": {
      "type": "string"
    },
    "sample_format": {
      "type": "string"
    },
    "sample_rate": {
      "type": "number"
    },
    "channels": {
      "type": "integer"
    },
    "frames": {
      "type": "integer"
    },
    "notes": {
      "type": "integer"
    },
    "ignored_turns": {
      "type": "integer",
      "description": "Notes with instrument knob turns that MIDI files cannot store. Render audio to keep their sound."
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

- `item.unknown`: no such item Hint: use an item id from session.describe (items are listed under their tracks)
- `item.export_empty`: an empty take, or no source audio under the item Hint: pick a take with material (take.activate) or move the item onto its audio
- `item.export_source`: the source file cannot be read Hint: restore or relink the source
- `clip.passes`: a clip repeats a part of its content more often than there may be items Hint: give it a longer loop, or a shorter length, with clip.set
- `item.export_path`: no path, or it names the project's media Hint: choose another file
- `item.export_extension`: the extension does not match the item's kind Hint: use .wav for audio items and .mid for MIDI items
- `item.export_space`: the disk has no room for the file Hint: free some disk space, or shorten the item (a long loop repeats its source)

### Examples

**The right half of a split item: one second of its source** (`song_split_audio`)

```json
{
  "item": "it_2",
  "path": "right-half.wav"
}

```

Result:

```json
{
  "path": "<any>",
  "format": "wav",
  "sample_format": "float32",
  "sample_rate": 48000.0,
  "channels": 2,
  "frames": 48000
}

```

**A MIDI item as a Standard MIDI File** (`song_with_item`)

```json
{
  "item": "it_1",
  "path": "bass"
}

```

Result:

```json
{
  "path": "<any>",
  "format": "mid",
  "notes": 2
}

```

## `item.heal@1`

Heal compatible consecutive audio pieces without rendering.

One chain per track, complete linked/warp selection, matching stored audio/take/FX properties and continuous source maps. Accepts touching split pieces and unchanged linear Slice-at-hits overlaps up to 50 ms. Keep all left takes, outer fades and full warp maps; remove interior slice fades. Nonlinear envelope seams that cannot be recovered refuse. Stored FX states must match exactly; no live plugin queries or audio rendering. One undo step.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  |  |  |

### Result

```json
{}

```

### Errors

- `item.heal_fx`: the pieces' take FX, their states or their routes differ Hint: make the chains and routes match (modulation.list {fx}), or consolidate
- `item.heal_*`: selection cannot be restored as a continuous source Hint: select unchanged split pieces or use item.consolidate instead
- `item.selection`: a linked or warp peer is unselected Hint: include every affected peer or suspend the edit link

### Examples

**Heal an audio split** (`song_split_audio`)

```json
{
  "items": ["it_1", "it_2"]
}

```

Result:

```json
{
  "items": ["it_1"]
}

```

## `item.import@1`

Import audio and MIDI files of any length as items, in a background job.

As item.add with audio_file or midi_file for each of `files`, but a worker reads the files, and copies them when the app copies imports. The project can be used and played meanwhile. The first file goes on `track`; every other one, or all without a track, on a new track named after the file. All start at position (beats) or bar. midi_parts: a MIDI file with several parts (midi.file lists them) makes a new track for each instead, named as in the file. midi_tempo: the project takes the tempos and metres of the first MIDI file, which has to start at beat 0. When everything is read the items appear together as one undo step; job.get then has items [{file, track, item, take, source, position, length, part?}] and the warnings. One file that cannot be imported stops them all, and nothing is left behind. Microphones of one recording are found by their sound and linked, so that they stay in phase at another speed: files of one sample rate that are as long to the frame, or say in a broadcast WAV's time reference that they began together, and that hold the same sound at the same time. One of them may be in the project already. recorded_together lists the items of each such recording; audio.recording.detach parts them again, and audio.recording.join links others.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `files` | array |  |  |  |  |
| `track` | string |  |  |  | Track id, e.g. "tr_1". |
| `position` | number |  | 0.0.. |  | Beats. |
| `bar` | integer |  | 1.0..2147483647.0 |  | Start at this bar (1-based). |
| `midi_parts` | boolean |  |  | false |  |
| `midi_tempo` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `track.unknown`: no such track Hint: see track.list
- `track.strip_type`: the track is a buss, or MIDI goes to a master Hint: name a channel, or leave track out
- `media.changed`: a file was written to while it was imported Hint: import it again when it is finished
- `media.write`: the project's copy of a file cannot be read back Hint: check the project's media folder
- `import.tempo`: midi_tempo without a MIDI file, or not from beat 0 Hint: import a MIDI file at the start, or leave midi_tempo out
- `import.stale`: another project or branch was opened meanwhile Hint: import the files again where they belong
- `audio.open`: an audio file cannot be opened Hint: check the path
- `audio.read`: an audio file cannot be read Hint: check that the file is readable
- `audio.decode`: an audio file is damaged Hint: export it again where it was made
- `audio.format`: a file is in no audio format that can be read Hint: convert it to WAV, AIFF, FLAC, MP3 or Ogg Vorbis
- `media.missing`: a file is not there Hint: check the path
- `media.copy`: a file cannot be copied into the project's media folder Hint: check that the folder is writable, with free space
- `midi.smf_invalid`: a MIDI file is damaged, or of format 2 or SMPTE time Hint: export it as format 0 or 1 with PPQ timing
- `midi.track_range`: the MIDI file has no such track Hint: see midi.file for its tracks
- `file.*`: a file cannot be read, or the project's copy of it written Hint: check the path, the permissions and the free space

### Examples

**Two stems from the start, on tracks of their own** (`song`)

```json
{
  "files": ["stems/drums.wav", "stems/bass.wav"]
}

```

Result:

```json
{
  "job": "<any>"
}

```

## `item.mix-to-track@1`

Mix the selected items through their tracks onto a new muted channel.

Background job. Only the given items sound; each plays through its channel in full (take FX, item gain/fades, track FX, automation, fader, pan, console encode), and the sum is decoded by a neutral buss with the project's console decode, as a fresh buss fed by those channels hears it. Sends, parent busses, mute switches and solo are ignored. Span: earliest item start to latest end, no tail. Result: a project-rate stereo float WAV in the media folder on a new muted channel after the last source (under their common parent, else the main master), one item at the span's start. Source items stay. One undo step; job.get returns track, item and file.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  |  |  |

### Result

```json
{}

```

### Errors

- `item.mix_not_channel`: an item is not on a channel Hint: select items on channels only
- `item.mix_empty`: nothing selected plays material Hint: select items with audio or MIDI
- `track.frozen`: an item is on a frozen channel Hint: unfreeze the channel first
- `item.mix_stale`: the selection, or what its mix read (a route's source, a track it hears), changed Hint: mix again once the edits are done
- `item.mix_*`: stale selection, failed render or media Hint: repair and retry the mix

### Examples

**Mix an audio item to a new channel** (`song_with_audio`)

```json
{
  "items": ["it_1"]
}

```

Result:

```json
{
  "job": "<any>"
}

```

## `item.move@1`

Move an item in time (position in beats or bar) and/or to another track.

Automation on the item's takes and their plug-ins goes along. What the track, its sends and its plug-ins play stays where it is: env.move takes that along too.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `bypass_groups` | boolean |  |  | false |  |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `position` | number |  | 0.0.. |  |  |
| `bar` | integer |  | 1.0..2147483647.0 |  |  |
| `track` | string |  |  |  | Track id, e.g. "tr_1". |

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

- `modulation.cycle`: the move puts a modulated take or FX where its rack hears it Hint: remove the route, or choose another track

### Examples

**Two bars later** (`song_with_item`)

```json
{
  "item": "it_1",
  "bar": 3
}

```

Result:

```json
{}

```

## `item.paste@1`

Copy items as they were in a version to tracks and beats.

version: where the items are read (default: now) — a GUI copy or cut remembers the version, so a paste reproduces the items as copied even after they were removed or edited. items: [{item, track, position, fade_in?, fade_out?}] (beats; channels only). Takes, fades, take FX and MIDI are copied; missing audio sources are restored. A paste across branches keeps score inputs by value. Only a matching origin can be refreshed. A changed or unrelated MIDI pool becomes an independent copy.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `version` | integer |  | 1.0.. |  |  |
| `items` | array |  |  |  |  |
| `items[].item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `items[].track` | string |  |  |  | Track id, e.g. "tr_1". |
| `items[].position` | number |  | 0.0.. |  |  |
| `items[].fade_in` | number |  | 0.0.. |  | Seconds, in place of the item's own. |
| `items[].fade_out` | number |  | 0.0.. |  | Seconds, in place of the item's own. |

### Result

```json
{
  "type": "object",
  "title": "item_paste_result",
  "properties": {
    "items": {
      "type": "array",
      "items": {
        "type": "string"
      }
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["items"],
  "additionalProperties": false
}

```

### Errors

- `modulation.limit`: the copy's routes would pass the project's route limit Hint: remove routes first (modulation.list), for instance the copied chain's

### Examples

**Paste after itself** (`song_with_item`)

```json
{
  "items": [
    {
      "item": "it_1",
      "track": "tr_1",
      "position": 16
    }
  ]
}

```

Result:

```json
{
  "items": ["it_2"]
}

```

## `item.remove@1`

Remove an item with its takes (unpooled sources go too).



Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `bypass_groups` | boolean |  |  | false |  |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |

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

### Examples

**Remove** (`song_with_item`)

```json
{
  "item": "it_1"
}

```

Result:

```json
{}

```

## `item.render-fx@1`

Render items through their take and track FX in a background job.

item.apply-fx for any number of items of any length, without waiting for it: each is rendered alone, and all of them change in one undo step when the last is done. delete_fx then removes the main chains of the items' tracks, which the renders went through (with mode replace the old takes' own FX go with them). job.get returns {items: [{item, take, source, path}], warnings}.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  |  |  |
| `takes` | array |  |  | [] | Takes of these items to render in place of the heard ones. |
| `mode` | string |  |  | "take" | Matches `^(take\|replace)$`. |
| `delete_fx` | boolean |  |  | false | Then remove the main chains of the items' tracks. |

### Result

```json
{}

```

### Errors

- `item.render_fx_stale`: the items, or what their render read, changed meanwhile Hint: render them again once the edits are done
- `take.empty`: an item's take has no material Hint: record or import into it first
- `take.unknown`: a take that is not one of the items' Hint: name a take of an item in items
- `item.selection`: an item is named twice Hint: name each item once

### Examples

**Print the bass through its instrument and remove that** (`song_with_fx`)

```json
{
  "items": ["it_1"],
  "mode": "replace",
  "delete_fx": true
}

```

Result:

```json
{
  "job": "<any>"
}

```

## `item.set@1`

Set an item's position, length, playback, fades, name, color, or lock.

Positions and lengths are in beats; fades are in seconds, and MIDI has none. Name is the active take's name. A locked item refuses every edit except {"locked": false}. timebase: what the item follows when the tempo changes — beats (moves and stretches with it), time (stays at its seconds), beats_position (its start follows the beat, its length stays in seconds) or track (inherit); the item keeps its place now.

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `bypass_groups` | boolean |  |  | false |  |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `position` | number |  | 0.0.. |  |  |
| `bar` | integer |  | 1.0..2147483647.0 |  |  |
| `length` | number |  | 0.0.. |  |  |
| `mute` | boolean |  |  |  |  |
| `loop` | boolean |  |  |  |  |
| `locked` | boolean |  |  |  | The arrange view marks locked items. |
| `gain_db` | number or string | dB | -150.0..24.0 |  | On MIDI it scales the velocities, by 10^(dB/20), or the sound of a take with an instrument of its own. Quantity strings are range-checked by the server. |
| `fade_in` | number |  | 0.0.. |  |  |
| `fade_in_shape` | string |  |  |  | One of: linear, slow, fast, slow_fast, fast_slow, cos, exp. |
| `fade_out_shape` | string |  |  |  | One of: linear, slow, fast, slow_fast, fast_slow, cos, exp. |
| `fade_out` | number |  | 0.0.. |  |  |
| `name` | string |  |  |  |  |
| `color` | string |  |  |  |  |
| `timebase` | string |  |  |  | One of: track, time, beats, beats_position. |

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

### Examples

**Lower an item** (`song_with_item`)

```json
{
  "item": "it_1",
  "gain_db": "-3 dB"
}

```

Result:

```json
{}

```

**Keep an item at its time when the tempo changes** (`song_with_item`)

```json
{
  "item": "it_1",
  "timebase": "time"
}

```

Result:

```json
{}

```

## `item.split@1`

Split an item at a beat, optionally at the prior audio zero crossing.

snap defaults to none. zero_crossing searches the active take's prepared playback source up to 100 ms before at, before FX/fades/gain. After channel mode, use the louder stereo channel by window energy (left on ties), never a stereo sum unless MonoMix is selected. Choose the latest exact zero or sign-change sample boundary; never search forward or outside the item. Without a crossing, split at at. MIDI and empty takes refuse zero_crossing; the GUI skips them. Current prepared audio must be available; start the engine and retry after preparation. Linked items use the initiating item's resolved split time. History records that time for replay.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `bypass_groups` | boolean |  |  | false |  |
| `item` | string |  |  |  | Item id, e.g. "it_1" (a clip's id is refused with item.kind). |
| `at` | number |  | 0.0.. |  |  |
| `snap` | string |  |  | "none" | One of: none, zero_crossing. |

### Result

```json
{
  "type": "object",
  "title": "item_split_result",
  "properties": {
    "left": {
      "type": "string"
    },
    "right": {
      "type": "string"
    },
    "linked_left": {
      "type": "array",
      "items": {
        "type": "string"
      },
      "default": []
    },
    "linked_right": {
      "type": "array",
      "items": {
        "type": "string"
      },
      "default": []
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["left", "right"],
  "additionalProperties": false
}

```

### Errors

- `item.split_range`: the cursor is outside the item's interior Hint: choose a beat strictly after the start and before the end
- `item.split_not_audio`: zero_crossing needs an active audio take Hint: use snap none to split MIDI or empty items at the cursor
- `item.split_source_pending`: current source audio is not prepared Hint: start the engine, wait for source preparation and retry
- `item.split_source`: the audio source could not be prepared Hint: relink or repair the audio source and retry
- `modulation.limit`: the copy's routes would pass the project's route limit Hint: remove routes first (modulation.list), for instance the copied chain's

### Examples

**Split halfway** (`song_with_item`)

```json
{
  "item": "it_1",
  "at": 2
}

```

Result:

```json
{
  "left": "it_1",
  "right": "it_2"
}

```

**Split at a prior audio zero crossing** (`song_with_prepared_audio`)

```json
{
  "item": "it_1",
  "at": 2,
  "snap": "zero_crossing"
}

```

Result:

```json
{
  "left": "it_1",
  "right": "it_2"
}

```
