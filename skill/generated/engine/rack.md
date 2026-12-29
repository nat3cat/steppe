# `rack` commands

Modular racks on channels: add, arrange, patch, levels, presets.

Generated from the command registry; `index.md` lists the groups.

Successful replies may include `warnings`: command warnings followed by bus diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed word for the cause, where the code names its causes. Paths are retained as supplied by the decoder or handler. Batch steps carry their own warnings in `results[i].warnings`. A non-object result with bus warnings is `{result: <value>, warnings: [...]}`. Replies without bus warnings keep their original shape.

In an argument table, a member of an object argument is listed under it as `argument.member` (`argument[].member` for a list of objects).

## `rack.add@1`

Create a modular rack with an Out module.

A rack is a patching space homed on a channel (track, or a new channel named after name). It starts with an Out module, replacing the channel's previous audio, MIDI or rack input: what the patch sends to Out plays on the channel, before its inserts and console stage. The channel's MIDI items play into Notes modules. Add modules with module.add and connect them with cable.add. Cables wait where a plug-in with latency makes one way through the patch longer than another, so parallel paths stay in time (align, on unless false).

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `track` | string |  |  |  | Matches `^tr_[0-9]+$`. |
| `name` | string |  |  |  |  |
| `align` | boolean |  |  |  | Keep parallel paths in time where plug-ins have latency |

### Result

```json
{}

```

### Errors

- `rack.home`: a rack lives on a channel Hint: give a channel's id
- `rack.limit`: too many racks Hint: remove a rack first

### Examples

**A rack on the bass channel** (`song`)

```json
{
  "track": "tr_1"
}

```

Result:

```json
{
  "rack": "rk_1",
  "track": "tr_1",
  "out": "mo_1"
}

```

**A rack on a new channel** (`song`)

```json
{
  "name": "Drones"
}

```

Result:

```json
{
  "rack": "rk_1",
  "track": "tr_2",
  "out": "mo_1"
}

```

## `rack.arrange@1`

Lay out a rack's modules by signal flow.

