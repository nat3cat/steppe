# Music code voices in racks

The music editor (gui.md §4.7a) can install the current Music Code
instrument in an existing rack, and a rack's Plugin module that holds a
generated voice opens back in the editor with its inspection and words.
This spec covers the GUI. The engine side is `music.instrument` with
`target: "rack"` ([music-code.md](music-code.md), [rack.md](rack.md) §5).

## 1. Installing in a rack

**Make playable…** (or **Make a copy…** on an opened instrument) lists
**Add to rack…** after **New track with piano-roll notes**. It is greyed
while the project has no rack. Choosing it opens a second menu with one
row per rack in id order, labelled as the rack window's tabs
(`model::rackLabel`: its name, else its home track's label). Choosing a rack
starts one job:

```json
{"command": "music.instrument",
 "args": {"source": "…", "seed": 0, "job": true, "part": "…", "recall": true,
          "input": "…" | "voice_file": "…", "voice_hash": "…",
          "controls": {"Ring": 0.4},
          "fx": "fx_N", "fx_hash": "…",
          "instrument": "Glass", "copy_notes": false,
          "target": "rack", "rack": "rk_N"}}
```

These are the same draft arguments the other targets send
(`MusicEditor::arguments`). `fx` and `fx_hash` are present only when the
draft revises an opened instrument, so the result is a copy. Neither the
draft nor its revision target changes. A rack removed while the menu is
open is refused by the engine. The editor shows the error in its status
line.

The command's result is read for:

| Field | Use |
|---|---|
| `fx` | The new plug-in instance, in no chain |
| `plugin` | Its plug-in id (`engine::isMusicInstrument` holds) |
| `rack` | The rack it joined, named in the status line |
| `module` | The new Plugin module, shown through `MusicEditor::showModule` |
| `warnings` | Optional strings appended to the status line |

On success the status line says `Added <voice> to <rack> as a Plugin
module.` The app wires `showModule` to `RackWindow::showModule`. That opens
the module's rack, selects the module and scrolls it into view once laid
out. The install is one undo step.

## 2. Opening a rack voice as code

The module menu of a Plugin module whose plug-in is a generated voice
(`engine::isMusicInstrument`) offers **Edit in music code** after **Open
editor**. The entry is not shown for a failed plug-in, which offers
**Restart**, nor when the window has no `editVoice` hook. The app wires
`editVoice` to `MusicEditor::fromInstrument`, which is the same path as the
FX window's **Code** button.

`MusicEditor` accepts an instrument whose fx is held by a Plugin module
(`model::moduleOfFx`) wherever it accepted one in a track's chain
(`placed()`):

- Opening runs `music.check {fx, include_source: true, job: true}` and
  loads the source, seed, recording and preferred voice. The status line
  says *Opening the voice in the rack…*.
- The target button shows the rack's label in place of a track name. It
  stays disabled, as for any pinned draft. The draft has no track.
- Keys, inspection (**Inside key**/**Inside note**, `music.preview` with
  `swap`, `tap` or `without`) and words (**Try a word…**, `word` on a
  strike) run as for a track instrument, with `fx`/`fx_hash` on every
  request.
- **Update voice** sends `music.instrument {target: "fx", fx, fx_hash}`.
  On success the status line says *Voice updated in the rack.* The module
  keeps its fx id.
- A change to the module's plug-in elsewhere is detected the same way as a
  track instrument's (`matches()`, then `engine::sameInstrument`). If the
  module is removed, the draft stays open but no longer matches, and
  opening that fx again fails with *Choose a generated instrument on a
  track or in a rack.*

## 3. What the engine must provide

The GUI needs these from the backend:

1. `music.instrument` with `target: "rack"` takes a required `rack`, accepts
   `job: true`, and accepts (or ignores) `copy_notes: false`. It returns
   `{fx, plugin, rack, module}` and optional `warnings`, as one undo step.
2. `music.check {fx, include_source}` returns `fx_hash`, `source`,
   `instruments`, `seed` and `input` for an fx held by a Plugin module.
3. `music.preview` with `fx`/`fx_hash` (keys, words, `swap`/`tap`/`without`)
   accepts such an fx.
4. `music.instrument` with `target: "fx"` revises such an fx in place and
   returns `fx_hash`, `previous_fx_hash`, `instrument`, `standalone`,
   `changed` and optionally `sample_input` and `warnings`.
5. `engine::music_code::captureInstrument` (and so `sameInstrument`)
   captures such an fx.
6. A stale fx guard is refused with `music.stale` and a path containing
   `/fx`, as for track instruments, so the editor drops its cached base.

## 4. Limits

- The piano roll's words (`midi_editor_words.cpp`) still look for music
  instruments in track chains only. Notes played into a rack voice by a
  Notes module do not offer words there.
- Racks are listed but cannot be created from this menu. **Add to rack…**
  stays disabled until the rack window has made one.

## 5. Tests

- `gui-app.tests`, `test_music_editor.cpp`:
  - *Make playable adds the voice to a chosen rack*: the entry is disabled
    with no rack, lists racks by label, installs one module in the chosen
    rack in one undo step, and reports `showModule`.
  - *a rack's generated voice opens with its inspection and words*: open,
    target label, words, inspection, Update voice and removal.
- `test_racks.cpp`, *a generated voice's module opens it in music code*:
  the entry appears only for generated voices with a hook, calls
  `editVoice` with the module's fx, and `showModule` selects the module or
  fails for one removed.

All three need the Script Player plug-in and the backend's `target: "rack"`.
