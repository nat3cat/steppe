# core-patch

`libs/core-patch` (`supple::patch`), MIT, main thread only. A patch is a plug-in's whole setting as text. Agents read,
change and compare it, a preset is a file with one, and it is also the plug-in's state in every host.

```json
{
  "schema": "supple.eq-patch/1.0",
  "name": "Vocal cleanup",
  "tags": ["vocal"],
  "params": { "band1.type": "high_pass", "band1.freq": 90.0, "band2.gain": -3.0 }
}
```

`schema`, `name`, `author`, `tags`, `notes` and `seed` belong to every patch; the rest is the plug-in's.
`PatchType<Body>` takes a schema for it. `FlatPatchType` is for plug-ins that have only parameters.

## What it promises

- **All or nothing.** A patch or a merge is applied after everything in it has been checked. Paths in errors refer to the
  merged document.
- **A missing parameter has its default**, so a patch with only the changes is complete. An unknown key is an error, with
  the closest one as a hint. A value out of range is an error too, not clamped.
- Values that only report, such as meters, are never saved, and setting one is `params.readonly`.
- `seed` is always written if the plug-in uses randomness. Missing means 0.
- `diff(a, b)` merged into `a` gives `b`.
- Versions follow [the document rules](core-json.md#documents-with-a-version), with codes that start with `patch.`.

## State

A host saves: a four-byte tag of the plug-in, the format version 2, the length, and the patch as canonical JSON, up to
16 MiB. Version 1 is the framework's old binary form, which a plug-in may still read.

Presets are at `<config>/<slug>/presets/<plug-in>/`. Factory patches are in a script's source.
