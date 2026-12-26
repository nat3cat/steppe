# Taking a project to another studio

A project file names things that live elsewhere: instruments, rack modules, DSP
scripts, recordings and other people's plug-ins. Two actions find them all and
bring what may travel into the project's folder. A third finds recordings that did
not come along.

| action | what it does | does it edit the song? |
|---|---|---|
| `project.collect` | checks everything the song needs, and copies generated instruments, rack modules and DSP scripts into the folder | no |
| `project.media.collect` | copies the current branch's outside recordings into the media folder and points the song at the copies | yes, one step that undo reverses |
| `project.media.locate` | looks in a folder for the files that are missing and brings them into the media folder | only for a file that was outside, in one step |

The first two are separate because the second changes the song and the first must be
safe to run at any time. Generated instruments alone travel with
[`music.collect` and `music.bring`](music-code.md#taking-a-project-to-another-studio),
which `project.collect` runs as its first part. The interface has both of the parts that
copy: File > Project instruments… and File > Collect recordings…. File > Find missing
audio… is the third.

Code: `project_collect.cpp`, `media_collect_commands.cpp` and
`media_locate_command.cpp` in `host/engine/src/project`. Tests:
`test_project_collect.cpp`, `test_project_media_collect.cpp` and
`test_project_media_locate.cpp` in `host/engine/tests/project`.

## Check, then approve

Both actions that collect work the same way.

- **A check is the default and writes nothing**: not the song, the studio or the
  folder. It answers with a row for everything it looked at and a `plan_hash`.
- **Writing takes that hash.** `dry_run: false` without `expect_hash` is refused.
  With one, the whole check runs again, and a hash that differs is refused as
  `project.stale` before anything is written.
- **The hash covers everything the plan relied on**: the reply itself, the
  version of every branch head, and for each file its identity (device, file
  number, size, modification and change time) or its absence. Files that hold the
  same bytes but were touched make the plan stale.
- **What does not affect the write is outside the hash.** Saving the project, or
  installing a plug-in, leaves an approved plan valid.
- **Nothing is overwritten**, with one exception that the check announces: a
  module copy whose library source has changed ([below](#modules)).
- **No link is followed.** Where a copy would go, or on the way there, a link is
  a conflict.
- **Nothing is left out silently.** What the folder will not carry is listed with
  a hint: `unresolved` in one, `remaining` in the other.
- **The project must have a file.** Edits since the last save are collected and
  reported as `unsaved`, since the folder somebody sends holds the saved file.
- **`job: true` answers at once with a job**, which can be cancelled. Checks read
  every file they judge, so large projects should use it.

A row that cannot be carried out has the status `blocked` and an `error` that
points at the row. `ready` says that no row is blocked, and the write refuses a
plan that isn't.

## Collecting a project

**It looks at the head of every branch**, muted parts and inactive takes
included. Versions that only undo can reach are not looked at. `project.save` is
wider: it copies the modules of every version it keeps.

`portable` is true when the plan is ready and `unresolved` is empty: the folder
is then all that the other studio needs.

### Instruments

The `instruments` field is the reply of `music.collect` for the same song. A
check covers at most 128 instruments and 256 MiB of new files; past that
`project.collect` is not ready, and the instruments must be collected in parts
with `music.collect` first. New files that hold a whole recording need
`include_recordings`.

### Modules

One row per module type that a rack uses.

| status | meaning |
|---|---|
| `builtin` | comes with the application |
| `collect` | its source will be copied to `file` |
| `collected` | `file` already holds this source |
| `update` | `file` holds an older source of the same module and will be replaced; `replaces` is its digest |
| `missing` | this studio does not have it either; unresolved |
| `blocked` | it has no source, the folder is unsafe, or two modules would share a folder |

Copies go to `modules/<name>/<name>.cpp` in the project's folder, written by the
function that `project.save` uses, so opening the project loads them. A folder
that holds another module is left alone and the copy goes to `<name>-2`.

### DSP scripts

One row per plug-in that a DSP script compiles to. The copy goes to
`scripts/<script>/<script>.cpp` in the media folder, which is the library's own
layout. A copy the project has already is `collected`. One that differs from the
library's script, which is the one that plays here, blocks the row, and so do two
scripts with one plug-in id.

**Opening a project makes the scripts beside it playable:** those in `scripts` in
the project's folder and in the media folder, after the user's library and only
while the project is open (`host/engine/src/app/project_scripts.h`). A generated
instrument's recording is found beside its script. The library wins an id, and
opening warns with `project.scripts` when the sources differ. Nothing is copied
into the library or beside the project: `dsp.write` and `dsp.edit` save to the
library, and a save into another folder warns which scripts stay behind.

### Plug-ins

Every other plug-in, by id. Only `stock` travels, because it comes with the
application. `external` (installed here), `missing` (not even here) and
`unchecked` (nothing has been scanned yet) are unresolved. Binaries, presets and
other files of the studio are never copied.

### Media

One row per file that a media source names.

| status | meaning |
|---|---|
| `present` | an ordinary file in the project's folder, with the recorded bytes |
| `external` | outside the folder, or named by an absolute path |
| `changed` | its bytes are not the recorded ones |
| `missing` | nothing is there |
| `not_file`, `unreadable` | a link, a folder, or a file that cannot be read |

All but `present` are unresolved. An absolute path counts as external even when
it leads into the folder, because it breaks when the folder moves.

Files that only a plug-in's own state names are invisible to this check.

### Writing

The order is instruments, scripts, modules. Before the first file, every file the
plan relied on must be as it was, the branch heads and the module catalogue must
be the same, and the script library unchanged. A failure part way leaves the
copies already made; the next check finds them as `collected`.

## Collecting recordings

**It works on the current branch only.** A recording that another branch names is
listed in `remaining`; switch to that branch and collect again. Earlier versions
keep the paths they had. Rewriting them all would mean rewriting history, which
is also why saving into another folder does not bring outside recordings along.

The statuses are those of [media](#media), with `collect` for an outside file that
will be copied. Two rules differ:

- A file in the folder is `present` without being read: `project.collect` checks
  its bytes.
- A source without a recorded digest gets the one of the bytes it was copied with
  (`fills_hash`).

The media folder must lie inside the project's folder without `..`.

### Copy names

The check names each copy, so the plan is the same on every system:

- The name is the original's, made portable (`paths::portableName`): without
  characters Windows refuses, dots or spaces at the ends, or a device name such as
  `CON`, and cut in front of its extension if it has more than 200 bytes.
- Names are compared without regard to ASCII case. `Take.wav` and `take.wav` with
  different bytes become `Take.wav` and `take-2.wav`, also on Linux.
- An entry of the media folder with the same bytes is used as it is, under its own
  spelling (`reuse`). One with other bytes moves the copy on to the next number. A
  link, a folder or an unreadable entry blocks the row.

Unicode case and composition are not compared. If a volume takes two such names
for one, the write notices, reports `project.stale` and leaves nothing behind.

### Writing

1. The check runs again and its hash is compared.
2. Each file is copied into `.pending` in the media folder and read back
   (`NewMedia`, as for every file a command makes).
3. Each copy gets its approved name, and the internal edit
   `project.media.collect.commit` points the sources at the copies. It checks that
   each source still names the original and that the copy holds the bytes.

With `job`, a worker does the first two on the song as it was, and the third
follows on the main thread. If any step fails or the job is cancelled, the copies
are removed and the song is as it was. No other edit can have used one, because it
gets its name only together with the edit that needs it.

The edit reads only the project's own media folder and writes no file, so a merge
may [replay it](session-model.md#merging). Undo restores the old
paths and leaves the copies, which the next check reuses. The originals are never
changed, moved or removed.

## Finding missing recordings

`project.media.locate` without a path lists the sources of the current branch whose
file is not there. With a folder it looks for each by its name, without regard to ASCII
case, in the folder and everything below it, the nearest first, and passes over folders
below it that can't be opened. With a file it takes that one, whatever its name if only
one can be meant (`source` names it).

- **A name is a hint, and the bytes decide.** A file is `found` when it has the recorded
  digest, or the same rate, channels and length where there is none. Only files with
  the right name are read.
- **`other_content`** has the name and other audio. It is used only when the caller says
  so, because trims, fades and warp markers were made for the audio that is missing.
- **A file of the media folder goes back under its own name.** That repairs every branch
  and every version, so it is no edit and undo does not take it away.
- **A file from elsewhere is copied into the media folder**, and the sources that name it
  are pointed at the copy by `project.media.collect.commit`: one step that undo reverses.
  The copy never takes the name of another file that is missing.
- What plays the file sounds again at once, and `media.located` tells the interface.

A worker does the reading and copying, and a cancelled search leaves nothing behind. The
project must have a file, since its folder is where the copies go; listing what is missing
works without.
