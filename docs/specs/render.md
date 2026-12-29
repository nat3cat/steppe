# Rendering and freezing

How audio is made faster than, or without, a device: mixes, stems, regions, listening renders, performances of
the launcher, and freezing a track. Why it works this way is in
[ADR-0055](../decisions/0055-render-settings.md) (settings) and [ADR-0054](../decisions/0054-freeze.md)
(freeze). The commands with their arguments and results are in
[render.md](../../skill/generated/engine/render.md). The saved settings are a part of the project, with its history.

| Part | Where |
| --- | --- |
| one offline pass over a plan | `host/engine/src/playback/offline.cpp` |
| the session of one track, or without a track's effects | `host/engine/src/render/render_view.cpp` |
| which files, which settings | `host/engine/src/render/render_plan.cpp`, `render_settings.cpp`, `render_args.cpp`, `render_names.cpp` |
| running it, and what happens to the samples after the pass | `host/engine/src/render/render_run.cpp`, `render_chain.cpp`, `render_metadata.cpp` |
| a performance of the launcher | `host/engine/src/render/render_performance.cpp` |
| freeze | `host/engine/src/render/freeze_commands.cpp` |

## The pass

`renderOffline` compiles a plan of its own with plug-ins of its own. It never touches what plays, and several
renders can run side by side.

- **The same project and settings give the same bytes**, for any number of threads and on every run. Nothing
  reads the clock, and dither is seeded from the project.
