# ADR-0008: Immutable project versions, short ids, branches that replay

## Decision

- **The project is an immutable value.** An edit makes a new version that shares everything it did not
  change. Readers hold a version and never see half an edit. Undo moves the head back; there are no
  inverse operations. A gesture is one version.
- **Ids are short and never reused**: `tr_12`, `it_40`. Each kind counts up, also across undo.
- **A branch is a name for a version.** Merging replays the branch's commands on the target, checking each
  again, and renumbers ids that both sides created. A command that fails, or that changes what the target
  changed too, is a conflict, reported with both values.
- **History has a memory budget** (`history_budget_bytes`, 1 GiB). Beyond it the oldest steps are joined
  into one.
- **A project file keeps the branches and their unmerged steps**, so a merge works after reopening. The
  document itself is always `main`, which is what a program that knows nothing of branches reads. If
  such a program changes it, the branches no longer fit; Steppe then opens `main` alone, says so, and
  keeps a copy of the file before it saves over it. Undo of `main` is kept only on request.
- **Replaying a file's steps cannot do more than edit.** A saved step must be a known edit with valid
  arguments; it writes only inside the project's folder, records nothing live, and installs nothing in
  the user's libraries. Someone else may have made the file.
- **A paste that names a branch's clipboard keeps its own ids.** The version it copied from is kept, in
  the project file too, as long as a branch has that step and `main` doesn't, or the other way round. A
  replay without that version is refused.

## Why

Undo, branches, comparison and testing all follow from the immutable value. Short ids are cheap for a
language model and hard to mistype; the price is renumbering in a merge.

## Alternatives

- **A mutable model with inverse commands:** one wrong inverse corrupts a project, and a branch is a copy.
- **UUIDs:** no renumbering, but long and easy to get wrong.
- **Merging fields instead of replaying:** more automatic, and harder to explain.
- **Saving only heads, or one joined step for each branch:** nothing to replay, or a conflict that cannot
  name its step.
- **Branches in a file of their own:** two files cannot be replaced together, and one gets lost in a copy.