Moves the modules (default all the rack's) as rack.patch lays out new ones: left to right by signal flow along their cables, ordered within columns so cables cross less, wrapped to about a window's shape. From x, y (default the modules' top-left corner). One undo step; returns the new places.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `modules` | array |  |  |  |  |
| `x` | number |  | -1e+06..1e+06 |  |  |
| `y` | number |  | -1e+06..1e+06 |  |  |

### Result

```json
{}

```

### Errors

- `rack.module`: a module that is not in the rack Hint: name modules of this rack

### Examples

**Tidy up a rack** (`song_with_rack`)

```json
{
  "rack": "rk_1"
}

```

Result:

```json
{
  "modules": {
    "mo_1": {
      "x": 328,
      "y": 138
    },
    "mo_2": {
      "x": 40,
      "y": 40
    },
    "mo_3": {
      "x": 184,
      "y": 92
    }
  }
}

```

## `rack.capture@1`

Record a rack's notes as a MIDI item, or a port's samples as an audio item.

Renders the project offline from from_beat (default 0) for beats (default 16, at most 1024) and writes the notes that the pitch and gate outputs ("mo_N.<output>", poly: a note per voice) play as a MIDI item on track at at (default from_beat): a gate's rise starts a note at the pitch then (round(60 + 12 x pitch)), its fall ends it. velocity: an output (0..1) read at each rise; default 96. quantize: a grid in beats (0.25 = sixteenths) for starts and lengths. Or port (instead of pitch and gate): any output, audio or CV, recorded sample for sample at the project rate, as heard at unity playrate (a poly cable's voices summed) into a mono 32-bit float WAV and an audio item placed on the sample grid, ready for music input and buffer.input; at most 12000000 frames. notes: notation the rack's Notes modules play, as rack.probe takes it. The rack is not changed; edit the notes with midi.edit, or play them through any instrument. async:true returns {job}; rendering uses a snapshot, cancellation leaves the project unchanged, and completion adds one undo step. A changed rack graph or automation, destination type/frozen state or overlapping items, timing, or project fails with rack.capture_stale; submit again. Destination fader moves and unrelated item edits are allowed. Notes MIDI and incoming In routes are snapshotted. link:true (notes or port) keeps the take linked to the rack: rack.capture.links says when the rack or what it hears changed (stale) or the notes or samples were edited, rack.capture.refresh renders it again into the same take in one undo step, and rack.capture.detach keeps the take and drops the link.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `async` | boolean |  |  | false |  |
| `link` | boolean |  |  | false | Keep the take, MIDI or audio, linked to the rack. |
| `rack` | string |  |  |  | Rack id |
| `pitch` | string |  |  |  | an output port |
| `gate` | string |  |  |  | an output port |
| `port` | string |  |  |  | an output port |
| `velocity` | string |  |  |  | an output port |
| `track` | string |  |  |  | Track id |
| `beats` | number |  | 0.25..1024.0 |  |  |
| `from_beat` | number |  | 0.0.. |  |  |
| `at` | number |  | 0.0.. |  |  |
| `quantize` | number |  | 0.015625..4.0 |  |  |
| `notes` | string |  |  |  |  |
| `name` | string |  |  |  |  |

### Result

```json
{}

```

### Errors

- `rack.unknown`: no such rack Hint: rack.list
- `rack.port`: not an output of a module in the rack Hint: rack.get lists them
- `rack.capture`: the render is too long Hint: capture at most 600 seconds
- `rack.capture_ports`: neither port nor pitch and gate, or both Hint: give port alone, or pitch and gate
- `rack.capture_size`: a port capture over 12000000 frames Hint: capture fewer beats, in several parts
- `media.write`: the capture's file could not be written Hint: make the project's media folder writable
- `rack.capture_stale`: capture target changed during rendering Hint: submit rack.capture again for the current rack, track and position

### Examples

**Print a chord the rack plays to a MIDI item on the second track** (`song_with_rack_preset`)

```json
{
  "rack": "rk_1",
  "pitch": "mo_2.pitch",
  "gate": "mo_2.gate",
  "track": "tr_2",
  "beats": 4,
  "notes": "voice v; 1: [C4 E4 G4]:h r:h"
}

```

Result:

```json
{
  "item": "<any>",
  "take": "<any>",
  "source": "<any>",
  "position": 0.0,
  "length": 4.0,
  "notes": 3,
  "voices": 3
}

```

**Record the rack's Out signal as an audio item for buffer.input** (`song_with_rack_preset`)

```json
{
  "rack": "rk_1",
  "port": "mo_2.gate",
  "track": "tr_2",
  "beats": 4,
  "notes": "voice v; 1: C4:h r:h"
}

```

Result:

```json
{
  "item": "<any>",
  "take": "<any>",
  "source": "<any>",
  "position": 0.0,
  "length": "<any>",
  "signal": "gate",
  "frames": "<any>",
  "sample_rate": "<any>",
  "channels": 1,
  "peak": 1.0
}

```

## `rack.capture.detach@1`

Keep a linked take as it is and drop its rack capture link.

Drops the rack capture link of the item's active take (or take): its notes or samples stay as they are, the take no longer reads stale or edited, and refresh no longer applies. One undo step.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | The item whose active take is linked. |
| `take` | string |  |  |  | The linked take. |

### Result

```json
{}

```

### Errors

- `rack.capture_missing`: the take has no rack capture link Hint: rack.capture.links lists them

### Examples

**Keep the notes, forget the rack** (`song_with_rack_link`)

```json
{
  "item": "it_1"
}

```

Result:

```json
"<any>"

```

## `rack.capture.links@1`

List takes linked to a rack capture: stale, edited or current.

Lists the takes rack.capture {link:true} wrote that still keep the link, in arrangement order, then clip takes. status: current; stale when the rack (modules, plug-ins, cables), their automation, the timing map or master playrate, or what the rack hears in the window (its Notes tracks' items and routes into it) changed since the capture (changed names which); edited when the notes (kind midi) or the samples (kind audio, a port capture) are not the ones it wrote; missing when the rack or a port is gone. consumers lists what plays or reads the take: scores whose part or input came from its item (with their status), Notes modules playing its track, and routes carrying it into a rack. Nothing renders. state_hash guards rack.capture.refresh.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Only the takes linked to this rack (gone or not). |
| `track` | string |  |  |  | Only items on this track. |

### Result

```json
{}

```

### Examples

**List the takes a rack's captures wrote** (`song_with_rack_link`)

```json
{
  "rack": "rk_1"
}

```

Result:

```json
{
  "links": [
    {
      "take": "tk_1",
      "item": "it_1",
      "track": "tr_1",
      "position": 8.0,
      "active": true,
      "name": "<any>",
      "rack": "rk_1",
      "kind": "midi",
      "ports": {
        "pitch": "mo_2.pitch",
        "gate": "mo_2.gate"
      },
      "from_beat": 0.0,
      "beats": 2.0,
      "notes": "voice v; 1: C4:q E4:q r:h",
      "status": "current",
      "stale": false,
      "edited": false,
      "changed": [],
      "state_hash": "<any>",
      "consumers": [
        {
          "via": "notes",
          "rack": "rk_1",
          "module": "mo_2"
        }
      ]
    }
  ]
}

```

## `rack.capture.refresh@1`

Render a linked rack capture again into the same take.

Renders the take's rack capture again with the arguments it was captured with (the item's active take, or take) and replaces its notes (midi) or its samples (audio: a new WAV in the media folder, the old file kept for undo) in one undo step; the item keeps its place and length, and the take keeps its link, now current. Refused with rack.capture_edited when the take's notes or samples were changed since (discard_edits:true replaces them; rack.capture.detach keeps them), rack.capture_broken when the rack or a port is gone, and rack.capture_stale when expect_hash (a state_hash from rack.capture.links) no longer matches or the state changes before an async render completes. The take's own item never plays into the render. Nothing refreshes by itself. async:true returns {job}, as rack.capture does; a synchronous refresh joins a batch or script, and its file is removed if that rolls back.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `item` | string |  |  |  | The item whose active take is linked. |
| `take` | string |  |  |  | The linked take. |
| `discard_edits` | boolean |  |  | false | Replace notes or samples changed since the capture. |
| `expect_hash` | string |  |  |  | A state_hash from rack.capture.links. |
| `async` | boolean |  |  | false |  |

### Result

```json
{}

```

### Errors

- `rack.capture_missing`: the take has no rack capture link Hint: rack.capture.links lists them
- `rack.capture_edited`: the notes or samples changed since the capture Hint: rack.capture.detach keeps them; discard_edits:true replaces them
- `rack.capture_broken`: the rack or a port of the link is gone Hint: rack.capture.detach keeps the notes
- `rack.capture_unsupported`: a capture kind this build cannot render Hint: rack.capture.detach
- `media.write`: an audio refresh's file could not be written Hint: make the project's media folder writable
- `rack.capture_stale`: the link's state changed Hint: read the links again

### Examples

**Render a linked capture again** (`song_with_rack_link`)

```json
{
  "item": "it_1",
  "discard_edits": false
}

```

Result:

```json
"<any>"

```

## `rack.get@1`

Inspect a rack graph. Trace signal paths upstream, downstream or in feedback.

Brief lists modules, changed knobs, cables, output routes, latency and problems. Full adds port and knob keys and may probe cold plugins. Otherwise unknown latency is null. Graph omits layout and keys modules by alias, with id for edits. Cables are keyed by ID as [from,to,amount?]. Ends use alias.key or alias.@key for plugin parameters. Aliases are local to this snapshot. The feedback array lists previous-frame cable IDs. In any view, module traces wired paths including modulation. The default (both) walks each direction separately. Feedback selects the module's whole loop group. focus.truncated reports cables omitted by depth. Output lists (outs, note_outs, mod_outs) follow the selection. latency_samples covers the whole rack; latent modules include latency_samples (and output_latencies when ports differ) and Align modules include applied_samples. For measured activity see rack.probe.

Kind: `query`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `detail` | string |  |  |  | Matches `^(brief\|full\|graph)$`. |
| `module` | string |  |  |  | Matches `^mo_[0-9]+$`. |
| `direction` | string |  |  |  | Requires module. Choose upstream, downstream, both (default) or feedback. |
| `depth` | integer |  | 1.0.. |  | Maximum cable hops from module. Omit for all. Excludes feedback mode. |
| `port` | string |  |  |  | First hop only, by port or knob key (without @). Excludes feedback mode. |

### Result

```json
{}

```

### Errors

- `module.unknown`: no such module Hint: get the rack without a focus
- `rack.focus`: invalid signal path options Hint: give a module in this rack
- `rack.port`: unknown port or knob Hint: inspect detail full

### Examples

**What the rack holds** (`song_with_rack`)

```json
{
  "rack": "rk_1"
}

```

Result:

```json
{
  "rack": "rk_1",
  "name": "Bass",
  "track": "tr_1",
  "align": true,
  "modules": "<any>",
  "cables": [
    {
      "cable": "cb_1",
      "from": "mo_3.out",
      "to": "mo_1.l",
      "feedback": false
    }
  ],
  "outs": "<any>",
  "latency_samples": 0,
  "note_outs": [],
  "mod_outs": [],
  "problems": []
}

```

**Trace the signal entering the left Out** (`song_with_rack`)

```json
{
  "rack": "rk_1",
  "detail": "graph",
  "module": "mo_1",
  "port": "l",
  "direction": "upstream",
  "depth": 2
}

```

Result:

```json
{
  "rack": "rk_1",
  "name": "Bass",
  "track": "tr_1",
  "align": true,
  "focus": {
    "module": "mo_1",
    "direction": "upstream",
    "truncated": false,
    "port": "l",
    "depth": 2
  },
  "feedback": [],
  "modules": {
    "out_1": {
      "id": "mo_1",
      "type": "out"
    },
    "vca": {
      "id": "mo_3",
      "type": "vca"
    }
  },
  "cables": {
    "cb_1": ["vca.out", "out_1.l"]
  },
  "outs": [
    {
      "module": "mo_1",
      "label": "Out 1",
      "channels": ["tr_1"],
      "latency_samples": 0
    }
  ],
  "latency_samples": 0,
  "note_outs": [],
  "mod_outs": [],
  "problems": []
}

```

## `rack.levels@1`

Read every module output's linear peak, without subscribing to telemetry.

Returns {modules: {mo_N: {port: level}}}. Each level is the maximum absolute sample across all channels in the latest processed rack block (at most 32 frames), including unconnected outputs. Levels may exceed 1. Stopped, silent or uninstantiated modules read zero; unavailable types have no known ports. Anticipative levels can lead the heard audio.

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |

### Result

```json
{}

```

### Errors

- `rack.unknown`: no such rack Hint: use a rack.list id

### Examples

**Read output peaks while stopped** (`song_with_rack`)

```json
{
  "rack": "rk_1"
}

```

Result:

```json
{
  "modules": {
    "mo_1": {},
    "mo_2": {
      "pitch": 0.0,
      "gate": 0.0,
      "velocity": 0.0,
      "pressure": 0.0,
      "retrigger": 0.0,
      "modwheel": 0.0,
      "bend": 0.0
    },
    "mo_3": {
      "out": 0.0,
      "rest": 0.0,
      "factor": 0.0
    }
  }
}

```

## `rack.list@1`

List modular racks, their home channels, module counts and outputs.

Each Out lists the channels it is the input of (channels) and, when it has any, its rack sends to busses and masters (sends: {route, to}).

Kind: `query`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |

### Result

```json
{}

```

### Examples

**One rack** (`song_with_rack`)

```json
{}

```

Result:

```json
{
  "racks": [
    {
      "rack": "rk_1",
      "name": "Bass",
      "track": "tr_1",
      "modules": 3,
      "cables": 1,
      "outs": [
        {
          "module": "mo_1",
          "label": "Out 1",
          "channels": ["tr_1"]
        }
      ]
    }
  ]
}

```

## `rack.paste@1`

Paste the module clipboard with its plug-in settings as one undo step.

Place the clip's top-left at x/y; omitted coordinates use free space right of existing modules. No routes are copied, and of the automation only the envelopes that carry a cable into a plug-in's parameter (envelopes).

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `x` | number |  | -1e+06..1e+06 |  |  |
| `y` | number |  | -1e+06..1e+06 |  |  |

### Result

```json
{}

```

### Errors

- `rack.unknown`: no such destination rack Hint: use rack.list
- `rack.clip_empty`: no modules have been copied Hint: call module.copy first
- `rack.unknown_type`: a copied module type is unavailable Hint: restore the module type
- `chain.plugin_missing`: a copied plug-in is unavailable Hint: install the copied plug-in
- `track.unknown`: a copied Notes source was removed Hint: restore the source track or copy again
- `rack.limit`: the destination would exceed its limits Hint: remove modules or paste into another rack
- `rack.position`: the clip extends beyond the coordinate range Hint: choose a position closer to the origin
- `modulation.cycle`: a pasted Notes module would hear a MIDI send from what the rack modulates Hint: remove the modulation route (modulation.remove) or the MIDI send the Notes module would hear, or paste into another rack

### Examples

**Paste the copied VCA and Out** (`song_with_rack_clip`)

```json
{
  "rack": "rk_1",
  "x": 500,
  "y": 40
}

```

Result:

```json
{
  "modules": ["mo_4", "mo_5"],
  "cables": ["cb_2"]
}

```

## `rack.patch@1`

Build a modular rack patch with named modules and cables in one edit.

modules: {name: {type | plugin, params?, preset?, label?, x?, y?, source?, device?}} as module.add takes them; a name is lower-case letters, digits and '_'. cables: [{from, to, amount?, color?}] or [from, to, amount?], an end "name.port" or "name.knob" (a plugin module's knob is its plug-in's: "synth.cutoff"), or an existing module's "mo_N.port" (the rack's Out from rack.add). Modules without x, y are laid out left to right by signal flow from x, y (default right of the rack's modules), as rack.arrange does. A name labels its module unless label is given: "kick" is Kick, "vco2" is VCO 2, a type's own key ("vco") none. Everything is checked as module.add and cable.add check it; one error changes nothing. Returns the ids by name, and envelopes, those cable.add made.

Kind: `edit`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `modules` | value |  |  |  |  |
| `cables` | array |  |  |  |  |
| `x` | number |  | -1e+06..1e+06 |  |  |
| `y` | number |  | -1e+06..1e+06 |  |  |

### Result

```json
{}

```

### Errors

- `rack.patch`: a name, an end or a field the patch cannot use Hint: names: lower-case letters, digits and '_'; ends: name.port
- `modulation.cycle`: a Notes module of the patch would hear a MIDI send from what the rack modulates Hint: refused as module.add refuses, at the module's entry (/modules/<name>/source or /modules/<name>/rack): remove the modulation route first (modulation.remove), or give the Notes module another source

### Examples

**A tremolo into the Out** (`song_with_rack`)

```json
{
  "rack": "rk_1",
  "modules": {
    "osc": {
      "type": "vco"
    },
    "lfo": {
      "type": "lfo",
      "params": {
        "rate": 5
      }
    },
    "amp": {
      "type": "vca"
    }
  },
  "cables": [
    ["osc.saw", "amp.in"],
    ["lfo.out", "amp.level", 6],
    {
      "from": "amp.out",
      "to": "mo_1.l"
    }
  ]
}

```

Result:

```json
{
  "modules": {
    "osc": "mo_4",
    "lfo": "mo_5",
    "amp": "mo_6"
  },
  "cables": ["cb_2", "cb_3", "cb_4"]
}

```

## `rack.preset.delete@1`

Delete a saved rack preset.



Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `name` | string |  |  |  |  |

### Result

```json
{}

```

### Errors

- `rack.preset`: no saved preset of that name Hint: rack.preset.list
- `rack.preset_factory`: a factory patch cannot be deleted Hint: save your own version under its name instead

### Examples

**Delete a preset** (`song_with_rack_preset`)

```json
{
  "name": "Gated VCA"
}

```

Result:

```json
{
  "path": "<any>"
}

```

## `rack.preset.list@1`

List rack presets, saved and factory: names and contents.

query: a part of the name or description. factory: true lists only the factory patches that ship with the app, false only the saved ones (default both). Each preset: name, path (a saved one's) or factory: true, description, its module and cable counts and its module types. A saved preset hides a factory patch of its name. Files that are not rack presets are skipped with a warning (warnings).

Kind: `query`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `query` | string |  |  |  |  |
| `factory` | boolean |  |  |  |  |

### Result

```json
{}

```

### Examples

**The saved presets** (`song_with_rack_preset`)

```json
{
  "factory": false
}

```

Result:

```json
{
  "presets": [
    {
      "name": "Gated VCA",
      "path": "<any>",
      "modules": 3,
      "cables": 1,
      "types": [
        "com.suppleaudio.rack.notes",
        "com.suppleaudio.rack.out",
        "com.suppleaudio.rack.vca"
      ]
    }
  ]
}

```

**A factory patch** (`song_with_rack`)

```json
{
  "query": "Ink Wash",
  "factory": true
}

```

Result:

```json
{
  "presets": [
    {
      "name": "Ink Wash",
      "factory": true,
      "description": "<any>",
      "modules": 7,
      "cables": 13,
      "types": [
        "com.suppleaudio.rack.adsr",
        "com.suppleaudio.rack.filter",
        "com.suppleaudio.rack.notes",
        "com.suppleaudio.rack.out",
        "com.suppleaudio.rack.panorama",
        "com.suppleaudio.rack.table",
        "com.suppleaudio.rack.vca"
      ]
    }
  ]
}

```

## `rack.preset.load@1`

Add a saved preset's modules and cables to a rack.

name (rack.preset.list: a saved preset, or else a factory patch) or path (a preset file). x, y: the group's top-left (default right of the rack's modules). io: join (default) gives the preset's Out and In modules' cables to the rack's own Outs and Ins in order, so a whole patch sounds at once (extra ones are added); add makes new ones. Notes modules play the rack's channel. Your own modules the preset carries are written into the library when it lacks them (installed lists them). A patch with plug-ins that fills an empty rack sets its align to the one it was saved with. Every embedded source must compile and declare its sources key as ModuleInfo.id before any module is installed. Knobs and cables the module types no longer have are left out with a warning (warnings). A cable into a plug-in's parameter that only an envelope moves brings one (envelopes); a module type or plug-in that is not installed is an error, and the rack does not change.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `name` | string |  |  |  |  |
| `path` | string |  |  |  |  |
| `x` | number |  | -1e+06..1e+06 |  |  |
| `y` | number |  | -1e+06..1e+06 |  |  |
| `io` | string |  |  |  | Matches `^(join\|add)$`. |
| `preset` | value |  |  |  | Recorded in history: the preset as it was, which a merge adds instead of the one of that name. |

### Result

```json
{}

```

### Errors

- `rack.preset_source`: name and path both or neither Hint: give one
- `rack.unknown_type`: the preset needs a module type that is not installed Hint: module.write it, or load another preset
- `chain.plugin_missing`: the preset needs a plug-in that is not installed Hint: install it
- `rack.preset_module`: an embedded source does not compile or has another id Hint: fix its source and ModuleInfo.id to match the sources entry
- `rack.preset_invalid`: not a rack preset Hint: save it again
- `fx.state_missing`: no kept version holds a recorded state Hint: load the preset by its name
- `modulation.cycle`: the preset's Notes module, following the rack's channel, would hear a MIDI send from what the rack modulates Hint: remove the modulation route (modulation.remove) or the MIDI send into the rack's channel, or load the preset into another rack

### Examples

**Load a saved patch into a new rack** (`song_with_rack_preset`)

```json
{
  "rack": "rk_2",
  "name": "Gated VCA"
}

```

Result:

```json
{
  "modules": ["mo_5", "mo_6"],
  "cables": ["cb_2"]
}

```

## `rack.preset.save@1`

Save a rack's modules and cables as a preset.

modules: which (default the whole rack); the cables among them come too. Plugin modules keep their plug-in's settings as it holds them now (warnings: one whose state could not be read keeps the state saved before), and the source of your own (library) modules goes with them. A Notes module's source track, MIDI learn, envelopes, sends and the channels an Out feeds stay with the project. Saved by name in the user's rack presets; replace: true overwrites one.

Kind: `action`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `name` | string |  |  |  |  |
| `modules` | array |  |  |  |  |
| `description` | string |  |  |  |  |
| `replace` | boolean |  |  |  |  |

### Result

```json
{}

```

### Errors

- `rack.preset_name`: not a usable name Hint: a name without path characters
- `rack.preset_exists`: a preset has the name Hint: replace: true or a new name

### Examples

**Save the whole rack** (`song_with_rack`)

```json
{
  "rack": "rk_1",
  "name": "Gated VCA"
}

```

Result:

```json
{
  "path": "<any>",
  "modules": 3,
  "cables": 1
}

```

## `rack.probe@1`

Measure rack audio, pitch, gates, notes and control signals offline.

Renders the project offline from from_beat (default 0) for seconds (default 2, at most 10) with a listener on each port ("mo_N.<output key>", at most 8) and describes what each carried: audio's peak and rms (dB) and its pitch when periodic (a poly cable's first 4 voices summed); gates counted over the voices, per beat, and how long any is high; the notes the voices' pitches visit; a CV's range and speed (voice 1). notes: notation (as midi.write takes it) the rack's Notes modules play from from_beat, besides what their tracks hold. A low master playrate lengthens what the listeners hold (seconds over the rate), and one that would need more than 512 MiB in all is refused: rack.probe_size. Note names follow the key and chord of the context track at the beat each note is heard (G# or Ab), the default names with none. Nothing is changed; playback is not disturbed.

