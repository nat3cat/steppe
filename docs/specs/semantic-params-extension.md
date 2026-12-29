# CLAP extension: semantic parameters

`com.suppleaudio.semantic-params/1`. For hosts and plug-ins of others as well as ours. The C interface is in
`plugins/suite/semantic/include/supple/clap/semantic_params.h`, which needs only CLAP's headers. This page
defines the documents and the rules.

CLAP gives a host a number between 0 and 1 and a name. This extension gives it what the designer knows: keys that never
change, physical units, roles, and the whole sound as a readable patch that can be merged and checked. A host that
doesn't know it loses nothing else. Our implementations: `plugins/suite/semantic` for plug-ins, `host/clap-host` for the
host.

## Rules

- Everything is called on the main thread, also while the plug-in processes audio.
- **`set_patch` is all or nothing.** It checks the whole document, builds the new state and hands it to the audio thread
  without locking or allocating there. The next block plays it, smoothed like automation; if nothing is being processed,
  values jump.
- It then calls the host's `rescan(VALUES)` and `changed(PATCH)`. It sends no parameter events: this is a new state, not a
  gesture.
- `get_patch` contains every change that has reached the main thread, automation included.
- A plug-in calls `changed` when its own editor loads a preset or changes the structure, so that the host can make an
  undo step.
- **Compatibility.** `struct_size` is the size the plug-in was built with. Don't call past it. Members are only added at
  the end; anything else gets `/2`. `get_factory_patches` was added last: a shorter struct or a null pointer means that
  there are none, and everything before it still works.
- A host reads the patch through these calls and never from the state's bytes.

## The schema document

```json
{
  "schema": "supple.semantic-schema/1.0",
  "plugin": { "id": "com.suppleaudio.cirrus", "name": "Cirrus", "version": "1.0.0" },
  "patch_type": "supple.cirrus-patch/1.0",
  "params": { "band1.freq": { "id": 1403250803, "name": "Band 1 Frequency", "type": "float", "unit": "Hz", "…": "…" } },
  "patch": { "…": "JSON Schema of the patch" },
  "docs": "What the plug-in is and how its patch is organised."
}
```

`params` has the ids, names and ranges of `clap.params`; [core-params](core-params.md#a-description) has every member. If
the ids don't match, our host ignores the extension for that plug-in and says so in the log.

**A parameter that applies only sometimes** has `active_when`: conditions that must all hold. Each names an earlier
parameter and its values (`in`), or limits it must lie strictly between (`above`, `below`). It can also be `"active": false`
right now. An inactive parameter keeps its value and accepts writes; it just does nothing.

```json
"active_when": [{"param": "band1.enabled", "in": [true]}]
```

**Modulation** adds `sources` (`name`, `per_voice`, `range`, `description`), and `route` on each parameter they can move, with
the unit of the amount and, if wider than the parameter's own, the range.

## The patch

A patch is the plug-in's whole setting as text. Agents read, change and compare it, a preset is a file with one, and it is
the plug-in's state in every host.

```json
{
  "schema": "supple.cirrus-patch/1.0",
  "name": "Vocal cleanup",
  "tags": ["vocal"],
  "params": {
    "band1.enabled": true, "band1.shape": "low_cut", "band1.freq": 90,
    "band2.enabled": true, "band2.freq": 320, "band2.gain": -3
  }
}
```

- `schema`, `name`, `author`, `tags` and `notes` belong to every patch. The rest is the plug-in's, as below.
- **A missing value is the default**, so a patch with only the changes is complete. In a merge, what is missing stays.
- An unknown member or key is an error, with the closest one as a hint. A plug-in may reserve retired parameter keys
  permanently. It discards their values in `params` and leaves them out of the schema and saved patches. Routes to
  them still fail. A value out of range is an error too, never clamped. Paths in errors refer to the merged document.
- The stock plug-ins report continuous parameter values to twelve significant digits. A round trip
  through a normalized knob position can otherwise change the last digit of a physical value.
- Values that only report, such as meters, are never in a patch.
- Members a newer minor version added are ignored. Another major version is refused (`patch.too_new`, `patch.too_old`).

The plug-in's members:

- **`params`**: values by key. A plug-in with a deeper structure also accepts this flat form in a merge, so a host can set any
  parameter by key.
- **`routes`**: `"lfo1>filter1.cutoff": {"amount": 1.5, "via": "modwheel"}`. Amounts are in the parameter's unit at the source's
  full value; for frequencies in octaves. Text such as `"12 st"` is accepted. `via` scales the amount by a second source.
  Routes to one parameter add up. At most 64. `null` removes one.
- **`properties`**: text that is not a parameter, such as a file.

**Files.** A path that a patch changes must be absolute and name a file the plug-in can read, also when only validating.
Otherwise the call fails with `properties.file`. A path that is already there passes even if the file is gone, so a patch
can be read and set again. Loading a project never fails for a missing file. `factory:<name>` is a file inside the plug-in;
these names are permanent. `set_patch` returns when the file is loaded.

**Factory patches** are `{"schema": "supple.factory-patches/1.0", "patches": […]}`: whole patches with unique names, in the
author's order.

## Errors

A list of `{"code", "message", "path", "hint", "details"}`, with a JSON Pointer into the document that was sent. An empty list
with a false result means that writing failed.

| Code | |
|---|---|
| `params.*`, `patch.*`, `json.parse.*` | as in the core libraries |
| `properties.file` | the file is missing, unreadable or of another kind |
| `routes.key`, `routes.type`, `routes.unknown_member` | not `source>parameter`, or not a route |
| `routes.source`, `routes.via`, `routes.destination` | no such source or parameter, with the ones there are |
| `routes.unit`, `routes.amount`, `routes.count` | the wrong unit, too much, too many |
| `routes.voice` | a source for each voice can't move what all voices share |

## State

The plug-in's `clap.state` holds the canonical patch, alone or in a `PTCH` chunk behind the framework's own values. Loading
applies it by key, so a session survives a changed parameter id. A key that no longer exists is skipped, because a
session has to open.

## Checking a plug-in

`semantic-conformance <plugin>` (in `plugins/common/tools`) checks a plug-in against this page: the schema against
`clap.params`, reading and setting, merging one value, errors that change nothing, 200 merges while playing, and state. It
runs for every stock plug-in.
