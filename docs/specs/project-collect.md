# Project collect

`project.collect` is one guarded check of everything a song needs to open in
another studio, and an explicit write of only the copies that check listed.
It extends [music.collect](music-code.md#taking-a-project-to-another-studio)
([ADR-0128](../decisions/0128-portable-instruments.md)) from generated
instruments to the whole project, and reuses its mechanisms: the same
instrument plan, the module copies `project.save` already makes
([rack.md](rack.md), ADR-0062), the DSP script library (ADR-0032), and the
media folder. The implementation is `host/engine/src/music_transfer.cpp`;
the tests are `host/engine/tests/test_project_collect.cpp`.

```json
{"cmd": "project.collect"}
{"cmd": "project.collect", "args": {"dry_run": false, "expect_hash": "sha256:…"}}
```

## Rules

- **A check is the default.** `dry_run` is `true` unless set. A check reads
  files and the open song and writes nothing: not the song, the studio or
  the project folder.
- **Writing needs the hash of a check.** `dry_run: false` without
  `expect_hash` fails with `project.collect` at `/expect_hash`. A hash that
  is not this project's current `plan_hash` fails with `project.stale` at
  `/expect_hash`, before anything is written.
- **Scope is every branch head**, as for `music.collect`: muted parts,
  inactive takes and branches other than the current one are included.
  Versions reachable only through undo history are not. (`project.save`
  copies modules from every kept version; collection is narrower on
  purpose, so that what it reports is what the heads play.)
- **No unexpected overwrite.** A new copy is written only where the check
  found nothing. A DSP script copy is published with `writeFileNew`, which
  never replaces. The only replacement is a module copy whose library source
  changed since `project.save` made it (status `update`); the check names
  the digest it replaces, and that file's identity is part of the hash.
- **No silent omission.** Every module type, DSP script, plug-in, media
  source and generated instrument the heads name is a row. Whatever the
  project folder cannot carry is also in `unresolved`.
- **The project must have a file.** An unsaved song fails with
  `project.collect` at `/project`. Edits made since the last save are
  collected, and reported as `unsaved: true` plus an `unresolved` entry,
  because the folder sent is the saved file.

## Arguments

| Field | Default | Meaning |
| --- | --- | --- |
| `dry_run` | `true` | Check only. `false` writes the approved plan. |
| `expect_hash` | | `plan_hash` from the check being approved. |
| `include_recordings` | `false` | Permit whole recordings in new `.instrument` files (as `music.collect`). |
| `job` | `false` | Run the check (and the write) in a cancellable job; the reply is `{job}`. |

There is no `only`. A project with more than 128 new instruments or 256 MiB
of new instrument files is `ready: false` with an `instruments` entry in
`unresolved`; collect those in parts with `music.collect` and `only`, then
check the project again.

## Reply

| Field | Meaning |
| --- | --- |
| `operation`, `scope`, `branch`, `project` | `"project.collect"`, `"branch_heads"`, the current branch, the project file. |
| `instruments` | The `music.collect` check of the same song (its own `plan_hash` included), without the plug-in and `unsaved` fields reported below. |
| `modules` | `{folder, rows}`; `folder` is `<project folder>/modules`. |
| `scripts` | `{folder, rows}`; `folder` is `<media>/scripts`. |
| `media` | `{folder, rows}`; `folder` is the media folder. |
| `plugins` | Other plug-ins the heads name. |
| `create` | `{instruments, modules, scripts}`: copies the write would make. |
| `ready` | No row is `blocked` and the instrument plan is ready: the write can proceed. |
| `plan_hash` | Pass as `expect_hash`. |
| `catalogue_empty`, `unsaved` | As in `project.plugins` and `music.collect`. |
| `unresolved` | `[{kind, key, status, hint}]`: what will not travel in the folder. `kind` is `module`, `script`, `plugin`, `media`, `instrument`, `instruments` or `project`. |
| `portable` | `ready` and nothing `unresolved`. |

After a write the reply adds `written: {instruments, modules, scripts}` and
`version` (unchanged: collection never edits the song).

Every row carries `branches`, the heads that use it. A `blocked` row has
`error: {code, message, path, hint}`, where `path` points at the row
(`/modules/rows/<i>`, `/scripts/rows/<i>`). The code is that of the
mechanism that refused, for example `music.transfer` for a different file
where a copy would go.

### Modules

One row per module type id the heads' racks use.

| Status | Meaning |
| --- | --- |
| `builtin` | A host or stock type: travels with the application. |
| `collect` | A library or project module; its source will be copied to `file`. |
| `collected` | `file` already holds the exact source. |
| `update` | `file` holds this module (same id) with other source; the copy replaces it. `replaces` is that file's digest. |
| `missing` | The catalog has no such type here: unresolved. |
| `blocked` | No source, an unsafe folder, or two modules whose copies would share a folder name. |

`file` is `<folder>/<name>/<name>.cpp`, with the name `project.save` would
choose (`availableModuleName`): a folder holding another module's source is
left alone and the copy goes to `<name>-2`. Rows also give `origin`, `name`
and `source_hash`. Copies are written by `saveProjectModules`, the function
`project.save` uses, so a later open loads them as project modules.

### DSP scripts

One row per plug-in the heads name whose id a DSP script compiles to (generated
instruments excepted). The copy is `<media>/scripts/<script>/<script>.cpp`, the
library's own layout. Statuses are `collect`, `collected` (the project has a copy
already), and `blocked` (its copy differs from the library's script, which is the
one that plays here; two scripts claiming the id; an unreadable source; an unsafe
folder).

