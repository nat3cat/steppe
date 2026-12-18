# Music profile writes

Phase 1 of profiled music writes (ADR-0154). A `music.write` job can run
under the Background or Extended limits that a background `music.check` or
`music.preview` already accepts. The take records the profile in its recipe,
and later writes and revisions regenerate under the same limits. Calls without
a profile behave exactly as they did before.

The limits themselves, the shared pool and the rendering threads are specified
in [music-code](music-code.md#execution-profiles). This document covers the
write, the saved recipe, regeneration, replay and the check fields that
describe a profiled write.

Code: `host/engine/src/music_request.{h,cpp}` (validation, the saved profile),
`host/engine/src/music_commands.cpp` (arguments, check report),
`host/engine/src/music_publish.cpp` (recipe, replay check),
`host/engine/src/music_revise.cpp`, `host/engine/src/music_list.cpp`,
`host/engine/model/src/music_recipe.cpp` and `schemas.cpp` (schema 2.28).
Tests: `host/engine/model/tests/test_music_recipe.cpp`,
`host/engine/tests/test_music_commands.cpp`,
`host/engine/tests/test_music_history.cpp`.

## Which profile applies

| Call | Profile without `profile` | With `profile` | A larger profile needs |
| --- | --- | --- | --- |
| `music.write` with `track` or `new_track` | interactive | as given | `job: true` |
| `music.write` with `item` | the take's saved profile | as given | `job: true` |
| `music.revise`, each score | the take's saved profile | not an argument | `job: true` on the call |
| `music.check`, `music.preview` | interactive (also for an `item`) | as given | `job: true`, no mix or lane |
| `music.automate`, `music.trace`, `music.instrument` | interactive | not an argument | — |

`profile: "interactive"` is always accepted, with or without a job. On a
write to an item it replaces the saved profile, so a take can be brought back
within interactive limits. If the score no longer fits them, the write fails
with the usual `music.limit` or `music.length` error.

A synchronous write or revision that resolves to a larger profile fails
before any code runs. The error is `music.profile`, with path `/item` (or
`/scores/<n>/item` in a revision row). Its message names the saved profile,
and its hint says to set `job` or name `interactive`. An explicit larger
`profile` without `job` fails at `/profile`, as it does for checks and
previews. A dry `music.revise` without a job reports the error in the row and
sets `ready: false`.

The profile changes only which scores are accepted. A score accepted under
two profiles renders bit for bit the same.

## The saved recipe

A take's `music` recipe (session model, schema 2.25) gains one member in
schema 2.28:

| Member | Type | Default | Meaning |
| --- | --- | --- | --- |
| `profile` | string, 1 to 32 bytes, `[a-z][a-z0-9_-]*` | `"interactive"` | The limits that accepted the score. |

- The member is omitted when it is `interactive`. A recipe written before
  2.28, or by an interactive write afterwards, therefore encodes byte for byte
  as before, and its `recipe_hash` does not change.
- A larger profile is part of the encoded recipe, and so of `recipe_hash`.
  An `expect_hash` read before a profile change no longer matches
  (`music.stale`).
- A name this build does not know is kept as written, and the project opens
  without a warning. The take still plays. A write that would inherit the
  profile fails with `music.profile` ("cannot regenerate under the … profile
  in this build"). Naming a known profile regenerates it.
- A take written by a MIDI score records its profile too. The Lua limits
  apply even though nothing is rendered.
- An automation item's recipe is always interactive. Replaying a drawing
  commit whose recipe names another profile fails with `music.material`, and
  `music.automate` refuses to regenerate such a drawing (`music.profile`,
  `/automation_item`).
- The model checks the form of the name on load and on every commit, with
  the path `…/music/profile`.

`music.get` returns the member inside `recipe`. A `music.list` row adds a
top-level `profile` only for a larger profile.

## Replay

A write publishes an edit that attaches the rendered WAV without running
code. Replay (redo, branch merge, saved history) verifies the file against
the recipe. The longest take it accepts follows the recipe's profile:

| Recipe profile | Frames | File bytes at most |
| --- | --- | --- |
| interactive, background, or one this build does not know | 12,000,000 | frames × 8 + 4096 |
| extended | 57,600,000 | frames × 8 + 4096 |

The Extended 300-second cap is checked at the project rate when the score is
compiled. Replay checks only the frame cap, since the sample rate is already
verified against the project's. Material recordings that a take borrows
(`material`) keep the 12,000,000-frame cap whatever the profile.

## Revision

`music.revise` resolves each score's profile from its saved recipe and
compiles and renders it under those limits. Each row of a larger profile
carries `profile`. The revision holds every new audio take until it commits,
and the cap on their combined length is the larger of 32,000,000 frames and
the longest take any row's profile allows (57,600,000 frames with an Extended
row). Exceeding it fails with `music.limit`, naming the cap.

## Check fields for a profiled write

A `music.check` job with a larger profile already reports `renderable`,
`render_budget` and `refusal` for an interactive write. Those keep their
meaning. It adds:

| Field | Meaning |
| --- | --- |
| `profile_renderable` | Whether a write job under this profile renders the score. |
| `profile_render_budget` | That profile's render work limit in node samples. |
| `profile_refusal` | When `profile_renderable` is false: `code`, `message`, `hint` and `line` of the error that write returns. |

A score is renderable under a profile when its frames are within that
profile's item cap at the project rate, its node samples within its render
work, its whole-score render memory (`music::renderMemory`) within its render
memory, and it has events or is MIDI. An interactive check has none of the
three fields.

## Limits of phase 1

- The process-wide 2560 MiB pool covers evaluation and the whole-score render.
  It does not cover the WAV encoding, the copy held until the take is
  published, or the copies a revision holds until it commits. An Extended
  take at the frame cap holds about 440 MiB of float samples and the same
  again as WAV while it is published.
- The [music editor](music-profile-editor.md) exposes the profile in Draft.
- Live voices, instruments, traces and drawings remain interactive.
- A build before 2.28 opens a 2.28 project with a newer-minor warning and
  ignores the member. Regenerating such a take there uses interactive limits
  and refuses a score that does not fit them.
