# `tempo` commands

The tempo map: replace its points.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `tempo.set@1`

Replace the tempo map: points {beat, bpm, ramp?}, the first at beat 0.

ramp: true changes the tempo linearly (in beats) to the next point; otherwise it steps. Items in beats keep their beats and last as long as those do. audio: "stretch" keeps their audio, and clips of whole beats, in time with them, pitch kept; "keep" (default) keeps its speed, so its end is cut or silence follows (warning tempo.audio).

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `points` | array |  |  |  |  |
| `points[].beat` | number |  | 0.0.. |  |  |
| `points[].bpm` | number or string | bpm | 1.0..1000.0 |  | Quantity strings are range-checked by the server. |
| `points[].ramp` | boolean |  |  | false |  |
| `audio` | string |  |  | "keep" | One of: keep, stretch. |

### Result

```json
{
  "type": "object",
  "title": "count",
  "properties": {
    "count": {
      "type": "integer"
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["count"],
  "additionalProperties": false
}

```

### Examples

**Slow down after 8 bars** (`empty`)

```json
{
  "points": [
    {
      "beat": 0,
      "bpm": 120
    },
    {
      "beat": 32,
      "bpm": 100,
      "ramp": false
    }
  ]
}

```

Result:

```json
{
  "count": 2
}

```

**A new tempo, with the audio in time** (`song_with_audio`)

```json
{
  "points": [
    {
      "beat": 0,
      "bpm": 126
    }
  ],
  "audio": "stretch"
}

```

Result:

```json
{
  "count": 1
}

```
