# Spec: rack capture of audio and CV

`rack.capture` (rack.md §7.3) prints what a rack plays. With `pitch` and
`gate` it writes notes to a MIDI item (rack.md §7.3). With `port` it writes
the samples of one output, audio or CV, to an audio item that music code
reads with `buffer.input` (music-buffers.md "Input"). This page is the
contract for the `port` form; everything it does not restate is as rack.md
§7.3 says.

## Arguments

`{rack, port, track, beats? (16), from_beat? (0), at? (from_beat), notes?,
name?, async?}`.

- `port`: an output `"mo_N.<key>"` of a module in `rack`, of any signal
  kind (audio, pitch, gate, cv, unipolar, phase). Not an output:
  `rack.port` at `/port`.
- `port` with any of `pitch`, `gate`, `velocity` or `quantize`, or neither
  `port` nor both of `pitch` and `gate`: `rack.capture_ports`.
- `track`: any track that holds items (`checkItemTrack`), the master
  included (it holds audio items).
- `notes`: as rack.probe takes it; the rack's Notes modules play it from
  `from_beat` in the copy that is rendered.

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
  `rack.capture_size` at `/beats`. A non-finite sample is
  `rack.capture_signal`.

The rack, its modules and the project's tracks are not changed by the
render; only the commit below changes the project.

## The file and the item

The samples are written as a mono, 32-bit float WAV named
`rack-capture-<serial>.wav`, first under `<media>/.rack-capture-pending/`
and moved into the media folder when the capture is attached. A saved
project stores the name relative to its media folder; an unsaved one, the
absolute scratch path (the first save moves it, as for recordings).
The internal edit `rack.capture.signal.commit` attaches it:

- a `MediaSource` with the file's `sha256` hash, `format: "wav"`, the
  project's rate, 1 channel and the frame count;
- a take named `name` (default the rack's label);
- an item on `track` placed by seconds (`placeItemSeconds`) from
  `samplesAt(secondsAt(at)) / rate` for exactly `frames / rate` seconds, so
  both ends lie on the project's sample grid.

The commit refuses a file that is missing or no longer matches its hash,
frame count, rate or channel count (`rack.capture_media`), and a project
whose rate has changed (`rack.capture_stale`). Because it stores the file
reference, undo, redo and branch replay re-attach the same file and never
render again. Undo keeps the file. A synchronous capture inside a batch or
script joins its transaction, and the file is removed if that transaction
rolls back (a later step fails, or its commit does).

The item is music input as it stands: `rangeOf` (music_input.cpp) reads
source frames `0 .. frames − 1` of a hashed mono recording at the project
rate, so `buffer.input()` returns every captured frame at `sample_rate`.

Result: `{item, take, source, position, length, signal, frames,
sample_rate, channels: 1, peak, warnings?}`; `position` is `at`, `length`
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

## Hooks for a persistent link

This command does not link the item to the rack. A later change that keeps
the captured item tied to its rack (re-capture on demand, staleness shown
on the item) needs, in this file's terms:

1. **Provenance in the commit.** `SignalCommitArgs` gains the capture's
   arguments (`rack`, `port`, `from_beat`, `beats`, `notes`) and the commit
   stores them on the take or media (a model field and schema change, with
   migration and round-trip test). The commit is the only writer, so replay
   carries the link.
2. **A fingerprint of what was heard.** `captureTargetChanged` already
   names what invalidates a capture (rack modules, FX, cables, their
   automation, timing). A link stores a fingerprint of those (as
   `upstreamFingerprint` does for consolidation) next to the provenance, so
   a query can report the item as current or changed without rendering.
3. **Re-capture into the same item.** A `rack.capture` option naming an
   existing item replaces its active take's source with the new file
   (`take.source`) instead of creating an item; `captureSignal`'s publish
   step is the place, and `music_input.cpp`'s `describeInput` then reports
   the score's bound input as `changed` through the new hash.
