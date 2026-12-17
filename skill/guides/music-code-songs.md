# Work on the scores in a song

Read the [core guide](music-code.md) first. It has the units, the examples and the common mistakes. This guide finds the scores in a song, revises one or many together and plays them with the band.

## Give a note a room

Find a reverb with `plugin_list {"feature":"reverb"}`. In the DAW,
try this with Ghyll installed. Send the first line to `query`. It
checks the setting without touching the song. The filter finds
both the physical width of the room and the stereo width of the output.
Check units before turning a knob.

```jsonl
{"command":"plugin.describe","args":{"plugin":"Ghyll","filter":"width","patch":{"params":{"room_width":7}}}}
{"command":"fx.add","args":{"track":"tr_1","plugin":"Ghyll","patch":{"params":{"room_width":7}}}}
```

For the second line use `exec` with your own track ID. A partial
patch is enough. After adding, inspect the running instance with
`fx_describe {"fx":"fx_1","full":true}`. Use `describe {"group":"route"}`
for sends. The main master is track `tr_0`.

## Find the scores in a song

Send `query {"command":"music.list","args":{}}` to see the active scores
and automation drawings in beat order. Pass `next` as `first` for another
page. Filter by `track`, by `kind` (audio, midi or automation) or by
`part` (the id of a MIDI item).

In Glasshouse, ask for the Tines track. Nine scores have the same
`functions_hash`, so the instrument code ahead of `-- @example` agrees
even though their phrases differ. Look at `adjusted` before deciding
which settings to change. After moving a kick on the Foot item, use
that item's id as `part` to find the drum and two volume curves. Each
keeps the old performance until refreshed. Look for `part.status` equal
to `changed` and guard a fresh reading with `part.current_hash`.

## Make one change across a song

In Glasshouse, turn **Tone** down on **Tines · 29** and write a take.
Now try a brighter piano everywhere else. Read the nine Tines rows
with `music.list`. Take the id and recipe hash of each section you want
to hear, including the dark bridge. Build the request like this in
your MCP client.

```python
scores = [{"item": r["item"], "expect_hash": r["recipe_hash"]} for r in tines]
change = dict(scores=scores,
              patch=[{"old": 'knob("Tone", .64,', "new": 'knob("Tone", 1.25,'}])
```

Send `change` as the arguments of `music.revise`. By default this only
checks. Compare `before.Tone` and `after.Tone` for each row. The
bridge keeps the value you chose, even if one patch brings the default
to that value and another moves it away. Set the control explicitly to
its current default to let it follow the code again.
To give every selected section the
same setting, send `controls:{"Tone":1.25}` in place of the patch.
When `ready` is true and the changes look right, repeat with
`dry_run:false, job:true`. Follow the returned job with `job.wait`.
One Undo restores all the old takes.

After moving a footstep, get the answers with `music.list` again.
To update the drum and both dips in the same step, send
`refresh_part:true` with the following `scores`. A changed source
makes a stale request fail, so check the new timing before retrying.

```python
scores = []
for r in answers:
    key = "automation_item" if r["kind"] == "automation" else "item"
    ref = {key: r[key], "expect_hash": r["recipe_hash"],
           "expect_part_hash": r["part"]["current_hash"]}
    if r["kind"] == "midi":
        ref["expect_midi_hash"] = r["midi_hash"]
    scores.append(ref)
```

For a new vocal take, list its answers with `music.list {input:"it_7"}`.
Choose the scores whose `input.status` is `changed`. Use the same loop
with `"expect_input_hash": r["input"]["current_hash"]` in place of the
part guard, and give `music.revise` `refresh_input:true`. The hash
covers the actual interval. Using `input.hash` would miss a trim.
On a single score, choose `input:"it_7"` again to sample today's take,
or omit `input` to keep the old recording. A check gives you
`input.range_hash` to guard that choice with `expect_input_hash`.
After a write, check `pending_answers`. If the echo itself has readers
still using an earlier take, find them with `music.list` on the echo's
item ID. Leave them alone unless you want a second update.

Choose up to 32 scores. MIDI always keeps the player's edits. The
whole change stops if a note conflicts, a drawing has been edited
by hand or a patch would lose a control setting. Read the affected
row's `error` and work on that section separately.

## Change just one thing

Try the first drop from [The first minute](music-code.md#the-first-minute) a
fourth higher. Substitute your own item ID.

```jsonl
{"command":"music.preview","args":{"item":"it_1","patch":[{"old":"'Bb4'","new":"'Eb5'"}]}}
```

Send the same arguments to `music.write` to keep the result as a second
take. Add `expect_hash` with the `recipe_hash` from the preview to make
sure you are revising the version you just heard. The first take stays
selectable. A patch keeps the musician's adjusted controls where they
still fit. A value left at its default follows a change in the code.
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
