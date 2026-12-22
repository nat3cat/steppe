# ADR-0154. Write a music take under a larger profile and keep that profile

**Status** Accepted for development on 2026-12-17 (phase 1). Built on the execution
profiles in [music-code](../specs/music-code.md#call-and-job-budgets).

**Superseded, 2026-12-22.** Every job has one large budget and reserves shared
memory only when it needs more than a direct call. There is nothing left to
choose or save, so the `profile` argument, the saved recipe member and the
editor's Limits menu are gone. Saved profiles load and are ignored. See
[call and job budgets](../specs/music-code.md#call-and-job-budgets).

## The problem

Execution profiles let a background `music.check` or `music.preview` accept a
score beyond the interactive limits: about 100 times the Lua, 20 times the
render work and, under Extended, items up to 300 seconds. Writes were kept
interactive on purpose. A take carried no record of the limits that accepted
it, so every write had to use the limits every later regeneration would use.
Interactive was the only one that held for synchronous calls, revisions and
the editor.

That left an agent able to hear a long or heavy score but not keep it. A
check said `renderable: false` for any score past the interactive limits,
even though the same build could render it in a job.

## Decision

Let a write job choose a profile, record the profile with the take, and make
every regeneration of that take use it unless the caller names another.

- **`music.write` takes `profile`**, under the same rule as a check or
  preview: a larger profile needs `job: true`. Without `profile`, a new item
  is interactive, as before.
- **The recipe records it.** `MusicRecipe::profile` (schema 2.28) is a name,
  omitted when it is `interactive`. Every existing recipe, and every
  interactive write from now on, encodes and hashes exactly as before. A
  larger profile is part of `recipe_hash`, so an `expect_hash` guard also
  catches a profile change.
- **Regeneration keeps it.** A write to an item and each row of
  `music.revise` resolve the saved profile when none is named. A synchronous
  call that would need a larger profile fails with `music.profile` before any
  code runs. It does not fall back to interactive limits, which would either
  refuse the score or rewrite a take under different rules without anyone
  asking. `profile: "interactive"` on a write is the explicit way back.
- **Checks and previews do not inherit.** Their default stays interactive,
  also for an item, so their replies and errors are unchanged. Their existing
  `renderable`/`refusal` fields keep describing an interactive write. A
  larger-profile check adds `profile_renderable`, `profile_render_budget` and
  `profile_refusal` for a write job under its own profile, including that
  profile's render-memory cap.
- **Unknown names are kept, not run.** The model checks only the form of the
  name. A later build may add a profile, and an older build keeps the take
  playable but refuses to regenerate under a name it does not know. This is
  the same rule as an unknown `language`.
- **Replay follows the recipe.** The publish edit verifies the WAV it
  attaches. Its frame cap is now that of the recipe's profile (57,600,000 for
  Extended, 12,000,000 otherwise), so an Extended take survives undo, redo,
  saved history and branch merges without running code.
- **Drawings stay interactive.** A lane is always mixed, and a curve's
  replay check now also requires an interactive recipe.

## Consequences

- Interactive callers, including the editor, see no change in arguments,
  results, errors or saved bytes, apart from the project's `schema` string,
  which reads 2.28.
- A take written under a larger profile cannot be regenerated synchronously.
  An editor that regenerates synchronously must switch to a job or name
  `interactive`. That is phase 2, along with showing the profile.
- A revision's group frame cap rises to the largest profile cap among its
  rows, so one Extended take at full length can be revised.
- Memory is only partly accounted for. The shared pool covers evaluation and
  the whole-score render, but not the encoded WAV or the copies held until
  publication or a revision's commit. Phase 1 accepts this: at most three
  profiled evaluations run at once, and a single Extended take at the cap
  holds about 0.9 GiB beyond the pool while it is published. A later phase
  can reserve those bytes too.
- A build before 2.28 ignores the member, with the usual newer-minor
  warning. Regenerating there uses interactive limits, which may refuse the
  score. It never writes a take under larger limits than it knows.

## Alternatives considered

- **Keep writes interactive and render long scores in pieces.** This splits
  one musical gesture across several items, breaks tails at the joins and
  multiplies the bookkeeping.
- **Infer the profile on each regeneration from the score's size.** Whether
  a call needs a job would then change silently with the code. A recorded
  profile is explicit, guarded by the recipe hash and visible in
  `music.get`.
- **Store the profile on the item instead of the recipe.** The recipe is what
  regeneration reads and what replay verifies. Every take of an item can
  differ.