Opening a project makes the scripts beside it playable: those in
`<project folder>/scripts` and in `<media>/scripts`, after the user's library and
only while the project is open. The library wins an id, and opening warns
(`project.scripts`) when the sources differ. Nothing is copied into the library or
beside the project: `dsp.write` and `dsp.edit` save to the library, and a save into
another folder warns which scripts stay behind.

### Plug-ins

Every other plug-in, with `format`, `name`, `vendor`, `version` and
`disabled` (this run's override).

| Status | Meaning |
| --- | --- |
| `stock` | Ships with the application. |
| `external` | Installed here; the receiving studio must install it too: unresolved. |
| `missing` | Not in this studio's catalogue either: unresolved. |
| `unchecked` | The catalogue is empty; scan, then check again: unresolved. |

### Media

One row per distinct file the heads' media sources name. `path` is the
project's spelling, `file` where it resolves (relative paths against the
current media folder), and `hash` the recorded digest when there is one.

| Status | Meaning |
| --- | --- |
| `present` | An ordinary file inside the project folder, with the recorded bytes when a digest is recorded. |
| `missing` | Nothing there. |
| `external` | Outside the project folder: `project.media.collect` on each branch that names it, or import it again. |
| `changed` | Its bytes differ from the recorded digest. |
| `not_file`, `unreadable` | A link, folder or file that cannot be read. |

All but `present` are unresolved. Collection never relinks or copies media:
that would edit the song. [`project.media.collect`](project-media-collect.md)
is the separate, explicit step that does both for `external` recordings on the
active branch, with its own check, guard and undo. Hashing reads every media file once per check, so
large projects should pass `job: true`.

## The guard

`plan_hash` covers the whole reply above `plan_hash` (including the
instrument plan's own hash), the version of every branch head, and the
identity (device, inode or file index, size, modification and change time)
of every file the plan relied on, or its absence: module and script
destinations, script sources and present media. On a write, before any file
is written, the command checks again that the hash matches, no row is
blocked, recordings are permitted if new ones would travel, the branch heads
and the module catalog are the same objects, the script library is
unchanged, and every relied-on file has the same identity. Any difference
fails with `project.stale`.

Writes then happen in this order: instruments (through `music.collect`'s
own publication, which re-checks its own guard), DSP script copies, module
copies. A failure part way leaves the copies already written; checking
again reports them as collected.

## Not covered

- Plug-in binaries, presets and other studio-wide files are never copied.
- Media named only by a plug-in's own state (inside a third-party patch) is
  not seen. Generated instruments' recordings are covered by their rows.
- A branch whose head names a different `media_dir` resolves its relative
  media against the current branch's media folder.
- There is no receiving command for DSP scripts or modules beyond what
  already exists: project open loads `<project>/modules`, and `music.bring`
  installs instruments.

Absolute recording paths count as external even when the file currently
sits inside the project. Moving the project would break those references.
The report keeps relative and absolute references to the same file separate.
A linked module directory blocks collection and project module saves.