Kind: `query`. Exposure: `mcp-tool`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Rack id |
| `ports` | array |  |  |  |  |
| `seconds` | number |  | 0.05..10.0 |  |  |
| `from_beat` | number |  | 0.0.. |  |  |
| `notes` | string |  |  |  |  |

### Result

```json
{}

```

### Errors

- `rack.unknown`: no such rack Hint: rack.list
- `rack.port`: not an output of a module in the rack Hint: rack.get lists them
- `rack.probe_size`: the listeners would hold more than 512 MiB Hint: shorten seconds or probe fewer ports

### Examples

**Listen to Notes' gate and the VCA while a chord plays** (`song_with_rack`)

```json
{
  "rack": "rk_1",
  "ports": ["mo_2.gate", "mo_3.out"],
  "seconds": 1,
  "notes": "voice v; 1: [C4 E4 G4]:h r:h"
}

```

Result:

```json
{
  "seconds": 1.0,
  "from_beat": 0.0,
  "ports": "<any>"
}

```

## `rack.remove@1`

Remove a rack with its modules and cables.

Channels that took one of its Out modules as input lose it; sends into its In modules go; plugin modules' plug-ins go with them.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |

### Result

```json
{}

```

### Examples

**Remove the rack** (`song_with_rack`)

```json
{
  "rack": "rk_1"
}

```

