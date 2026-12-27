# `audio` commands

Audio items: quantize hits, detach or reset warping.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `audio.quantize@1`

Quantize detected audio hits together using stretch markers or slices.

Consumes stored source hits. Detect absent/stale hits with take.hits.detect. Aligned items share one timing map; warp mode jointly processes their channels. Slice mode requires unwarped input; strength 0 splits without moving hits. Items that loop share the map of one pass, whose length goes to the grid as well, so that every pass is on it. The grid counts its steps, and the pairs swing moves, from each bar's start, so every bar line is on it in any metre; grid_from song counts from beat 0. A hit that belongs on the items' start is put there, and the audio before it is cut; one that is on the start stays. Of hits nearest to one line the closest goes there; the others, and a hit whose line is at the end or outside the items, move with the audio around them: left has their times in seconds from the start, with a warning audio.hits_left. Clips are quantized from their start at the song's first tempo and metre, and only warped; one that repeats its whole audio stays as many passes long. One that repeats a part of it has the hits of that part quantized, and what it doesn't play keeps its place; a clip or a part that repeats and is no whole number of steps long is warned of (audio.quantize_length).

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  |  |  |
| `grid` | number |  | 0.0009765625..1024.0 |  |  |
| `grid_from` | string |  |  |  | One of: bar, song. |
| `strength` | number |  | 0.0..1.0 | 1.0 |  |
| `swing` | number |  | 0.0..1.0 | 0.0 |  |
| `crossfade` | number |  | 0.0..0.05 | 0.005 |  |
| `mode` | string |  |  | "warp" | One of: warp, slice. |
| `reference` | string |  |  | "" |  |
| `hits` | string |  |  | "reference" | One of: reference, merged. |

### Result

```json
{}

```

### Errors

- `audio.*`: invalid, absent or stale source hits or incompatible items Hint: detect current audio hits; align item spans and use a finer grid or lower strength
- `warp.*`: unsupported map, mode, bundle or preparation budget Hint: use Signalsmith pitch preservation and ordered anchors; include all peers or detach
- `item.locked`: a target item or warp peer is locked Hint: unlock the affected item with item.set
- `take.unknown`: the take no longer exists Hint: choose a current take from take.list

### Examples

**Warp to sixteenths** (`song_with_hits`)

```json
{
  "items": ["it_1"],
  "grid": 0.25
}

```

Result:

```json
"<any>"

```

**Split without moving** (`song_with_hits`)

```json
{
  "items": ["it_1"],
  "grid": 0.25,
  "mode": "slice",
  "strength": 0
}

```

Result:

```json
"<any>"

```

## `audio.recording.detach@1`

Say that the files of these takes were each recorded alone.

Takes each file out of the recording it is linked to, so that it is stretched on its own wherever it is played. The files that stay behind stay together. Clips of one scene that are warped alike are stretched together even so. sources: the files that were taken out.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  | [] | Items or clips, for their active takes. |
| `takes` | array |  |  | [] |  |

### Result

```json
{
  "type": "object",
  "title": "recording_sources",
  "properties": {
    "sources": {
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
  "required": ["sources"],
  "additionalProperties": false
}

```

### Errors

- `audio.*`: invalid, absent or stale source hits or incompatible items Hint: detect current audio hits; align item spans and use a finer grid or lower strength
- `warp.*`: unsupported map, mode, bundle or preparation budget Hint: use Signalsmith pitch preservation and ordered anchors; include all peers or detach
- `item.locked`: a target item or warp peer is locked Hint: unlock the affected item with item.set
- `take.unknown`: the take no longer exists Hint: choose a current take from take.list

### Examples

**A loop that is no microphone of the others** (`song_with_linked_mics`)

```json
{
  "items": ["it_2"]
}

```

Result:

```json
{
  "sources": ["md_2"]
}

```

## `audio.recording.join@1`

Say that the files of these takes were recorded together.

Microphones of one recording are stretched together, at another speed and along stretch markers, so they stay in phase. Steppe knows what it recorded together, and an import finds it out by the sound. This links other files, such as those of an older project. It is a property of the files, so it counts wherever else they are played, and files that one of them is linked to already are linked too. sources: all files of the recording. One file alone is taken only where an older project left it open whether the parts of a take that was cut are stretched as one.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `items` | array |  |  | [] | Items or clips, for their active takes. |
| `takes` | array |  |  | [] |  |

### Result

```json
{
  "type": "object",
  "title": "recording_sources",
  "properties": {
    "sources": {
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
  "required": ["sources"],
  "additionalProperties": false
}

```

### Errors

- `audio.*`: invalid, absent or stale source hits or incompatible items Hint: detect current audio hits; align item spans and use a finer grid or lower strength
- `warp.*`: unsupported map, mode, bundle or preparation budget Hint: use Signalsmith pitch preservation and ordered anchors; include all peers or detach
- `item.locked`: a target item or warp peer is locked Hint: unlock the affected item with item.set
- `take.unknown`: the take no longer exists Hint: choose a current take from take.list

### Examples

**Two microphones of a drum kit** (`song_with_two_mics`)

```json
{
  "items": ["it_1", "it_2"]
}

```

Result:

```json
{
  "sources": ["md_1", "md_2"]
}

```

## `audio.warp.detach@1`

Detach selected items from jointly processed warp bundles.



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

- `audio.*`: invalid, absent or stale source hits or incompatible items Hint: detect current audio hits; align item spans and use a finer grid or lower strength
- `warp.*`: unsupported map, mode, bundle or preparation budget Hint: use Signalsmith pitch preservation and ordered anchors; include all peers or detach
- `item.locked`: a target item or warp peer is locked Hint: unlock the affected item with item.set
- `take.unknown`: the take no longer exists Hint: choose a current take from take.list

### Examples

**Clear warp** (`song_with_audio`)

```json
{
  "items": ["it_1"]
}

```

Result:

```json
{}

```

## `audio.warp.reset@1`

Remove the warping of items or clips while keeping detected hits.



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

- `audio.*`: invalid, absent or stale source hits or incompatible items Hint: detect current audio hits; align item spans and use a finer grid or lower strength
- `warp.*`: unsupported map, mode, bundle or preparation budget Hint: use Signalsmith pitch preservation and ordered anchors; include all peers or detach
- `item.locked`: a target item or warp peer is locked Hint: unlock the affected item with item.set
- `take.unknown`: the take no longer exists Hint: choose a current take from take.list

### Examples

**Clear warp** (`song_with_audio`)

```json
{
  "items": ["it_1"]
}

```

Result:

```json
{}

```
