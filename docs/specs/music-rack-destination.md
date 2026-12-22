# Music for a rack

`music.write` can name a rack as the destination of a MIDI score. The
notes are written as an ordinary generated MIDI item, on a channel whose
notes the rack's Notes module already plays, or on a new channel routed
into it. The rack itself never changes. This is how a rack patch,
including one loaded from a saved or factory [rack preset](rack.md#71-rack-presets),
becomes an instrument a score composes for. The rest of the write follows
[music code](music-code.md).

## Choosing the module

`rack` takes either id:

- `mo_N`, a Notes module (`com.suppleaudio.rack.notes`). Any other module
  is refused with `music.rack` at `/rack`.
- `rk_N`, a rack that holds exactly one Notes module. A rack with none, or
  with several, is refused with `music.rack`; with several, the hint lists
  their ids to pass instead.

An unknown id gives the usual `rack.unknown` or `module.unknown` at `/rack`.

## Where the notes go

The module's settings at the time of the request decide the channel:

| Module | `new_track` | Notes go on | `wiring` |
| --- | --- | --- | --- |
| `source` is a channel | false | that channel | `source` |
| no `source`, rack at home on a channel | false | the rack's home channel | `home` |
| `source: "none"`, or the rack's home is a buss or master | any | a new channel | `route` |
| any | true | a new channel | `route` |

For `route` the write adds a channel (named by `name`, as `new_track`
does), a MIDI route from it to the module (`route.add {from, to: {module},
midi: {}}`) and the item, all in one undo step labelled "Write notes for
rack". The route reaches the module even with `source: "none"`, which
disables only the track feed (rack.md §5), so the module's settings are
left alone. With `new_track` an existing source keeps playing alongside the
new channel.

`source` and `home` write a new item on an existing channel, one undo step
as any other `music.write`. The channel must accept an item as `track`
would: a channel, not frozen.

`rack` excludes `item` and `track` (`music.destination`). It combines with
`new_track`, `name`, `position`, `bar`, `length`, code, voice and MIDI
edit members as a `track` write does.

## Notes only

A rack plays notes, so the compiled score must produce MIDI. A score that
renders audio is refused with `music.rack` after compilation and before
anything is rendered or written.

## Publication

A write that runs as a job resolves the module on its snapshot and checks
it again on the model thread before publishing. If the module was removed
or its rack, `source` or `source: "none"` changed, or the rack moved home,
the write is refused with `music.stale` at `/rack` and the song is left
alone. Knobs, labels, layout and cables may change meanwhile.

## Result

The usual write result, plus `rack`:

```json
{"item": "it_4", "take": "tk_6", "track": "tr_5", "kind": "midi",
 "rack": {"rack": "rk_2", "module": "mo_9", "wiring": "route", "route": "sd_3"}}
```

`track` is always present, the channel the notes went on, and `route`
only for `wiring: "route"`.

## Afterwards

The item is an ordinary music item. Its recipe records nothing about the
rack: revising it with `item` (a patch, new controls, `edits: "keep"`)
keeps its hand edits and adjusted controls as for any MIDI take, and
leaves the rack, its modules and routes untouched. The written channel,
route and item save, reopen, undo, redo and replay on branches as the
objects they are; the rack plays them from the song as it plays any MIDI
on its source.

## Tests

`host/engine/tests/test_music_rack.cpp` loads the Ink Wash factory
patch, saves it as a user rack preset and loads that into a fresh rack,
then covers each wiring, the single undo step, save and reopen with equal
analysis, a revision that keeps a hand edit and a control, the refusals,
and the publication check.