Result:

```json
{}

```

## `rack.set@1`

Rename, move or align a rack.

name "" shows the home channel's name. track moves its home (its Out modules keep feeding the channels they feed; Notes modules without a source follow the new home's MIDI; its rack sends to busses and masters follow the new home's mute and solo). A frozen home's rack cannot move (track.frozen). align: true lets cables wait where a plug-in with latency makes one way through the patch longer than another; false plays every cable as it comes, as racks made before this setting do.

Kind: `edit`. Exposure: `mcp-exec`.

### Arguments

| Field | Type | Unit | Range | Default | Description |
| --- | --- | --- | --- | --- | --- |
| `rack` | string |  |  |  | Matches `^rk_[0-9]+$`. |
| `name` | string |  |  |  |  |
| `track` | string |  |  |  | Matches `^tr_[0-9]+$`. |
| `align` | boolean |  |  |  | Keep parallel paths in time where plug-ins have latency |

### Result

```json
{}

```

### Errors

- `modulation.cycle`: on that channel the rack's Notes module would hear what the rack modulates Hint: remove the modulation route first (modulation.remove), or keep the rack on its channel

### Examples

**Name it** (`song_with_rack`)

```json
{
  "rack": "rk_1",
  "name": "Bells"
}

```

Result:

```json
{}

```
