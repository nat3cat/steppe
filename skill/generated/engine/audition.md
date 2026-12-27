# `audition` commands

Audition a file or item: play it, stop it, see what is playing.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `audition.get@1`

Whether an audition plays: path, length, position (seconds).



Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{
  "type": "object",
  "title": "audition_status",
  "properties": {
    "playing": {
      "type": "boolean"
    },
    "decoding": {
      "type": "boolean"
    },
    "path": {
      "type": "string"
    },
    "seconds": {
      "type": "number"
    },
    "position": {
      "type": "number"
    },
    "score_beat": {
      "type": "number",
      "description": "Beat in the original score during a music preview, including trims and repeats."
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["playing", "decoding", "path", "seconds", "position"],
  "additionalProperties": false
}

```

### Examples

**Nothing playing** (`empty`)

```json
{}

```

Result:

```json
{
  "playing": false,
  "decoding": false,
  "path": "",
  "seconds": 0.0,
  "position": 0.0
}

```

## `audition.play@1`

Play an audio file once where the project is heard, outside the project.

A WAV, AIFF, FLAC, MP3 or Ogg file plays once, from its start or from start (in seconds) to its end, on the main master's outputs, or on 1 and 2 if it plays to none (a mono file on both, a wider file's first two channels), whether the transport is stopped or playing. It does not pass the project's tracks, masters or meters, and renders and recordings never contain it. A file of any length is read from the disk while it plays; its first two seconds are read before it sounds (decoding: true meanwhile). path: absolute, or a name in the project's media folder. A second call replaces what plays, also to go to another place in the same file; it ends at the file's end, with audition.stop, when the engine stops or another project is opened. A file that cannot be read any more ends it with the event audition.error. Not an undo step, not saved.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `path` | string |  |  |  |  |
| `start` | number |  | 0.0.. |  | Seconds from the file's start (0). |

### Result

```json
{
  "type": "object",
  "title": "audition",
  "properties": {
    "path": {
      "type": "string"
    },
    "seconds": {
      "type": "number"
    },
    "sample_rate": {
      "type": "number"
    },
    "channels": {
      "type": "integer"
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["path", "seconds", "sample_rate", "channels"],
  "additionalProperties": false
}

```

### Errors

- `engine.stopped`: the engine is not running Hint: engine.start first
- `audition.file`: the file is missing, unreadable or not WAV, AIFF, FLAC, MP3 or Ogg Hint: give a WAV, AIFF, FLAC, MP3 or Ogg file: an absolute path, or a name in the project's media folder
- `audition.start`: the file has no audio at the start asked for Hint: give seconds from the start of the file, less than its length

### Examples

**A file in the project's media folder** (`audition_file`)

```json
{
  "path": "tone.wav"
}

```

Result:

```json
{
  "path": "<any>",
  "seconds": 2.0,
  "sample_rate": 48000.0,
  "channels": 2
}

```

**From its last half second** (`audition_file`)

```json
{
  "path": "tone.wav",
  "start": 1.5
}

```

Result:

```json
{
  "path": "<any>",
  "seconds": 2.0,
  "sample_rate": 48000.0,
  "channels": 2
}

```

## `audition.stop@1`

Stop the file audition (fading out over 5 ms); returns its state.

Stopping when nothing plays is not an error. Not an undo step.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{
  "type": "object",
  "title": "audition_status",
  "properties": {
    "playing": {
      "type": "boolean"
    },
    "decoding": {
      "type": "boolean"
    },
    "path": {
      "type": "string"
    },
    "seconds": {
      "type": "number"
    },
    "position": {
      "type": "number"
    },
    "score_beat": {
      "type": "number",
      "description": "Beat in the original score during a music preview, including trims and repeats."
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["playing", "decoding", "path", "seconds", "position"],
  "additionalProperties": false
}

```

### Examples

**Nothing playing** (`engine_running`)

```json
{}

```

Result:

```json
{
  "playing": false,
  "decoding": false,
  "path": "",
  "seconds": 0.0,
  "position": 0.0
}

```
