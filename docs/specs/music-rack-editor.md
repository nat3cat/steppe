# Music code voices in racks

The [music editor](gui-editors.md#music-code) can install the current Music Code
instrument in an existing rack, a rack's Plugin module that holds a
generated voice opens back in the editor with its inspection and words,
and a new score's notes can be written for a rack's Notes module. This
spec covers the GUI. The engine side is `music.instrument` with
`target: "rack"` ([music-code.md](music-code.md), [rack.md](rack.md) §5)
and `music.write` with `rack`
([music-rack-destination.md](music-rack-destination.md)).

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

## 3. Writing notes for a rack

The target button of a new draft (not an item, drawing or instrument)
lists the project's channels, then, after a rule, each Notes module
(`model::kNotesModule`) in id order. A module is named by its rack's tab
label (`model::rackLabel`). A rack with several Notes modules adds
` · ` and the module's label, else `Notes N` by its place among them.
Each module offers up to two rows:

| Row | Shown when | Sends |
|---|---|---|
| `<rack> rack, on <channel>` | the module plays a channel: its `source`, else its rack's home, and not `source: "none"`. Disabled for a frozen channel | `rack: "mo_N"` |
| `<rack> rack, on a new track` | always | `rack: "mo_N", new_track: true` |

The channel is worked out as `music.write` does, so the row says where
the notes will go. Choosing a row clears the draft's track; choosing a
channel or **New track** clears the rack. The choice belongs to the
draft: opening, starting or moving a draft clears it, and it is never a
pin, so the button stays enabled.

While a rack is chosen:

- The button reads `<rack> rack…`. Its hint says `Notes for the <rack>
  rack, on <channel>` or `…, on a new track routed to it`, from the
  module's current settings.
- The write button reads **Write notes** and sends the draft's usual
  `music.write` arguments (`MusicEditor::arguments`, keeping name,
  position and length) with `rack` in place of `track` or
  `new_track`. The status line says *Writing notes for the rack…*.
- **In mix** previews on the module's channel (`track`), so the rack is
  heard. With no channel, or for **on a new track**, it sends
  `new_track: true` and the rack is not heard.
- A score whose check is `audio` cannot be written: **Write notes** is
  disabled with the hint *A rack plays notes. Write notes with note(), or
  choose a channel for audio.* A `music.rack` refusal from the engine
  appends the same advice to its message.
- If the module is removed, or its id no longer names a Notes module, the
  draft is not retargeted. The button reads **Rack removed…**, stays
  enabled for a new choice, and **Write notes** is disabled.

On success the draft becomes the written item's, exactly as after any
new-item write: the target shows its channel, the button **New take**,
and later writes are ordinary revisions with `item` (and
`expect_midi_hash`/`edits: "keep"` as usual). The rack choice is
cleared. The status line reads:

- `Notes written on <channel> for the <rack> rack. Write again to add
  another take.` for `wiring` `source` or `home`;
- `Notes written on <channel>, a new track routed to the <rack> rack.
  Write again to add another take.` for `route`.

The write is the engine's single undo step. A `music.stale` refusal whose
path names `/rack` (the module was rewired, removed or its rack moved
home while the job ran) leaves the song alone and says *The rack's Notes
module was rewired while writing, so nothing was written. Write again to
follow its current settings.* The draft keeps its rack choice, so writing
again resolves the module's settings afresh. Other stale checks (`/item`,
`/fx`, take and project changes) are unchanged.

## 4. What the engine must provide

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
7. `music.write` with `rack` (and optional `new_track`) as in
   music-rack-destination.md, returning `track` and a `rack` object with
   `rack`, `module` and `wiring`. A rack that changed during a job is
   refused with `music.stale` at `/rack`.

## 5. Limits

- The piano roll's words (`midi_editor_words.cpp`) still look for music
  instruments in track chains only. Notes played into a rack voice by a
  Notes module do not offer words there.
- Racks are listed but cannot be created from this menu. **Add to rack…**
  stays disabled until the rack window has made one.
- The target menu lists Notes modules only. A rack id with exactly one
  Notes module (`rack: "rk_N"`) is for agents; the editor always sends the
  module.
- An **In mix** preview with **on a new track**, or for a module with no
  channel, does not pass through the rack.

## 6. Tests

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

- `gui-app.tests`, `test_music_editor.cpp`, with a rack homed on a
  channel and an added Notes module (no plug-in needed):
  - *a new draft writes notes on the channel a rack's Notes module plays*:
    menu rows, target label and hint, **Write notes**, status, the item on
    the channel, no module, route or track added, then a revision as a new
    take.
  - *a Notes module that plays no channel gets a new routed track*: only
    the new-track row, one track, one route and one undo step, the module
    left with `source: "none"`.
  - *a rack destination refuses audio, a removed module and a rewiring*:
    an audio score disables the write; a rewiring during a held job writes
    nothing and the next write routes; a removed module shows **Rack
    removed…** until another destination is chosen.

The first three need the Script Player plug-in and the backend's
`target: "rack"`.
