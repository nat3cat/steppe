# Spec: rack capture of audio and CV

`rack.capture` (rack.md §7.3) prints what a rack plays. With `pitch` and
`gate` it writes notes to a MIDI item (rack.md §7.3). With `port` it writes
the samples of one output, audio or CV, to an audio item that music code
reads with `buffer.input` (music-buffers.md "Input"). This page is the
contract for the `port` form; everything it does not restate is as rack.md
§7.3 says.

## Arguments

`{rack, port, track, beats? (16), from_beat? (0), at? (from_beat), notes?,
name?, async?, link? (false)}`.

- `port`: an output `"mo_N.<key>"` of a module in `rack`, of any signal
  kind (audio, pitch, gate, cv, unipolar, phase). Not an output:
  `rack.port` at `/port`.
- `port` with any of `pitch`, `gate`, `velocity` or `quantize`, or neither
  `port` nor both of `pitch` and `gate`: `rack.capture_ports`.
- `track`: any track that holds items (`checkItemTrack`), the master
  included (it holds audio items).
- `notes`: as rack.probe takes it; the rack's Notes modules play it from
  `from_beat` in the copy that is rendered.
- `link`: keep the take linked to the rack (below, "Linked captures").

## What is recorded

The command renders a copy of the session in which a new Out module, its
`l` input cabled from `port` (`r` normalled to `l`), is the record input of
a new channel with no items, chains or console curve (the copy's console
encode and decode are linear). The channel's pre-fader output is rendered
offline from `from_beat` to `from_beat + beats`:

- **Unity playrate.** The master playrate is not applied
  (`applyMasterPlayrate = false`): frame `k` of the file is the port at
  project frame `samplesAt(secondsAt(from_beat)) + k`, the same at any
  master playrate.
- **Delay compensated.** The plan's PDC and output-tap trim align the
  render with the timeline to the sample, as for any track render.
- **Values unchanged.** An Out module sums a poly cable's voices and passes
  the sum linearly; the channel adds no gain, pan or console curve. CV keeps
  its units (pitch: octaves from C4; gate: 0/1).
- **Frames.** `samplesAt(end) − samplesAt(start)` at the project rate, at
  least 1 and at most 12,000,000 (`music::kMaterialFrames`, what
  `buffer.input` and music input read at once): more is
  `rack.capture_size` at `/beats`.

The rack, its modules and the project's tracks are not changed by the
render; only the commit below changes the project.

## The file and the item

The samples are written as a mono, 32-bit float WAV named after the rack
(`Bass capture.wav`, with a number where that is taken), first under
`<media>/.pending/` and moved into the media folder when the capture is
attached. A sample that is not a number fails the capture
(`render.nonfinite`). A saved
project stores the name relative to its media folder; an unsaved one, the
absolute scratch path (the first save moves it, as for recordings).
The internal edit `rack.capture.signal.commit` attaches it:

- a `MediaSource` with the file's `sha256` hash, `format: "wav"`, the
  project's rate, 1 channel and the frame count;
- a take named `name` (default the rack's label);
- an item on `track` placed by seconds (`placeItemSeconds`) from
  `samplesAt(secondsAt(at)) / rate` for exactly `frames / rate` seconds, so
  both ends lie on the project's sample grid.

The commit refuses a file that is missing (`media.missing`) or no longer
matches its hash, frame count, rate or channel count (`media.changed`), and a project
whose rate has changed (`rack.capture_stale`). Because it stores the file
reference, undo, redo and branch replay re-attach the same file and never
render again. Undo keeps the file. A synchronous capture inside a batch or
script joins its transaction, and the file is removed if that transaction
rolls back (a later step fails, or its commit does).

The item is music input as it stands: `rangeOf` (music_input.cpp) reads
source frames `0 .. frames − 1` of a hashed mono recording at the project
rate, so `buffer.input()` returns every captured frame at `sample_rate`.

Result: `{item, take, source, position, length, signal, frames,
sample_rate, channels: 1, peak, linked?, warnings?}`; `position` is `at`, `length`
the item's beats, `signal` the port's kind, `peak` the largest magnitude
(rounded to 1e-4). Render warnings (missing plug-ins) are passed on.

## Async, cancellation and staleness

As rack.md §7.3: `async: true` returns `{job}`, renders an immutable
snapshot with a snapshot plug-in catalogue, and posts one undoable edit.
Async is refused inside a transaction (`batch.not_transactional`); the
synchronous form joins it. The target checks are rack.md §7.3's, with the
overlap span being the item's own seconds, plus a changed media folder
(a save-as) as `rack.capture_stale`. A cancelled, stale or failed capture
removes the file it wrote; nothing is added to the project.

## Linked captures

*ADR-0156, rack.md §7.4.* With `link: true` the commit also stores the
take's `rack_capture` (session-model §1.5, schema 2.29) with `kind: "audio"`:

- `ports: {audio: port}`, exactly that one role, and no `quantize` (the
  model refuses either otherwise); `rack`, `from_beat`, `beats` and `notes`
  as captured. `at`, `track` and `name` are the item's and are not kept.
- `output_hash`: the WAV's file hash, the `MediaSource.hash` the commit
  attaches. The session refuses an `audio` link on a take whose source is
  not a media source, as it refuses a `midi` one on a take without MIDI.
- The four fingerprints of rack.md §7.4, computed against the snapshot the
  samples were rendered from (an async capture's included).

The commit is the only writer, so undo, redo and branch replay carry the
link with the file. The listing, its `status` and `state_hash`, its
guards and `rack.capture.detach` are rack.md §7.4's; for this kind:

- **Edited** means the take's source is no longer the file the capture
  wrote: its media hash differs from `output_hash` (another file was
  attached, consolidated or relinked to different bytes). Item edits
  (position, length, fades, gain) and take settings (play rate, offset) do
  not count. Refresh refuses an edited take unless `discard_edits: true`;
  detach keeps it as it is.
- **Consumers** (`consumers`): scores whose saved input came from the
  item or holds its file's hash (`via: "music_input"`, `status` as
  `music.list` reports the input), and routes from the item's track into a
  rack's In module (`via: "route"`).

`rack.capture.refresh` on an audio link renders as this command does from
the link's arguments, with the link's own item muted in the copy, into a
new file. On the main thread it moves from `.pending/` into the media
folder and the internal
`rack.capture.refresh.commit` gives **the same take** a new media source
for it, with the link refingerprinted against the rendered state (it reads
`current`). The item keeps its place, length and take settings; when the
window's frame count changed with the timing, the item is not resized.
The replaced media source stays in the pool and its file on disk, so undo
restores it. The commit stores the file's reference, as
`rack.capture.signal.commit` does, and verifies it (`media.missing`,
`media.changed`, or `rack.capture_stale` when the
project's rate changed), so redo and branch replay attach the same file and
never render. Result: `{take, item?, source, frames, sample_rate, signal,
peak, discarded_edits?, warnings?}`.

A refresh's file lives and dies with its commit, as a capture's does: a
cancelled, stale (`expect_hash`, a changed state hash, project, branch or
media folder) or failed refresh removes it, and a synchronous refresh that
joins a batch or script removes it if that transaction rolls back. A
score that read the old file keeps it, and its input reads `changed` until
it is revised.