- **It is what the device would play** ([the promise](realtime.md#the-promise)), unless the settings ask for
  `plugin_quality: export`. Plug-ins and rack modules are then told that a file is made, before they are
  activated, and one that has a better quality for that uses it. They aren't told otherwise, since they would
  sound different from what was mixed. One that can only run in real time is never told. Only the files of
  `render.mix`, `render.stems` and `render.regions` can be asked for this. A listening render, a comparison, a
  freeze, an analysis and a capture are always as played.
- **The renders of one job share their sources** (`RenderHost`). What
  [goes through one stretcher](playrate.md#stretched-together) is stretched once for all stems, although each of them
  plays one file of it, and what the project plays at the moment isn't prepared again.
- A render begins as a seek to its start does: with the notes and controllers that
  [hold there](midi.md#starting-in-the-middle), the notes from their attack. Tails of what sounded before aren't
  heard.
- Launcher clips are compiled only when a performance is asked for.

**It fails rather than write something wrong.** A plug-in that reports an error, gives NaN or infinity,
crashes or misses its deadline ends the render with `engine.process_error` or `engine.fx_failed`, and no file
is written. While playing, the same plug-in would be passed over. One that had already failed before the
render is passed over with a warning.

**It can be stopped at any time.** The pass looks between blocks. A render that waits for a bridged plug-in
can't look, so a watching thread kills the render's own bridges, and the wait ends. Whatever fails because of
that, the answer is `job.cancelled`. A bridged plug-in gets 60 s for a block here instead of the short limit
it has while playing.

A job that ends early keeps the files it finished and lists them. One that ends on another branch than it began on
does too, but fails with `render.stale_target`: nobody should take its file for what is open now.

**A render has no length of its own.** The pass hands its sound over a run of frames at a time, so what a file takes in
memory doesn't grow with it. Only what a file can hold ends it: 2^34 frames (99 hours at 48 kHz, `render.budget`), and
4 GiB for an AIFF (`audio.encode`). What the disk has no room for is refused before anything is rendered
(`render.space`).

## From the pass to a file

Each file goes through these steps, in this order (`RenderSound`):

1. the range and its tail, at the project's rate;
2. for a seamless loop, the tail added onto the start;
3. a change of sample rate; mono;
4. normalizing: one gain for the file, or the gain of the master's mix for all stems (`scope: master`);
5. the true-peak limit;
6. trimming silence;
7. for each output: its own rate, dither, encoding, metadata.

Each step reads the one before it a run at a time, and works out what it is asked for. One that needs the whole sound
first, such as a gain from its loudness, reads it once more. The sound itself, the limiter's result and a sound with
another rate are kept in an [`AudioStore`](core-analysis.md#sound-files), which goes to the disk when it is long. The
result is, bit for bit, what the same steps give over a sound in memory
(`host/engine/tests/render/test_render_chain.cpp`).

- **Settings come from** the arguments, then the project, then the user's default, then the built-in one. An
  object is taken whole, never merged. "None" is a setting too: null for the true-peak ceiling, `{}` for the
  metadata and the matrix. Arguments aren't saved. Settings that contradict each other are refused
  as `render.args`, with the place the wrong one came from. Settings that only concern another kind of source
  are ignored.
- **What was asked for is checked on what was written.** With a loudness target or a true-peak ceiling, each
  output is measured again, lossy ones after decoding.
- A queued render keeps the version *and* the settings it was queued with.
- Existing files are treated as `if_exists` says, and `render.dry-run` names the same files as the render
  will.
- Files that can't contain audio, such as the stem of a rack's empty channel, are left out and listed, unless
  they were asked for by name.

### File names

A pattern names the files, for example `{project}-{track|lower}-{region_number:02}`. The tokens are `project`,
`version`, `branch`, `track`, `track_number`, `folder_path`, `region`, `region_number`, `marker`, `item`, `take`,
`start:beats`, `start:seconds`, `start:timecode`, `date:YYYY-MM-DD`, `time:HH-mm-ss`, `counter`, `format`,
`sample_rate` and `bit_depth`; numbers take a width (`:02`). Filters are `lower`, `upper`, `max(n)` and `replace("a","b")`.

- **Only the pattern and `folder_path` make folders.** A `/` in the name of a track becomes `-`, as does every character that some system
  refuses, so the same project gives the same names everywhere.
- `branch` is the branch that was asked for, else the current one. `branch_name` says what it is for a version of
  another, such as one that was deleted.
- A token without a value takes the separator beside it along.
- With several outputs, tokens about the format speak of the first. A later output with the same extension gets a suffix.
- Two files that would have one name, also through a linked folder, are refused before anything is rendered.

## Stems

**A stem on its own** is the track's signal after its fader, without the master. The render keeps the track,
what feeds it, and what modulates any of those; the last are needed but not heard. A console-encoded signal is
decoded.

**A stem through the master** is an exclusive solo, by the rules of playback: the track, its contributors, and
its path to the master. Other solos are ignored, mutes are kept, and side-chains go on driving their effects.

A master's own items are only in that master's mix.

## A performance

A render plays the arrangement unless it is given a *performance*: the running or last
[capture](launcher.md#capturing-a-performance), a given object in the same form, or what the launcher plays at
this moment (`from: "launcher"`, laid over a range of beats). The result contains the performance it rendered,
so that it can be rendered again.

- The range is the performance's own. It can't be combined with bounds, regions or a seamless loop.
- Launches carry song frames. Each switches on the first stream frame whose song position reaches it, the same
  rule by which it was [placed](launcher.md#under-a-master-playrate) while playing.
- A launch is of a track and a clip, whatever ids they have in the version that is rendered.
- What can't be replayed exactly is refused: a launch of what that version hasn't got, a looped performance
  under a master playrate, or a capture made at another sample rate. `launch.commit` can still convert the
  last.

### As heard

`as_heard` says whether the file is, bit for bit, what the listener heard. If it isn't, `not_heard_because`
lists why, always in this order:

| Reason | When |
| --- | --- |
| `began_mid_run` | the capture didn't begin where playing started |
| `began_in_note` | it began inside a note, which the render strikes there |
| `edited_during` | something other than a launch changed the plan |
| `playrate_changed` | the playrate was moved, or followed an external clock |
| `live_input` | a track heard MIDI or audio from outside |
| `dropout` | the device or the renderer missed a deadline |
| `launch_unsettled` | it isn't certain that one of its launches [was heard](launcher.md#heard-or-not) |
| `launch_unlogged` | the report of a launch was lost |
| `plugin_failed` | a plug-in failed, or had failed before |
| `ended_by_engine` | the engine or the device stopped, and ended it |
| `other_version` | another version of the project is rendered |
| `given` | the source is an object given in the call |
| `from_launcher` | the source is what the launcher plays now |
| `plugin_quality` | plug-ins are asked for their quality for files |

A caller that asks for `as_heard: true` is refused with `render.not_as_heard` instead. `render.dry-run`
answers the same question without rendering. `launch_unsettled` may go away when the transport has settled; all other facts
are fixed when the capture ends.

`host/engine/tests/render/test_render_performance.cpp` holds renders of captures against what was played.

## Errors

A client puts an error into its own words from the code and the path, never from the hint. So every command
lists all codes it can answer, including those of the steps below it. A test reads the sources that each
command reaches and compares (in `host/engine/tests/render/test_render_performance.cpp`). An error in the user's
saved default has its path under `/default`, in a preset under `/name`.

## Listening renders

`render.audition` makes one short file for listening: a range, perhaps with some tracks alone, or two versions
one after the other. It isn't an edit and leaves no undo step. It has no normalizing, limiting or trimming,
since it is meant to be compared.

## Freeze

`track.freeze` records what a channel's own part of the plan gives, up to just before its fader, and plays
that instead. Items, take effects, inserts and auxiliary channels are in it, and what other tracks and racks send
in: notes and keys. Fader, pan, outgoing sends and routing stay live.

- **What a send takes before the effects is in the same file**, if the track has such a send (or key) when it is
  frozen: as many channels again as the track has, after them. They lie at the song's own time, while the chain's lie
  its latency later. A send that a frozen track gets later finds nothing there of its items. `route.add`, `route.set`
  and the plan say so (`freeze.pre_fx`), and freezing it again puts them in.

- **The whole project's schedule is used**, and the latency the chain had is kept as a number, so nothing
  around the track moves. Its automation stays aligned too.
- **The recording starts at the song's beginning and ends when it is quiet**: a second after the last sample over
  −120 dBFS on any channel, and at least a second after the last item on the track or on one that feeds it
  (`tracksInto`). For an echo that comes later, the render listens until the tail that the plug-ins report is over. If
  they report an endless one, which is also how a plug-in says that it doesn't know, it listens until ten seconds
  were quiet. What still sounds after two minutes of that, or after ten where a tail was reported, refuses the freeze.
- **The originals stay in the project**, with their settings. The frozen plan contains neither items nor
  plug-ins of the track. The instances go once both executors have left the last plan that used them. A rack
  on the track is not frozen; it is locked.
- **It is published as one edit, if it is still true.** The render takes a while. Before the edit, the head of
  the project is checked again: the same sources, the same files, the same position in the schedule. Other
  edits made meanwhile don't matter.
- **What would change its content is refused** while it is frozen: the content itself, tempo, meter, the
  project's sample rate and the master playrate. Unfreezing first checks that the original can be built, and
  is refused if a plug-in is missing, rather than leaving a silent track. If the recording itself is missing, the rest
  of the project plays and `engine.status` names the track. A render is refused.
- **A route into the track or its plug-ins is part of the print and locked; the track it comes from is not.** Later
  edits there change nothing here, and removing it takes the route along. `freeze.sources` names those tracks. In the
  plan a key into a frozen track has no edge, since there is no stage to key. Notes still come in, for the track's
  MIDI sends.
- It accepts only disarmed channels, at a master playrate of 1, that no device plays into: neither directly nor
  through a track that is armed and monitors its input.

Freeze keeps a performance, not a plug-in's state. A plug-in with random content, or one that reads files of
its own, can sound different when it runs again.

**New media** made by freezing, consolidating, mixing down or applying effects is written while it is rendered, synced
and hashed in the media folder's `.pending` folder, and the edit only renames it. The main thread never waits for a long
file. A job that is cancelled, and a script that is rolled back, remove theirs.

Each job has a folder of its own in there, with a lock it holds while files wait. Opening a project removes the folders
that a crash left: those with files and a free lock. A folder that cannot be judged by its lock goes when it is a day
old. So a second copy of the app with the same project open keeps what it is writing.
