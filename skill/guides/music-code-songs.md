# Saved scores and revisions

## Find the scores in a song

`music.list` lists active Music Code takes and automation items in beat
order. Its filters distinguish outputs (`track`, `kind`) from dependencies
(`part` for MIDI, `input` for audio). The returned `next` is the next
page's `first`. `music.get` reads a single saved recipe without executing it.

| Field | Meaning |
|---|---|
| `source_hash` | The Lua text |
| `functions_hash` | The text before `-- @example`. Two scores can share definitions and have different performances. |
| `recipe_hash` | The version of the saved recipe, usable as `expect_hash` |
| `adjusted` | Controls whose settings came from the player |
| `modified` | Whether output data differs from the original. Playback settings and take FX are excluded. |

## Make one change across a song

`music.revise` checks up to 32 scores together. Each entry in `scores`
identifies an `item` or `automation_item` and its `expect_hash`.
The default dry run reports `before`, `after` and any row `error`. A ready
plan applies with `dry_run:false` as one undoable change. Scores whose
check says `needs_job` require `job:true`. A note conflict,
a hand-edited drawing or a lost control setting can block the
whole revision.

A source `patch` changes the program, including any new defaults. Controls
the player adjusted keep their settings across default changes. Setting
a control explicitly to its current default lets it follow the code again.
`controls` can set values directly across the selection. MIDI revisions
preserve piano-roll edits. `expect_midi_hash` guards the performance.

## Input snapshots

A saved score continues to use the recording or performance it read.
Changes to the original item appear in `input.status` or `part.status`.
`refresh_input` and `refresh_part` replace the corresponding snapshots.
The matching guards, `expect_input_hash` and `expect_part_hash`, take the
dependency's `current_hash`. The audio guard covers the selected interval,
including trims. A saved `input.hash` alone misses a change of range.

For a single score, selecting the input item again reads its current take.
Omitting `input` retains the snapshot. A check reports `input.range_hash`
for guarding the write. `pending_answers` can identify further scores that
still read an older version. Refreshing one level leaves those copies intact.

## Change just one thing

A patch describes replacements against the original Lua text. For example,
this fragment changes the key in the [short program](music-code.md#how-a-program-runs).

```json
{"patch":[{"old":"'Bb4'","new":"'Eb5'"}]}
```

`music.preview` can audition the patch against an `item`. `music.write`
with the same item creates another take. `expect_hash` guards against a
concurrent revision.

If the player turned a knob, editing its default leaves that setting
in place. Check `controls_dropped` before you write. It lists saved
values the new code cannot use, for instance after a rename or a
narrower range. Pass `controls` to choose a replacement.

- Use up to 32 replacements. Each `old` must match once. For a repeated
  passage, give `line` and optionally `column` (a byte position, from 1).
  Use the original locations for every entry. You can swap two pitches
  in one call. Empty `new` deletes the matched text.
- Use the same `patch` on `music.check` with `include_source:true` to see
  the full revised program. For library programs use `library_hash`.
  Writing a take keeps the library file untouched.
- After `music.trace`, look up a stage's line in `lines`. Copy the
  expression from there into `old`. If a long line was omitted, read it
  with `music.get`. Try the edit on just that event before playing the mix.

## Hear it with the band

For a new phrase, add `"mix":true,"track":"tr_1"` to `music.preview`.
For another take, use `{"mix":true,"item":"it_1"}` and add your changes.
You hear the same span you would get by writing the result and rendering
that part of the arrangement. Track effects, sends, faders, solo and the
master are in play. MIDI needs an instrument on its channel. Leave out
`mix` and the destination track to listen to the score alone, with a
reference voice for MIDI. A single `event` always plays dry.

Use `job:true` for longer renders. Read the result from `job.get` and
use `path` to find the listening copy. For playback on the running device
use `play:true`, optionally with `loop:true`. Stop with `audition.stop`.
The project stays as it was.
