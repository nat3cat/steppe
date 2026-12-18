# Project media collect

`project.media.collect` is the explicit step for media that
[`project.collect`](project-collect.md) reports as `external`. It copies the
recordings that the current branch's head names outside the project folder,
or names by an absolute path, into the project's media folder. Then it relinks those sources to the copies
as one undoable edit. The original files are never changed, moved or removed.
Other branches and earlier versions keep the paths they had.

It reuses existing mechanisms:

- The copy is made with `copyIntoFolderAs` in
  `host/engine/src/media_files.h`, at exactly the name the check approved. It
  never replaces a file and reuses an entry spelled exactly that name that
  already holds the same bytes. The check picks the name (see
  [Copy names](#copy-names)).
- The check and approve guard works like `project.collect`'s
  (`dry_run`, `plan_hash`, `expect_hash`, `project.stale`).
- The relink is an internal, replayable commit, as `item.consolidate` uses.

The implementation is `host/engine/src/media_collect_commands.cpp`. The tests
are `host/engine/tests/test_project_media_collect.cpp`.

```json
{"cmd": "project.media.collect"}
{"cmd": "project.media.collect", "args": {"dry_run": false, "expect_hash": "sha256:…"}}
```

## Why a relink and not a portable copy

`project.save` into another folder already gives the new project its own
copy of the media folder. It does not copy a source whose path is outside
that folder. A portable copy would have to rewrite those paths in every
version that the copy's file keeps, including undo and branch history.
Otherwise the copy's history would still point at the originals, or would
lose history to avoid that. A relink on the active branch changes one head,
in one step that undo reverses. After it, `project.collect` reports the files
as `present`, and `project.save` into another folder carries them.

## Rules

- **A check is the default.** `dry_run` is `true` unless it is set. A check
  reads files and the open song and writes nothing.
- **Writing needs the hash of a check.** `dry_run: false` without
  `expect_hash` fails with `project.media` at `/expect_hash`. On a write the
  whole check runs again. A `plan_hash` that differs fails with
  `project.stale` at `/expect_hash`, before any file is written.
- **The scope is the active branch head.** Only the sources of the current
  branch's head are copied and relinked. Sources on other branch heads stay
  as they are and are listed in `remaining` with their branches. Switch to
  such a branch and collect again to bring them in. Versions that are
  reachable only through undo, and other branches, keep naming the originals.
- **The scope is recorded files.** That means media sources (recordings and
  imported audio). Modules, DSP scripts, instruments and plug-ins stay with
  `project.collect` and `music.collect`.
- **Recorded bytes are respected.** A source with a recorded `hash` is
  collected only when the external file has exactly those bytes. Otherwise it
  is `changed` and stays as it is. A source saved before digests existed
  (`hash` empty) gets the digest of the bytes it is copied with
  (`fills_hash: true`).
- **An absolute path does not travel.** A source spelled from a root
  (`/…`, `C:\…`, `\…`) names a fixed place even when that place is inside
  the project or its media folder, so it is collected like an external file
  (`rooted: true` on its row). It is a row of its own: a relative spelling of
  the same file is `present` and is not relinked. When the file already sits
  in the media folder under its copy name, it is reused, never copied onto
  itself.
- **Nothing is overwritten and nothing unsafe is followed.** The external
  file must be an ordinary file, not a link. Every name that the copy might
  take in the media folder must be free, or be an ordinary file. A link, a
  folder or an unreadable entry at such a name blocks the row.
- **The project must have a file**, and its `media_dir` must resolve inside
  the project folder without `..`. Otherwise the reply is `project.media` at
  `/project` or `/project/media_dir`.
- **There is no silent omission.** Every source of the active head is a row.
  Whatever the write will not bring in is in `remaining`.

## Arguments

| Field | Default | Meaning |
| --- | --- | --- |
| `dry_run` | `true` | Check only. `false` copies and relinks the approved plan. |
| `expect_hash` | | `plan_hash` from the check being approved. |

## Reply

| Field | Meaning |
| --- | --- |
| `operation`, `scope`, `branch`, `project`, `folder` | `"project.media.collect"`, `"active_branch"`, the current branch, the project file, the media folder. |
| `rows` | One row per distinct file that the active head's sources resolve to. |
| `create` | `{copies, relinks}`: the new files that the write makes, and the sources it relinks. |
| `ready` | No row is `blocked`. |
| `remaining` | `[{kind: "media", key, status, branches, hint}]`: what still depends on a file that is outside the folder, missing or changed after the write. This covers rows of the active head that are not collected, and every other branch head's sources that are not `present`. |
| `plan_hash` | Pass as `expect_hash`. |
| `portable_media` | `ready`, and `remaining` is empty. |
| `unsaved` | The song differs from its file. A relink is an edit: save to keep it. |

A row has `path` (the source's spelling), `file` (where it resolves:
relative paths against the media folder), `sources` (media source ids),
`hash` (recorded or computed), `rooted: true` when the spelling is absolute,
and `status`:

| Status | Meaning |
| --- | --- |
| `present` | An ordinary file inside the project folder. Left alone, and its bytes are not read (`project.collect` checks them). |
| `collect` | External or rooted, with the recorded bytes. `to` is the file name in the media folder. `reuse` is true when that file already holds the bytes. |
| `changed` | External, but its bytes differ from the recorded digest. |
| `missing` | Nothing is there. |
| `not_file` | A link, a folder or another entry that is not an ordinary file. |
| `unreadable` | The file cannot be read. |
| `blocked` | The copy cannot go where it would: `error` is `{code, message, path, hint}`, with `path` as `/rows/<i>`. |

Rows on other branches are reported only in `remaining`, with the status
`external` (outside the folder, or rooted), `missing` or `not_file`. Their
bytes are not read.

## Copy names

The check names every copy, so the plan is the same on every platform and
the write never depends on the volume it runs on:

- The name starts from the source's file name, made portable: control
  characters and `<>:"/\|?*` become `_`, trailing dots and spaces are
  dropped, and a Windows device name (`CON`, `PRN`, `AUX`, `NUL`, `COM1`–`9`,
  `LPT1`–`9`, with any extension) gets a leading `_`. Then `-2`, `-3`… go
  before the extension.
- Names are compared ignoring ASCII case, as a case-insensitive volume
  (macOS, Windows) does. A name is free when no entry of the media folder
  and no copy already planned has it in any case. `Take.wav` and `take.wav`
  from two folders with different bytes become `Take.wav` and `take-2.wav`
  on every platform. The same bytes share one copy.
- A name is also taken by an entry (in any case) that holds the same bytes:
  the row reuses that entry under the entry's own spelling. An entry with
  other bytes moves on to the next name; a link, a folder or an unreadable
  entry blocks the row.
- The media folder is listed once per check, and each entry is read (its
  identity, then its bytes) at most once, however many sources share a name.
- Rows are planned in the order of the files they resolve to, so equal
  checks give equal names.

After a write, the reply adds `written: {copies, reused, relinked}` and
`version`, the new head version.

## The guard

`plan_hash` covers the reply above it and the current branch. It also covers
the version of every branch head and the `media_dir` setting. Finally it
covers the identity (device, inode or file index, size, modification and
change time), or the absence, of every file the plan relied on: each
external file it copies, each entry it looked at in the media folder, and
each name it found free.
Touching an original after the check, even with the same bytes, makes the
plan stale.

A write then does the following, in order:

1. It runs the check again and compares hashes.
2. It copies each file with `copyIntoFolderAs` to its approved name. If the
   name is taken by anything else since (other bytes, a link, another case
   on a case-insensitive volume), the write is stale. The copies made so far
   are removed, and nothing is relinked.
3. It runs the internal edit `project.media.collect.commit`
   `{links: [{source, from, to, hash}]}`. For each link, the edit checks
   three things: the source still names `from`, its recorded digest is empty
   or `hash`, and `to` is a plain file name of an ordinary file in the media
   folder that holds `hash`. Only then does it set the source's `path` to
   `to` and its `hash`. A source whose path changed fails with
   `project.media_stale`, which the action reports as `project.stale`. If the
   edit fails, the copies that this write created are removed.

The commit reads only files in the project's media folder and writes none, so
a merge may replay it (`test_autosave.cpp` lists it as audited).

## Undo and what stays

`history.undo` restores the sources' previous paths in one step. The copies
stay in the media folder. A later check finds them and reuses them
(`reuse: true`, no new copy). Saving keeps the relink, and the project file
keeps the earlier versions as before.

## Not covered

- Media that a plug-in's own state names, and generated instruments'
  recordings (see `project.collect` and `music.collect`).
- Other branches: run the command on each branch that `remaining` names.
- An unsaved project: save it first, as for `project.collect`.
- A cancellable job: the check hashes each external file, and each file
  already in the media folder under a name a copy could take (once), on the
  main thread.
- Unicode case folding and normalization (for example, macOS's decomposed
  names): names are compared ignoring ASCII case only. A clash the check
  cannot foresee is still caught by the write, which reports `project.stale`
  and writes nothing that stays. On a write the check runs again, and the commit hashes each copy
  once more.
