# `env` commands

Envelopes: automate a mixer or plug-in parameter with points.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `env.add@1`

Automate a parameter: a track's or route's mixer control, or a plugin's.

Target one of track (param volume|pan|mute; width|pan_left|pan_right|pan_boost on channels/busses; playrate only on tr_0), route (volume|pan|mute), group (VCA volume|mute), or fx (a semantic key such as "gain" or "filter1.cutoff", or for other plugins a CLAP id or parameter name; a semantic plugin's parameter named by id or name is stored by its key, its plain points converted to the key's units: converted; host.wet, 0..100 percent, and host.bypass, on at 0.5, are what fx.set sets as wet and bypass), or module (a rack module's knob by key, values in its unit, a choice by its key; module.describe). points: [{beat|bar|seconds, value, shape?, tension?}]; values in the parameter's unit (dB, %, Hz… — text like "800 Hz" works for plugins); shapes linear, square, slow, fast_start, fast_end, bezier. Plugin values move along the parameter's curve (a log cutoff sweeps evenly in pitch). take (param volume|pan|mute): a take envelope, its points in beats from the item's start (it moves with the item), or on a clip's take from the clip's start in beats (MIDI) or seconds (audio); it shapes the take after its take FX (a MIDI take needs an instrument in its take FX). Master playrate points are finite numeric ratios 0.25..4.0; an active nonempty master curve replaces the saved scalar during playback and rendering. Audio sources convert before take FX/live mixing; MIDI and automation follow the same timeline clock. Width and dual pans use -100..100 percent; pan_boost uses 0..1 (on at 0.5), overriding the effective law's boost while the envelope is active and nonempty. With one point the envelope is a level that the control goes on setting; from two on it plays instead of the control.

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `track` | string |  |  |  | Track id, e.g. "tr_1". |
| `module` | string |  |  |  | Rack module id, e.g. "mo_1". |
| `take` | string |  |  |  | Take id, e.g. "tk_1". |
| `group` | string |  |  |  | VCA group id, e.g. "gr_1". |
| `fx` | string |  |  |  | Plugin instance id, e.g. "fx_1". |
| `route` | string |  |  |  | Route id, e.g. "sd_1". |
| `param` | string |  |  |  |  |
| `points` | array |  |  |  |  |
| `points[].beat` | number |  |  |  | Below 0 only on a take: before its item's start. |
| `points[].bar` | integer |  | 1.0..2147483647.0 |  |  |
| `points[].seconds` | number |  |  |  |  |
| `points[].value` | value |  |  |  |  |
| `points[].shape` | string |  |  |  | One of: linear, square, slow, fast_start, fast_end, bezier. |
| `points[].tension` | number |  | -1.0..1.0 |  |  |

### Result

```json
{
  "type": "object",
  "title": "env_add",
  "properties": {
    "env": {
      "type": "string"
    },
    "points": {
      "type": "integer"
    },
    "param": {
      "type": "string",
      "description": "A plug-in parameter's canonical reference: its semantic key or decimal id."
    },
    "param_name": {
      "type": "string",
      "description": "A plug-in parameter's display name."
    },
    "converted": {
      "type": "boolean",
      "description": "True when a semantic plugin's parameter was named by id or name: the points were plain values, stored converted to the key's units (env.list shows those)."
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["env", "points"],
  "additionalProperties": false
}

```

### Examples

**Fade a track out over bar 2** (`song`)

```json
{
  "track": "tr_1",
  "param": "volume",
  "points": [
    {
      "bar": 2,
      "value": 0
    },
    {
      "bar": 3,
      "value": "-60 dB"
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 2
}

```

**Sweep a plugin parameter** (`song_with_fx`)

```json
{
  "fx": "fx_2",
  "param": "gain",
  "points": [
    {
      "beat": 0,
      "value": "-12 dB",
      "shape": "slow"
    },
    {
      "beat": 4,
      "value": 0
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 2,
  "param": "gain",
  "param_name": "<any>"
}

```

**An effect that is heard in bar 2 only** (`song_with_fx`)

```json
{
  "fx": "fx_2",
  "param": "host.bypass",
  "points": [
    {
      "bar": 1,
      "value": true,
      "shape": "square"
    },
    {
      "bar": 2,
      "value": false,
      "shape": "square"
    },
    {
      "bar": 3,
      "value": true
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 3,
  "param": "host.bypass",
  "param_name": "Bypass"
}

```

**Duck a take halfway through its item** (`song_with_audio`)

```json
{
  "take": "tk_1",
  "param": "volume",
  "points": [
    {
      "beat": 0,
      "value": 0
    },
    {
      "beat": 2,
      "value": "-12 dB"
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 2
}

```

**A rack module's knob: a VCA opening over a bar** (`song_with_rack`)

```json
{
  "module": "mo_3",
  "param": "level",
  "points": [
    {
      "beat": 0,
      "value": -40
    },
    {
      "beat": 4,
      "value": 0
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 2
}

```

**Master rate envelope** (`empty`)

```json
{
  "track": "tr_0",
  "param": "playrate",
  "points": [
    {
      "beat": 0,
      "value": 1
    },
    {
      "beat": 4,
      "value": 2
    }
  ]
}

```

Result:

```json
{
  "env": "en_1",
  "points": 2
}

```

## `env.copy@1`

Read stretches of tracks' automation, for env.paste.

stretches: [{track, from, to}] in beats. For each, a piece for every lane of the track, its sends, its racks and its plug-ins, its points counted from the stretch's start. Add to each piece the beat it goes to (at) and pass it to env.paste. env.move does both in one step.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `stretches` | array |  |  |  |  |
| `stretches[].track` | string |  |  |  | Track id, e.g. "tr_1". |
| `stretches[].from` | number |  | 0.0.. |  |  |
| `stretches[].to` | number |  | 0.0.. |  |  |
| `stretches[].keeps` | string |  |  | "beats" | One of: time, beats, beats_position. |

### Result

```json
{
  "type": "object",
  "title": "env_copy_result",
  "properties": {
    "stretches": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "env_pieces",
        "properties": {
          "pieces": {
            "type": "array",
            "items": {
              "type": "object",
              "title": "env_piece",
              "properties": {
                "track": {
                  "type": "string",
                  "pattern": "^tr_[0-9]+$",
                  "description": "Track id, e.g. \"tr_1\"."
                },
                "fx": {
                  "type": "string",
                  "pattern": "^fx_[0-9]+$",
                  "description": "Plugin instance id, e.g. \"fx_1\"."
                },
                "route": {
                  "type": "string",
                  "pattern": "^sd_[0-9]+$",
                  "description": "Route id, e.g. \"sd_1\"."
                },
                "module": {
                  "type": "string",
                  "pattern": "^mo_[0-9]+$",
                  "description": "Module id, e.g. \"mo_1\"."
                },
                "param": {
                  "type": "string"
                },
                "at": {
                  "type": "number",
                  "minimum": 0.0
                },
                "keeps": {
                  "type": "string",
                  "enum": ["time", "beats", "beats_position"],
                  "default": "beats"
                },
                "length": {
                  "type": "number",
                  "exclusiveMinimum": 0.0
                },
                "points": {
                  "type": "array",
                  "items": {
                    "type": "object",
                    "title": "env_piece_point",
                    "properties": {
                      "pos": {
                        "type": "number",
                        "minimum": 0.0
                      },
                      "value": {
                        "type": "number"
                      },
                      "shape": {
                        "type": "string",
                        "enum": ["linear", "square", "slow", "fast_start", "fast_end", "bezier"]
                      },
                      "tension": {
                        "type": "number",
                        "minimum": -1.0,
                        "maximum": 1.0
                      }
                    },
                    "required": ["pos", "value"],
                    "additionalProperties": false
                  }
                },
                "items": {
                  "type": "array",
                  "items": {
                    "type": "object",
                    "title": "env_piece_item",
                    "properties": {
                      "position": {
                        "type": "number",
                        "minimum": 0.0
                      },
                      "length": {
                        "type": "number",
                        "exclusiveMinimum": 0.0
                      },
                      "source_length": {
                        "type": "number",
                        "exclusiveMinimum": 0.0
                      },
                      "loop": {
                        "type": "boolean",
                        "default": true
                      },
                      "baseline": {
                        "type": "number",
                        "default": 0.0
                      },
                      "amplitude": {
                        "type": "number",
                        "default": 1.0
                      },
                      "name": {
                        "type": "string",
                        "default": ""
                      },
                      "points": {
                        "type": "array",
                        "items": {
                          "type": "object",
                          "title": "env_piece_point",
                          "properties": {
                            "pos": {
                              "type": "number",
                              "minimum": 0.0
                            },
                            "value": {
                              "type": "number"
                            },
                            "shape": {
                              "type": "string",
                              "enum": [
                                "linear",
                                "square",
                                "slow",
                                "fast_start",
                                "fast_end",
                                "bezier"
                              ]
                            },
                            "tension": {
                              "type": "number",
                              "minimum": -1.0,
                              "maximum": 1.0
                            }
                          },
                          "required": ["pos", "value"],
                          "additionalProperties": false
                        }
                      }
                    },
                    "required": ["position", "length", "source_length", "points"],
                    "additionalProperties": false
                  },
                  "default": []
                }
              },
              "required": ["param", "length", "points"],
              "additionalProperties": false
            }
          }
        },
        "required": ["pieces"],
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
  "required": ["stretches"],
  "additionalProperties": false
}

```

### Examples

**What bar 1 plays** (`song_with_env`)

```json
{
  "stretches": [
    {
      "track": "tr_1",
      "from": 0,
      "to": 4
    }
  ]
}

```

Result:

```json
{
  "stretches": [
    {
      "pieces": "<any>"
    }
  ]
}

```

## `env.list@1`

List envelopes, all or those of one object.



Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `object` | string |  |  |  | Id of a track, route, take, VCA group, plug-in or module. |

### Result

```json
{
  "type": "object",
  "title": "env_list",
  "properties": {
    "envelopes": {
      "type": "array",
      "items": {
        "type": "object",
        "title": "env_entry",
        "properties": {
          "env": {
            "type": "string"
          },
          "target": {
            "type": "string"
          },
          "param": {
            "type": "string"
          },
          "points": {
            "type": "integer"
          },
          "active": {
            "type": "boolean"
          },
          "visible": {
            "type": "boolean"
          },
          "param_name": {
            "type": "string",
            "description": "A plug-in parameter's display name."
          },
          "mode": {
            "type": "string"
          }
        },
        "required": ["env", "target", "param", "points", "active", "visible", "mode"],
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
  "required": ["envelopes"],
  "additionalProperties": false
}

```

### Examples

**All** (`song_with_env`)

```json
{}

```

Result:

```json
{
  "envelopes": [
    {
      "env": "en_1",
      "target": "fx_2",
      "param": "gain",
      "points": 2,
      "active": true,
      "visible": true,
      "mode": "read",
      "param_name": "<any>"
    }
  ]
}

```

## `env.move@1`

Move or copy a stretch of a track's automation, as items over it move.

stretches: [{track, from, to, at, to_track?}] in beats. What every lane of the track, its sends, its racks and its plug-ins plays between from and to is played at the beat at, in place of what was there; automation items that lie wholly inside go along. The old place keeps the values at its edges and a straight line between them; with copy it stays as it is. Without at the automation is taken away. All stretches are read before the first is laid down. On another track (to_track) only the strip's own lanes go, and sends into a frozen track stay as they are; automation.not_moved counts what stayed. keeps: time holds the points to their seconds instead of their beats where the tempo differs.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `stretches` | array |  |  |  |  |
| `stretches[].track` | string |  |  |  | Track id, e.g. "tr_1". |
| `stretches[].from` | number |  | 0.0.. |  |  |
| `stretches[].to` | number |  | 0.0.. |  |  |
| `stretches[].at` | number |  | 0.0.. |  |  |
| `stretches[].to_track` | string |  |  |  | Track id, e.g. "tr_1". |
| `stretches[].keeps` | string |  |  | "beats" | One of: time, beats, beats_position. |
| `copy` | boolean |  |  | false |  |

### Result

```json
{
  "type": "object",
  "title": "env_move_result",
  "properties": {
    "lanes": {
      "type": "integer",
      "description": "Lanes whose stretches went along."
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["lanes"],
  "additionalProperties": false
}

```

### Errors

- `env.stretch`: the stretch is empty, or to_track has no at Hint: give beats with to after from

### Examples

**What bar 1 plays, eight beats later** (`song_with_env`)

```json
{
  "stretches": [
    {
      "track": "tr_1",
      "from": 0,
      "to": 4,
      "at": 8
    }
  ]
}

```

Result:

```json
{
  "lanes": 1
}

```

## `env.paste@1`

Lay pieces of automation over tracks, sends, racks and plug-ins.

pieces: what env.copy gives, each with the beat at where it begins; points [{pos, value, shape?, tension?}] count from there, over length. A piece replaces what its lane played there; around it the lane plays on. A control without a lane gets one that is at the control's own value outside the piece.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `pieces` | array |  |  |  |  |
| `pieces[].track` | string |  |  |  | Track id, e.g. "tr_1". |
| `pieces[].fx` | string |  |  |  | Plugin instance id, e.g. "fx_1". |
| `pieces[].route` | string |  |  |  | Route id, e.g. "sd_1". |
| `pieces[].module` | string |  |  |  | Module id, e.g. "mo_1". |
| `pieces[].param` | string |  |  |  |  |
| `pieces[].at` | number |  | 0.0.. |  |  |
| `pieces[].keeps` | string |  |  | "beats" | One of: time, beats, beats_position. |
| `pieces[].length` | number |  |  |  |  |
| `pieces[].points` | array |  |  |  |  |
| `pieces[].items` | array |  |  | [] |  |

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

- `env.unknown_value`: the plug-in of a control without an envelope is not there Hint: load the plug-in, or give the control an envelope with env.add first

### Examples

**Duck a track over two beats** (`song`)

```json
{
  "pieces": [
    {
      "track": "tr_1",
      "param": "volume",
      "at": 4,
      "length": 2,
      "points": [
        {
          "pos": 0,
          "value": -12
        },
        {
          "pos": 2,
          "value": -12
        }
      ]
    }
  ]
}

```

Result:

```json
{}

```

## `env.points.set@1`

Replace an envelope's points (all of them, or those in a beat range).

from_beat/to_beat: replace only points with from_beat <= beat < to_beat. On a clip's take or take FX they are in the clip's unit from its start (beats, or seconds on an audio clip).

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `env` | string |  |  |  | Envelope id, e.g. "en_1". |
| `points` | array |  |  |  |  |
| `points[].beat` | number |  |  |  | Below 0 only on a take: before its item's start. |
| `points[].bar` | integer |  | 1.0..2147483647.0 |  |  |
| `points[].seconds` | number |  |  |  |  |
| `points[].value` | value |  |  |  |  |
| `points[].shape` | string |  |  |  | One of: linear, square, slow, fast_start, fast_end, bezier. |
| `points[].tension` | number |  | -1.0..1.0 |  |  |
| `from_beat` | number |  |  |  |  |
| `to_beat` | number |  |  |  |  |

### Result

```json
{
  "type": "object",
  "title": "env_count",
  "properties": {
    "points": {
      "type": "integer"
    },
    "warnings": {
      "type": "array",
      "items": {
        "type": "object"
      }
    }
  },
  "required": ["points"],
  "additionalProperties": false
}

```

### Examples

**Three points** (`song_with_env`)

```json
{
  "env": "en_1",
  "points": [
    {
      "beat": 0,
      "value": -6
    },
    {
      "beat": 2,
      "value": 0,
      "shape": "square"
    },
    {
      "beat": 3,
      "value": "-3 dB"
    }
  ]
}

```

Result:

```json
{
  "points": 3
}

```

## `env.remove@1`

Remove an envelope (the parameter returns to its set value).



Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `env` | string |  |  |  | Envelope id, e.g. "en_1". |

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

**Remove** (`song_with_env`)

```json
{
  "env": "en_1"
}

```

Result:

```json
{}

```

## `env.set@1`

Set an envelope's active flag and mode (read, touch, latch, write).

visible shows or hides the envelope's lane in the arrange view (a hidden envelope still plays while active).

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `env` | string |  |  |  | Envelope id, e.g. "en_1". |
| `active` | boolean |  |  |  |  |
| `visible` | boolean |  |  |  |  |
| `mode` | string |  |  |  | One of: read, touch, latch, write. |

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

**Mute the automation** (`song_with_env`)

```json
{
  "env": "en_1",
  "active": false
}

```

Result:

```json
{}

```
