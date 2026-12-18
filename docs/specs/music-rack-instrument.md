# Spec: Music Code instruments in a rack

**Status:** Built (engine). The rack window's install action is not built yet.
**Code:** `host/engine/src/music_rack.cpp`, `music_instrument.cpp`
(`publishLive`), `music_revision.cpp` (`checkRevision`), `music_request.cpp`
(`validate(InstrumentArgs)`). Tests: `host/engine/tests/test_music_rack_instrument.cpp`.
**Related:** [music code](music-code.md) ("Revise the instrument on its track"),
[racks](rack.md) §2.2, §5 (`plugin`), §6 (Freeze, Plugin modules).

`music.instrument` can install one named voice straight into an existing
rack as a plugin module. The module owns an ordinary Script Player FX that is
in no chain, exactly as `module.add {plugin}` makes one, so nothing new is
stored in the project and the realtime path is the plugin module's.

## Request

```json
{"source": "...", "target": "rack", "rack": "rk_1", "instrument": "Bell"}
```

| Member | Rule |
|---|---|
| `target` | `"rack"`. |
| `rack` | Required with `target:"rack"` and refused with any other target (`music.target`, path `/rack` or `/target`). |
| `instrument` | Required: the `instrument(...)` voice to install (`music.target`, `/instrument`). A score with one voice still names it. |
| code | `source`, `patch`, `library`, `item`, `fx`/`fx_hash` or `voice_file`, `input`, `controls`, `seed` as for every other target. |
| `copy_notes` | Refused (`music.target`, `/target`): a rack has no piano roll of its own. Play the module from a Notes module. |
| `job` | Allowed: the worker compiles; the model thread publishes. |

## Publication

On the model thread, in this order, with nothing changed on a refusal:

1. The session must still match the request snapshot (`music.stale`).
2. The rack must exist (`rack.unknown`, `/rack`) and its home channel must not
   be frozen (`track.frozen`, `/rack`; rack.md §6). These are checked before
   anything is written to the script library.
3. The checked script is installed in the library as for `target:"library"`
   (`dsp.conflict` on a hand-edited script), with the selected recording for
   a sampling voice, and the independent score as `voice.lua` so the voice
   stays editable. A score that cannot be kept is installed with a warning
   and `editable: false`.
4. Script Player must list the plug-in (`music.player`).
5. One undo step, "Make rack instrument": `module.add {rack, plugin, label:
   <voice name>}` and, for a sampling voice, `fx.patch.merge` of
   `properties.material` = `sample_input`. Undo removes the module and its
   FX; redo restores the same ids. The library script stays.

Nothing is cabled. The caller wires the returned ends.

## Result

Every member `target:"library"` returns (`instrument`, `plugin`, `script`,
`parameters`, `keyboard`, `mapped_keys`, `requires_material`, `sample_input`,
`properties`, `editable`, `listed`, `path`, `warnings`), plus:

| Member | Meaning |
|---|---|
| `rack` | The rack. |
| `module` | The new plugin module, `mo_N`. |
| `fx` | Its plug-in instance, `fx_N` (in no chain). |
| `ports` | `{inputs: {key: "mo_N.key"}, outputs: {key: "mo_N.key"}}`: `in_l`, `in_r`, `pitch`, `gate`, `velocity` in; `out_l`, `out_r` out. |
| `knobs` | `{<control name>: "fx_N.<key>"}`: the cable end of each connected `knob(...)`, the target `cable.add {to}` takes (rack.md §6 "Plugin modules"). |

No `track`, `item` or `notes`.

## Editing the installed voice

The module's `fx` is a generated music instrument like a track's:
`music.check {fx}` reads its voice and `fx_hash`, and `music.instrument
{target:"fx", fx, fx_hash, patch|source}` revises it in place with
`music.instrument.commit`, one undo step, same effect id, module, label,
position and cables. For a rack-owned FX:

- The FX must belong to a plugin module (`model::moduleOfFx`) or a track's
  main chain; anything else is `music.target`.
- A rack whose home is frozen refuses the revision (`track.frozen`,
  `model::frozenRackHome`).
- Cables into `fx_N.<key>` are connections like envelopes, modulation routes
  and MIDI learn: each must keep its key, name and range, else
  `music.connected` names the cable. Piano-roll turns are not checked: a rack
  plug-in is played by gates, not a channel's notes.
- The result gives `rack` and `module` in place of `track`.

## Save and reopen

The project stores only the plugin module and its FX patch (schema
unchanged). Reopening restores the same ids, label, patch and sound; the
voice is found again through the installed script and its `voice.lua`.

## GUI integration (not built)

- The rack window can offer "Add Music Code instrument…" and run
  `music.instrument {target:"rack", rack, instrument, source|item|fx|voice_file}`
  as a job, then select `module` and offer `ports` and `knobs` as cable ends.
- The music editor's install request (`daw/gui/app/music_editor.cpp`, the
  `music.instrument` branch of the action switch) needs a rack action that
  sets `target:"rack"` and `rack`, and never `copy_notes`.
- Revising from the editor: `MusicEditor::matches`
  (`daw/gui/app/music_revision.cpp`) accepts only `model::trackOfFx`; a rack
  instrument also needs `model::moduleOfFx`. `ui.music.instrument` with the
  module's `fx` as its value already opens the voice.
- The instrument browser (`ui.music.instruments`) can offer "into this rack"
  next to "new track" with the same request.
