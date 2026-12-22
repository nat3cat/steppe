# The engine: from a session to sound

How a version of the project becomes a *plan* that audio threads can run, what a plan promises, and how it is
edited while it plays. The other specs of `host/engine` build on this one: [who runs a plan](realtime.md),
[what moves its parameters](automation.md), [the launcher](launcher.md), [the playrate](playrate.md),
[rendering](render.md), [racks](rack.md).

| Part | Where |
| --- | --- |
| the plan, by subject | `host/engine/src/plan.h`, `plan_signal.h`, `plan_clips.h`, `plan_automation.h`, `plan_mix.h` |
| compiling a session | `host/engine/src/plan_compile.cpp`, `plan_notes.cpp`, `plan_modulation.cpp`, `clip_player.cpp` |
| latencies, buffers, starting plug-ins | `host/engine/src/plan_prepare.cpp`, `buffer_pool.cpp` |
| running one block of a node | `host/engine/src/plan_process.cpp`, `plan_stage.cpp`, `plan_events.cpp`, `plan_takes.cpp` |
| faders, pans and console stages | `host/engine/src/strip.h`, `pan.h` |
| locating, carrying state into the next plan | `host/engine/src/plan.cpp`, `plan_carry.h` |
| edits without a new plan | `host/engine/src/mix_runtime.cpp` |
| plug-in instances | `host/engine/src/instance_pool.cpp` |

## What a plan is

A plan is compiled on the main thread from one version of the session, for one sample rate and one largest
block. It owns or leases everything it plays, and its graph never changes afterwards. An executor changes only
the running state in it, and only of the nodes it runs.

- **The audio path finds everything ready**: buffers, cursors, room for events and for the voices that can
  overlap. A block that needs more than was reserved drops and counts, and never allocates.
- **The same session gives the same plan.** `dumpPlan` (`host/engine/tests/plan_dump.h`) writes out every
  field. A field that is added doesn't compile there until someone says whether it belongs to the plan or to
  its running state. Tests compile each plan twice and compare.
- **A plan must be playable, so a compile either succeeds or changes nothing.** What can't be played as asked,
  but can be left out, is a warning: a missing plug-in passes its input through, with the latency it is known
  to have.

## The graph

Each strip and each rack is a node. A node runs when its sources have run.

| strip | order of its stages |
| --- | --- |
| channel | inputs and live input → items → effects → mono, polarity → pan, fader, mute → console encode |
| buss | sum → console decode → effects → mono, polarity → pan, fader, mute → console encode |
| master | sum → console decode → effects → mono, polarity → gain, balance → its own items |

Taps are taken before the effects, before the fader and after everything.

**The invariants of a mix**, checked by an assertion when a plan is compiled in Debug builds and by the fuzz
test of strips:

- Into a buss or a master goes only encoded signal, and it is only summed, mapped to channels and delayed on
  its way ([ADR-0019](../decisions/0019-console9-strips.md)). A send that can't share its source's encoded
  output has an encoder of its own. Mono and polarity never sit between an encode and a decode.
- A send from a rack is linear. It is added after the decode of the strip it goes to.
- A node adds its inputs in a fixed order (by source, then by edge) after all of them exist. Nothing is ever
  accumulated from two threads.
- A fader, a pan or a mute that changes ramps over 10 ms. One that doesn't is a constant for the block. Both
  paths give the same samples.

**An item** plays through its take's effects and envelopes, then its fades. A looping take wraps its offset,
and MIDI notes held across a loop or the item's start are struck there and end where they should. A take's
`pitch` envelope can only come from a file, and isn't played.

**A stage** runs one plug-in with dry and wet, bypass, pins and oversampling.

- Bypass keeps the latency. The plug-in goes on until it has faded out.
- A mono plug-in hears `(L + R) / 2` and is copied to both sides. Another layout that doesn't fit is passed
  over, with a warning.
- *Parallel* stages hear the same input and are summed, each delayed to the slowest.
- Oversampling has its own latency, padded so that the whole stage delays by whole samples.

## Latency compensation

What is known in advance is read *earlier*, instead of delaying everything else
([ADR-0051](../decisions/0051-read-ahead-latency-compensation.md)).

`solveLatencies` first goes forward and finds when each node's signal can arrive. Then it goes back from the
masters and gives each node its **shift** `S`: how far the node's own clock stands behind the engine's
position. For an edge from `u`, tapped `a` samples into its chain, to a point `b` samples into the chain
of `v`:

- `S(u)` is the smallest of `S(v) + b − a` over all its edges;
- the edge delays by what is left, `S(v) + b − S(u) − a`, which is never negative.

What follows from it:

- **Everything in a node uses the node's shift**: items, notes, envelopes, launches and the transport that a
  plug-in sees. Each stage adds the latency of those before it. A take's effects run ahead of their track by
  their own latency.
- **Live input isn't delayed** for the sake of other tracks. It meets only the latency of its own way.
- **All masters share one latency**, the largest, and reach the device together. Each starts at its own shift.
- **Arming or monitoring a track changes no shift**, only who runs it.
- The schedule doesn't depend on how far the renderer is ahead. A latency longer than that needs nothing
  special.
- Around the loop's end, a take that runs ahead reaches the end early. It ends its notes and takes those of
  the loop's start there, so they are heard on time in every pass. This needs a loop longer than the take's
  latency.

An effect set to `pdc: ignore` is left out of the solve and really is late. Input effects are outside it; the
recorder removes their latency from the file.

**When a latency changes while playing**, the plug-in is taken out of both executors by one plan, restarted
with its state kept, and put back by the next, which has the new schedule.

## Notes

`plan_notes.cpp` compiles the notes of items and clips into timed events and gives every sounding note a
*source*: the address of the note in the project. By it, an executor knows a held voice again in the next
plan.

- An event in one block is ordered by time; at the same sample, note-offs come before note-ons.
- A running id is given to each strike. Its note-off, expressions and
  [turns](../decisions/0133-playing-a-turn.md) carry that id.
- **An edit doesn't cut a note that is still there.** Voices are matched by source; among notes at the same
  address, first by equal content, then by length. A note whose length changed ends at the new end. One that
  is gone ends at once.
- **Turns** (offsets of a parameter within one note) are resolved to the instrument's parameter at compile.
  They are sent with the strike, last through its release and are added to the knob, so automation stays
  audible. Live keys and MIDI sends carry none. One that finds no matching parameter is a warning and stays in
  the project. A strike and its turns fit into one block's events together or not at all.

## Editing a running plan

`Engine::load` gets a new version of the session. It either changes the running plan or makes a new one
([ADR-0060](../decisions/0060-live-edits.md)).

| kind of edit | what happens | heard |
| --- | --- | --- |
| names, colours, markers, notes, layout | nothing | – |
| levels, pans, mute, solo, wet, bypass, VCAs, depth of a modulation, a rack's knobs | a new bank of values (`MixSlots`) | in the next block of each executor, as a ramp |
| an effect's patch | given to the plug-in | in its next block |
| the scalar playrate | [a queue for each timeline](playrate.md#moving-it-while-playing) | as a glide |
| everything else | a new plan | behind what has been rendered ahead |

**The test is conservative.** `classify` takes the old object, copies the fields it knows onto it, and
compares the whole with the new one. A field or a kind of object that is added to the model later compiles
until someone adds it there. An edit of two kinds compiles, so that both halves are heard together. Only what
nobody hears may accompany any other.

An edit that would be right but not *equal* also compiles:

- a value that the callback and the renderer both read, since they would apply it at different moments;
- the patch of a plug-in that is automated or modulated, or that answers with a new latency, ports or
  parameters;
- keys and chords, when something [follows](launcher.md#following-the-harmony) them.

**A bank is read whole or not at all.** There are four. The main thread writes one that nobody reads and
publishes its number and version as one word. An executor pins it, looks at the word again, and copies it only
if it is still the same; otherwise it keeps the values it has until the next block.

What is heard is what a compiled plan would have played from the same block. `test_mix_edits.cpp` and
`test_patch_edits.cpp` compare them.

## From one plan to the next

A new plan is compiled beside the running one, which goes on playing.

**Taken from the old one while compiling:** plug-in instances, decoded audio, and the memory of plans that
nobody runs any more. Recycled buffers are cleared, so their history can't be heard. An instance stays as long
as the effect's plug-in and isolation are the same.

**Taken over by each executor as it [adopts](realtime.md#taking-over-a-plan) the plan**, matched by id:

- ramps of faders, wet levels and console stages, and what a knob or an envelope sent last;
- held notes and voices, by source;
- histories of delays, if both ends and the length are the same. If the length changed, it starts empty;
- converters of the playrate, and what the launcher plays.

So an edit elsewhere in the project is not heard at all. A structural change, such as an effect put into a
chain, switches at the block without a crossfade.

**An instance is pruned** when no session and no plan needs it any more. An effect whose plug-in was exchanged
ends its old instance when the project changes, also while the engine is stopped. Settings that a plug-in
hasn't reported yet are asked for before it goes. If it refuses, it stays.

**A seeded soak test** (`engine-plan-soak.tests`) edits while a paced device plays in both executors. After
each settled edit it compares a window with a fresh render, bit for bit, and it checks that plans, instances
and modules are given back. Its switches are in [the fuzz README](../../tests/fuzz/README.md).

## Time

The plan carries the project's tempo map, from beats to samples. Positions are whole samples; beats are
derived from them at each block and never added up. Conversions stop at the limits of their types instead of
overflowing. A block that would cross the loop's end is split there.

At a sample rate other than the project's, the engine compiles for the device's: positions are kept in
seconds, media is resampled and plug-ins run at that rate. Renders use the project's.

## Parts that belong elsewhere

These sections belong to specs that [docs/README.md](../README.md#specs) names and that don't exist yet, or to the
manual. They stay here until they are moved.

### Media, recording, device handling

- **Media cache**: decoded and resampled audio (Signalsmith-quality
  resampler or the audio-file polyphase resampler), in memory and keyed by
  media identity, engine rate and playback variant (implementation notes below).
  Disk backing under `$XDG_CACHE_HOME/<slug>/media/` and streaming readers
  prefetching on I/O threads into per-item rings (default 1200 ms like REAPER's
  media buffer) remain planned.
- **Peaks**: min/max pyramids built on I/O threads, cached by content hash,
  never in project diffs.
- **Content hash**: `MediaSource.hash` is `"sha256:<hex>"` of a file's bytes —
  read with the file when it is imported (`item.add`, media import). Recording
  stop drains capture and closes the WAV (final header sizes only); it commits
  takes immediately as one "record" undo step with empty hashes. An existing
  job worker rereads the closed file, then a worker finalizes its sidecar at
  the current location (including a first save moving scratch media). The
  model-thread completion fills matching media in every stored version without
  changing version IDs, object revisions or undo/redo history; already leased
  snapshots stay immutable. Transactions opened before completion retain the
  hash on commit. If the originating branch has undone/deleted the take, or the
  project was replaced, the update is dropped. A save while the job is pending
  writes a valid empty hash. A first save closes the worker's reader of the scratch file while it
  removes the file (a file that is open cannot be removed on Windows) and the worker reads it
  again from the new place, so the hash still arrives; the decode worker that prepares media for
  the plan is stopped for the move and asked again after it, and so is a file audition's decode.
  A reader outside the engine registers with `EngineApp::addScratchReader`: the save calls it,
  after the project points at the copies and before it removes the files, with the scratch media
  folder; it returns once it has let go of every file there and gives back what the save calls
  when it is done (the GUI's peak worker: `PeakService::holdUnder`). Readers on other threads
  (offline render, freeze, consolidate and analysis jobs) are not held: each has a file open only
  while it decodes it. Hash/read/sidecar failures leave it empty and emit
  `bus.post_failed` with a structured error. Adding the same bytes again reuses
  a media source whose hash is already known. Metadata for an import comes from the container's header
  (`audio::inspect`), never a decode: adding one file to many items costs one
  header read at a time. Projects saved before the hash existed keep their empty
  hashes (the peak cache falls back to path + size + mtime); adding one of their
  files again reuses its source — the path and the header it was added from
  decide — and fills the hash with the bytes now on disk, so such a project
  converges instead of growing a second source for one file. A file is hashed
  the same way when it is recorded.
- **Recording shutdown**: `Engine::stop()` joins the audio executors and writer,
  retaining finalized audio and MIDI takes for one subsequent `stopRecording()`
  call. `EngineApp::stopEngine()` (including device restart and destruction)
  retrieves and commits them as one record undo step after the engine is gone;
  commit failures emit structured `record.error`. Headless MCP EOF/error and
  socket-loop shutdown explicitly stop the engine while the session and bus
  still exist. This does not save a project: clients must stop recording and
  save before disconnecting to retain MIDI/session edits across process exit.
  Audio WAVs and placement sidecars remain recoverable, and so do MIDI takes
  through their journals (ADR-0080). Forced termination cannot execute this
  shutdown path.
- **Recording admission**: an armed track with `record.mode: output` fails
  `transport.record` with `record.output_unsupported`, its `/tracks/<id>/record/mode`
  path, and a hint to select input mode. This check runs before any recording
  files are created, including files for other armed tracks. Existing projects
  with output-mode settings still load; output recording is not supported yet.
- **Recording**: RT thread writes input frames into large preallocated SPSC
  rings (≥ 10 s); an I/O thread writes them to WAV/RF64 files incrementally,
  rewriting the header every 5 s so a crash leaves a valid file up to the last
  flush. Targets reserve their sanitized track/take stems with ASCII case folding
  before any files are opened, so simultaneous names cannot collide on
  case-insensitive filesystems. Existing WAV, sidecar and audio/MIDI journal entries
  also reserve their stems. A sidecar per file records its track and start;
  `project.recover` repairs the header to cover everything on disk and places
  takes a crash left out, clipping placement to trusted journal/sidecar progress
  when present (ADR-0014/0082). Repair checks both RIFF and data byte
  counts against the whole frames physically present, including a torn size
  whose rounded-down frame count already matches; partial trailing frames are
  not included in either repaired size. Punch in/out and loop recording (one take per pass; a pass over an existing item is a take of
  it, heard where it was recorded through a `take.comp` made in the commit's transaction,
  ADR-0103: `record.commit` carries `stack`); MIDI recording
  into MIDI takes, each journaled for crash recovery (below). Audio ring overflow becomes equal-length silence at its file
  position and is still reported; loop run positions remain in file-time units.
  Disk and periodic header errors stop only the failing target and retain that
  target's first error. Loop and seek segment transitions stream from the audio
  thread to the writer through a preallocated 4096-entry SPSC ring
  (`kSegmentRing = 4096`, ADR-0111), drained into `segments_` and appended to
  audio/MIDI journals on each writer pass (removing the fixed 4096-pass total
  cap while the writer keeps up). If the ring overflows, the audio thread sets
  `runsFull_` and `segmentOverflowPending_`, wakes the main thread and stops
  adding new audio/MIDI input while retaining prior passes; `Recorder::takeErrors()`
  immediately surfaces `recording.loop_runs_full` during capture, and `finish()`
  / `placeMidi()` also attach it as `failure`/`error` (unless an earlier track
  failure exists) and in `warnings` for the commit. `placeMidi()` locates
  segments in `O(log S)` via `std::upper_bound`. Sidecars require
  `supple.recording/1.0`, `1.1` or `1.2`, a track id, a positive finite sample rate, and complete,
  ordered loop runs beginning at file frame zero, with the loop range they were
  recorded in, or `[0, 0]` when seeks split the runs while no loop was active
  (an inactive loop range is never recorded); invalid sidecars return a
  structured error and must be skipped during recovery. `readSidecar()` caps
  recovery reads at 256 MiB (`readJournal()` keeps 1 GiB). The writer persists
  finalized placement sidecars (all drained segments and final `frames`) before
  `finish()` returns, off the main thread; placement sidecars survive pending
  hash jobs, and background finalization adds an optional `hash` without
  changing their recovery contract.
- **Streaming RF64** (ADR-0082): new audio takes reserve a 28-byte JUNK payload
  in their 80-byte RIFF header. A take crossing the 32-bit size limit promotes
  that space to ds64 and becomes RF64 in place, without moving samples or
  stopping capture. Recovery reads/repairs old 44-byte recordings and new
  RIFF/RF64 recordings, including bytewise-torn promotion FourCCs in the
  otherwise unchanged fixed layout. Decoding, metadata
  inspection and media import accept RF64. Tests inject a small size threshold
  or use sparse files, without writing a 4 GiB audio payload.
- **Authoritative punch placement** (round-18 correction): audio/MIDI journal
  version 1.1 records `punch: {enabled, start, end}` in the header, in the take's
  sample-rate frames. Coordinates are nonnegative and at most 2^48; an enabled
  range increases. Mid-take punch edits retain ADR-0015's commit-time behavior:
  the writer snapshots the latest model setting off RT and includes a changed
  punch in the same complete progress record as captured/physical frames.
  A torn or invalid progress line advances neither frames nor punch. Normal
  stop takes the final snapshot; recovery uses the last trusted one, never
  the recovering app's transport setting. Version 1.0 journals load with punch
  disabled. Final sidecars 1.2 persist the same punch and trusted frame bound;
  sidecars 1.0/1.1 remain readable with punch disabled. Hash completion and
  retirement preserve it. Mixed recovered punches are logged as contiguous
  `record.commit` groups within one undo transaction, using its existing punch
  arguments; history replay therefore retains each take's placement.
  `RecordedPunch` carries `{enabled, start, end}` in recording-rate samples.
  `Engine::startRecording(targets, punch = {})` starts with disabled punch by
  default; `setRecordingPunch(punch)` is model-thread-only. The recorder's
  model/writer mutex protects only the small punch snapshot, never file work;
  the callback never accesses it. `RecordedTake::punch` preserves the final
  snapshot for deferred commit. Initial sidecars 1.2 omit the trusted frame
  field until finalization; failed finalization therefore cannot retire a journal; the journal supplies live progress. No other non-model
  placement input is omitted: start/rate, latency-adjusted runs, initial loop,
  physical frame extent and MIDI input clocks are already persisted.
- **Audio placement journals** (ADR-0082): each WAV owns an exclusively
  created `<stem>.audio.jsonl`, schema `supple.audio-recording/1.1` (legacy 1.0 still loads). The shared
  MIDI journal reader/writer handles header, append, flush/sync and torn tails.
  Its header has `track`, `sample_rate`, `start_sample`, `latency`, `channels`
  and the initial `loop` and `punch`. Runs use the same captured-frame clock as MIDI;
  progress is `{"captured": n, "frames": f}`, where `f` counts complete WAV
  frames actually written (including rendered-input padding/trim). The writer
  flushes audio before progress, and syncs data/header before the journal at
  each five-second checkpoint. Audio journal failure stops that target and
  reports `record.error`; healthy targets continue. Recovery lists the WAV,
  clips placement to min(physical frames, last complete journal progress),
  and uses stop's initial start/latency/run rule. Extra WAV frames are kept,
  never guessed into an unknown placement. Loop-range changes retain the
  initial-loop limitation of ADR-0080. Before journal retirement, a final
  `supple.recording/1.2` sidecar preserves the trusted `frames` bound and punch;
  legacy 1.0/1.1 sidecars still load. Hash completion preserves the bound. Save/autosave
  checkpoint the stopped audio before publishing and retire owned journals
  only after success; Save As retires its new copies, never another project's.
`RecordedTake::journal` is the owned audio placement journal path (empty if
exclusive creation failed); it is not project media and does not enter
`record.commit`. Recovery reconstructs it from the checked WAV companion.
The final sidecar 1.1/1.2 `frames` is a nonnegative clock bounded by 2^48, and
clips recovery without truncating the physical WAV.

- **MIDI take journals** (ADR-0080): each MIDI target writes
  `<media>/rec/<Track>-<n>.midi.jsonl` (created exclusively, never through a
  link; a name any entry has, a dangling link too, is not free, and a take
  whose journal could not be created names none, so nothing already there
  is ever deleted as its journal), JSON Lines with schema `supple.midi-recording/1.1` (legacy 1.0 still loads): a header object
  (`track`, `sample_rate`, `start_sample`, `latency`, `device`, `routed`,
  `shift`, `loop`, `punch`), then events `[at, status, data1, data2]` (plus `route`,
  `voice` for Note Out voices; `at` in captured frames), `{"run": [captured
  frame, timeline]}` per loop wrap or seek, and `{"captured": n}`. The audio
  thread pushes to the MIDI rings and segment transition ring and stores how
  far capture got (one atomic store); the writer thread drains them and appends
  to the journals every 20 ms, flushes to the OS each pass and fsyncs every 5 s. Loss window: about 20 ms
  on a program crash (more only if the writer fell behind, up to the
  4096-event ring), 5 s on a system crash. Readers drop a torn last line and
  everything from the first line that does not read, or that holds what the
  writer cannot write: an event that is not a channel message (status
  0x80..0xEF, 7-bit data), a device event in a take with no device, a Note
  Out event in one that is not routed, a voice outside 0..2^31-1, or a
  clock (`at`, a run, `captured`) beyond 2^48 frames. A header whose clocks
  are beyond that (or `latency` negative, or a loop that is neither `[0, 0]`
  nor increasing), or that records neither a device nor Note Out, makes the
  file not a journal (`record.journal`). The bound keeps placement's
  arithmetic inside 64 bits. Stop and recovery
  place a take with the same function (`detail::placeMidi`). A journal that
  cannot be written gives the committed take a `record.journal` warning and
  does not stop the recording. The app deletes a committed take's journal
  once a save or autosave is written, where the save put it: a first save
  moves it with the media, and a save as into another folder deletes the
  copy it made there (an identical file already there is not its copy and
  stays; one a failed save as made is, and the retry deletes it, whatever
  spelling of the same file it is retried under: copies are known by file
  identity as the file system reports it, not by spelling, since a path
  through a link followed by `..` is not the path with both removed; a
  path where no file is matches no copy), leaving
  the old folder's for the old project, whose file does not hold the take. A save as into another folder waits for a running
  recording to stop (`project.recording`). Replacing a saved project without saving leaves its journals, offered on
  its next open; replacing an unsaved one without saving discards them with
  its folder (ADR-0078).
- **Recording a rack Out** (rack.md §6): an armed channel whose selected
  `record.input` is an Out module records its stereo input, after input FX
  and before its own items, inserts, fader and Console 9 encode. Arming makes
  the channel live, even with monitoring off; a non-live source rack reaches
  it through the existing audio frontier. The rack input remains audible as
  before, including when stopped or playing without recording. Armed input
  FX process this input, independently of device inputs being available.
  `RecordTarget::rackInput` selects the channel's prepared pre-FX buffer;
  `startRecording` resolves `outputShift` to its input timeline shift plus
  input-FX latency, or returns `record.rack_input` if no armed rack input
  exists in the loaded plan. The existing recorder aligns rendered input
  against its capture clock, keeps stereo float32 samples unchanged, and
  applies its normal padding, loop runs, punch, takes, sidecars, recovery
  and undo rules. Input-FX warm-up is dropped and an unavailable final tail
  is padded, just as for device input FX. Without input FX, its recorded
  musical span is bit-identical to the offline rack output.
- **Recording MIDI sends** (rack.md §6): an armed `midi_overdub` or
  `midi_replace` channel records every MIDI send or Note Out route delivered to it,
  after channel filtering/remapping, mute and compensation. Its selected
  MIDI input device may record alongside those routes. An instrument and a
  device record-input route are optional. Arming makes the destination and
  its MIDI sources live, including with monitoring off. Each node has
  preallocated storage of delivered events; the callback copies it into
  the existing per-track MIDI recording ring. A missing instrument still
  consumes the routes and records them.
  `RecordTarget::Midi::routed` enables these events; `startRecording` sets
  its `shift` from the destination node's timeline shift, or refuses with
  `record.midi_route` if the target is not live in the loaded plan. The
  internal events use processing position minus that shift; device
  events retain their own round-trip correction. A mixed take spans both
  clocks, and held notes end at their source's corrected stop. Stable route/voice
  addresses travel through `RecordedMidiEvent` and MIDI note pairing,
  preserving overlapping equal-pitch voices separately from device notes.
  These addresses are recording metadata only; saved MIDI sources retain
  their existing format. The shared MIDI commit path applies loop takes,
  punch, replace, overdub and one undo step.
- **Recording a master** (ADR-0057): an armed master records its output
  before its own items (`RecordTarget::output`; two channels). Every armed
  master, and every master still recording, has a record tap in the plan.
  Where the callback runs the node (the in-callback engine, or a live master
  in a split graph) the recorder takes the node's buffer; where the renderer
  runs it, the renderer copies it each block into the plan's record ring
  (epoch- and stream-tagged, published before that block's root or frontier
  chunk) and the callback pulls the frames it plays, recording or not, so the
  ring drains. Record rings count for the renderer's room, wake targets and
  the split graph's priming like frontier rings. A frame produced at
  processing position P belongs to timeline P − (S + chain) of that master;
  `startRecording` reads that shift from the loaded plan, and the recorder
  writes the master's frames (round trip − S − chain) frames later in its
  file (earlier when negative), so all files of a recording start at the
  same position and loop runs and punch apply unchanged. With no master items
  in the span the take is bit-identical to `render.mix` of that master.
  `Engine::setRecordingMasters` (before `load`) lists the masters recording
  and their punch range: their items are silent there (a per-sample range
  check on the items buffer) or, with punch off, left out of the plan.
  `transport.record` sets it and reloads before starting; stop clears it.
- **Backends** (ADR-0004, ADR-0038, ADR-0114): JACK (`dlopen`), native
  PortAudio (macOS/Windows), dummy and offline. Sample-rate changes and device
  loss stop the engine cleanly, rebuild the plan and restart (`restart_needed`).
  Device period (buffer-size) changes run without restarting: JACK and PortAudio
  split large periods into chunks up to the plan block size, and
  `Engine::service()` (from one `backend->status()` read per `EngineApp::tick`)
  updates the anticipative horizon and pre-roll within preallocated ring room,
  warning if a period outgrows that room ([realtime](realtime.md)). JACK binds optional
  `jack_set_graph_order_callback` to wake main when routing or port latencies
  move. Updated device latencies apply immediately to external sync, LTC, meter
  clocks and new recordings, and trigger one plan recompile per new output
  latency when the active plan depends on it (rate-enabled plans or hardware
  MIDI lead routes). `engine.status.xruns` sums backend xruns and `bridge_late`
  cycles, and `engine.status.deadline` reports callback quantum timing, oversize
  guards and scrubbed non-finite outputs ([realtime](realtime.md)).

CLAP plugins without audio-ports-activation follow each block's key buffers
without restarting when a route changes. Their activation-time key flag does
not suppress a key connected later; a missing block key supplies silence.

### Recording diagnostics

**Durability (ADR-0082):** the recording writer flushes each drain and syncs
audio data and header at the MIDI journal's shared five-second deadline and
at stop, through the same core-base helper (fsync / macOS full-sync-or-fsync /
FlushFileBuffers). New audio and journal directory entries are checkpointed
off RT too. The cadence assumes healthy storage making progress; a stalled or
failed barrier is not a successful checkpoint. A sync failure latches
`file.sync` / `file.sync_directory` as a target failure and reaches `record.error` through the model
wake, like an append failure. Healthy targets and the engine continue.

Copied/moved media is synced, then published without replace, and its directory
is checkpointed before the referencing project is published. The project is
confirmed durable before originals are removed. A failure after project
publication returns `project.sync` and retains both originals and copied media;
its hint explains that the project may already exist and storage needs checking.
On Windows these operations use only unprivileged FlushFileBuffers and
MoveFileExW with MOVEFILE_WRITE_THROUGH for media publication. This matches the
project-save level of file durability; it does **not** establish POSIX-style
parent/ancestor namespace durability after a power cut. No elevation is used.

Audio writer failures (ADR-0082) latch the first error per target and wake the
model thread. Segment-ring overflow (`kSegmentRing = 4096`, ADR-0111) likewise
sets `segmentOverflowPending_`, wakes the model thread and stops adding input
while preserving earlier passes. `Engine::takeRecordingErrors()` consumes these
off-RT notices (`track`, `file`, structured `error`, including
`recording.loop_runs_full` for every audio and MIDI target on ring overflow);
EngineApp emits `record.error` immediately, with `track`, `file`, `error` text
and `code`, `message`, `path`, `hint`.
Stop reports a not-yet-delivered failure, without duplicating an earlier event.
`RecordedTake::failure` retains the structured first error for that stop/close
fallback, beside the existing `error` text.
The failed audio target stops writing and retains every complete frame physically
written, including a short-write prefix; its final header and take use that
count. Healthy targets and playback continue. Recording file creation, writes,
prefix accounting, header updates and closure run on the recording writer;
the model joins it and commits metadata only. The GUI shows the error in its
status line while recording continues for healthy targets.

A committed recording may carry a `warnings` array with structured
`code`, `message`, `path`, `hint`, `track` and `file` fields, and `reason`
where the code names its causes (a short fixed word, as a command's
warning has: `modulation.not_copied` from a `midi_overdub` take whose
copied routes pass the limit carries `limit`, session-model.md). A client
words a warning from `code`, `path` and `reason`; `message` is the
engine's own text and may name commands.
`recording.loop_runs_full` is forwarded to `transport.stop` / pause callers
and the `record.warning` event while retained passes still commit. Every
warning a commit itself adds (where a take went: `record.stack_skipped`,
`record.stack_group` and the other `record.*` warnings of take stacking,
ADR-0103, and those of the `take.comp` it makes) also goes out as a
`record.warning` event, in the same shape (`reason` included), once the commit has succeeded,
whatever stopped the recording (a command from any client, or the engine
halting, whose commit has no caller to answer); each warning once per
commit, a pass's own warnings not again.
`project.recoverable` and `project.recover` expose skipped invalid-sidecar
diagnostics in the same optional `warnings` shape (`record.sidecar`, and
`record.journal` for a MIDI journal whose header does not read). Their
`file`, like the media path a committed take is stored under, is relative
to the media folder with `/` between its parts on every platform
(`rec/Vocal-1.wav`).
`project.recoverable` lists a MIDI journal with at least one event that no
committed take of the project holds (`midi_events`: how many; `channels`
0); `project.recover` places it as stop would have, with its Note Out route
ids dropped where the project no longer has the route; each such voice
keeps its own identity, so overlapping notes of one pitch pair as stop paired
them (ADR-0080). Recovery
skips corrupt selections and continues with valid recordings; an unknown path
still fails, and a directory with no recordings or diagnostics reports
`recover.nothing`.

### Inputs of a channel

- **MIDI input** (ADR-0016, ADR-0065): `record.midi_input` names a
  channel's MIDI route; old MIDI-only `record.input` remains readable.
  Hardware audio, MIDI and rack Out inputs replace each other (ADR-0074).
  In input record mode a selected audio or rack input records audio. MIDI
  overdub/replace records delivered MIDI sends instead, independently of the
  selected input.
  `record_midi: null` clears MIDI alone, `record_input: null` hardware audio
  alone and `record_rack: null` a rack Out alone. Clearing all three leaves
  no input. A rack-fed channel records its audio as a WAV take. Feed Notes
  through a MIDI send from a separate monitored MIDI channel; arm that
  channel to record notes, or both channels to capture notes and rack audio
  in one pass. A rack's Notes
  module follows its source channel's armed monitoring and channel map, in
  both executors. Explicit Notes devices still listen always. A live-input
  change ends only the notes and controllers live events opened (a
  generation in the Notes feed, seen on the audio thread). On a strip, a
  plan that no longer hears the same MIDI input (disarmed, monitoring off,
  a monitor-mode, device or channel change) ends the device's voices only;
  timeline and rack-delivered notes play on, in both executors.

### Plug-in isolation

The host and the bridge must agree on `kVersion` (`host/clap-host/src/bridge_messages.h`).

A `ParamMod` event's `noteId` reaches CLAP as `note_id`, with port, channel
and key all `-1`. An ID of `-1` applies to the whole parameter; a running
note ID targets just that voice (ADR-0133).
`Event::Kind::NoteExpression` is CLAP
`note_expression` with the event's note address and `paramId` as the
expression id; a MIDI-only note port and VST3 take none
([music-rack-voices.md](music-rack-voices.md)). A strike's carried group
keeps its expressions with its per-voice amounts.

**Default isolation (ADR-0081).** An fx's `isolation` names its process;
`inherit` is resolved when its instance is made
(`InstancePool::setDefaultIsolation`, from `EngineApp::setPluginIsolation`,
the GUI's preference): a stock plug-in (its file in `stockPluginDir()`) runs
in process, any other at the default (`in_process`, as shipped;
`shared_bridge`; `dedicated`). A bridged default with no bridge executable
set runs it in process and `engine.status.warnings` says so. An instance
keeps its process until it is made again (fx.restart, the plug-in replaced,
a project opened), so changing the default never reloads a running
plug-in. `fx.describe isolation_effective` says where it runs. Offline
renders, render snapshots and rack probes make their own instances: one on
`inherit` runs in process there, one set to `shared_bridge` or `dedicated`
runs bridged; isolation does not change the output.

**Load overrides (topic 7d, ADR-0081 note, ADR-0083).** How this run loads a
named plug-in, whatever the project says: `plugin.override {plugin, mode}`
with `mode` `normal`, `bridge` or `disable`, and `plugin.overrides` to list
them with the fx of each plug-in in the project. They exist so that a plug-in
a crash report points at can be loaded safely, by the person at the keyboard
or by an agent; nothing sets one on its own. The map is keyed `(format,
plug-in id)`, is owned by the app and changed on the main thread, lives as long
as the app (it survives `project.open` and `project.new`), and is in no project
file, no history step and no save: a project saved while one holds is the
project saved without it, byte for byte.
- **A value type, copied into every pool.** `LoadOverrides` is copied into the
  app's `InstancePool`, a render's pool, a render snapshot's, a rack probe's
  and a capture's when the pool is made, on the main thread, so no job thread
  reads the app's map. Every probe the app makes itself
  (`EngineApp::makeInstance`: `fx.describe`, `fx.param.set`, latency, plug-in
  modules' validation at open, MIDI learn, chain and preset loading) goes
  through the same override.
- **`disable`** is enforced where a plug-in is found (`findPlugin`, and
  `InstancePool::get` for pools that resolve from a catalogue copy): both
  answer `plugin.disabled`, so the existing missing-plug-in paths apply. A
  strip plays the pass-through placeholder with its stage (wet, bypass ramps,
  sidechain routing, latency 0) and the plan warns; a rack module of it is
  silent; an offline render equals the render with that plug-in missing. The
  project keeps the fx. `fx.describe` answers from the session and the override:
  `override: "disable"`, a description saying so, no `isolation_effective`, no
  parameter section. `engine.status.disabled_fx` lists the fx. `fx.add` of the
  plug-in and anything that would load it answers `plugin.disabled`.
- **`bridge`** makes every instance of the plug-in on a dedicated bridge,
  ahead of the fx's own isolation and the preference
  (`InstancePool::resolveIsolation`). It is refused with
  `plugin.override_unavailable` when no bridge executable was found (rather
  than the quiet in-process fallback of `inherit`, which is wrong for a safety
  choice) and for a stock plug-in (a stock plug-in is a Steppe fault: disable
  only). Rack plug-in modules go through the same pool and are bridged too;
  tests compare the render with the live run in both executors. Offline
  output is bit-identical to in process; live, a bridged plug-in runs under
  the ADR-0081 deadline. A late effect passes compensated dry audio live
  while offline processing waits for its output (ADR-0112). A per-call probe (`fx.param.set`, latency) of a
  plug-in whose fx has a saved patch or state borrows the cached bridged
  probe (one process per plug-in id, not one per call); with neither, a
  fresh bridged probe is made.
- **A changed override plays a fresh instance.** `plugin.override` drops the
  cached probe of that plug-in, retires its instances in the app's pool
  (`InstancePool::restartPlugin`, as `fx.restart` does: the old ones live until
  both executors have adopted a newer plan) and recompiles. Whatever state
  was never saved is lost and held notes end. Setting the mode a plug-in
  already has changes nothing.
- **Probes at load.** Opening a project validates each cable into a plug-in module with a probe
  restored from that fx's state. Under a bridge override a probe is a process, so a plug-in's fx
  with a state share its one cached scratch probe (each fx's state is restored onto it before its
  check) and those with none share one pristine probe of the load, instead of one process per fx.
  A fresh fx under a bridge override, one with neither a state nor a patch, has nothing to restore
  onto a shared probe, so a `setPlainParams` call (`fx.set` of plain parameters) on it, and a
  latency measurement made while it has no state, each make a bridge process of their own. The
  first `setPlainParams` saves the fx's state, and from then on it shares the cached probe, so
  this lasts for one or a few calls per fx.
- **Which plug-ins to protect.** `project.plugins`, `project.open`'s
  `project.suspect_plugin` warning, `crash.settle` and the clean-run settlement that
  decide it are in [the diagnostics spec](diagnostics.md#safe-loading).

The bridge is native on Linux, macOS and Windows (ADR-0037). Linux retains
memfd, SCM_RIGHTS, shared futexes and pidfd behavior. macOS uses unlinked
shm_open descriptors transferred over socketpair, shared address waits/wakes,
a pipe notification and kqueue child exit. Windows uses pagefile mappings
and request/done auto-reset events duplicated into the child, a manual-reset
outward notification, overlapped duplex control pipe and owned process/Job
handles. The existing background/offline bounded-wait exception and failure
semantics apply on each platform. Native editor hosting follows ADR-0040;
the DAW shell is integrated separately on port-gui.

Each command's header carries the device period as a duration (`livePeriodNs`),
because an oversampled plug-in runs at two or four times the device's rate. The
period sizes the macOS live class (ADR-0081). The header also carries the
command's audio class, the bridge's refusal flag and the command's timing: when
the host posted it, when the bridge saw and finished it, the CPU it ran on, its
migrations and the scheduling class it read back. Windows carries a
u64 recipient-owned resource after each frame prefix (all-ones means
none) and u64 request/done event handles after Activate's rate/min/max/size.
Release/acquire on the shared words publishes all arena data. Event waits
recheck before parking and after wake; stale signals never acknowledge a
command. The parent rejects resource-bearing replies without closing a
numeric handle supplied by untrusted child code, returning `bridge.malformed`. Native launch reuses the
hosting child helper's explicit control inheritance and null stdout, so
plugin logging cannot block the bridge on an undrained output pipe. The bridge
also retains native `--scan` compatibility; Windows takes Unicode arguments
and writes canonical scan replies through a private binary stdout copy.

`PluginStatus` is a main-thread query on the control plane that forwards the
[plugin-status extension](plugin-status-extension.md); `FactoryPatches` replies
with a canonical JSON array.

EditorOpen carries `u8 kind, u64 parent, f64 scale`; see sandbox.md §1 for
kind values and validation. Windows bridge HWNDs embed across processes;
Cocoa Floating handles carry the owner's server NSWindow.windowNumber (zero
if unavailable), never an NSView pointer. The bridge owns its NSWindow/NSView,
uses normal level and orders just above the owner on open/reopen without
activating itself; the DAW activation hook repeats that ordering.
Native bridge main loops combine UI input, IPC readiness and plugin timer
deadlines. macOS uses AppKit/CFFileDescriptor; Windows uses native message
waits. Linux retains its poll/X11 path. Native editor lifecycle/transport
fixtures run headless; real display tests are opt-in. Native DAW shell
validation also requires port-gui integration.

Generated music instruments use the project recording references in
[ADR-0137](../decisions/0137-recordings-in-another-studio.md). Only a
CLAP ID with the product vendor prefix, `.music.` and 32 lowercase hex
digits qualifies. Only its `properties.material` can hold
`sample:<32 hex script digest>:<64 hex WAV digest>`. Also accept an
absolute path ending in `music_<same script digest>/material-<WAV digest>.wav`
with either system's separators. Resolve both forms under the studio's
primary script library. Reject a mismatched selector, a link in place of
the script folder or WAV, a missing or oversized recording, and a wrong
digest. A user-selected ordinary file retains the plug-in's path semantics.

Do this on the model or render worker thread for patch restoration, edits,
private probes and playback plans. Cache a verified WAV only by its file
identity, size and modification and change stamps. Send a temporary
absolute filename to the local or bridged player. When a player reports
that filename on capture, return the requested selector or exact original
spelling. This covers `fx.patch.get`, including `changed_only`, as well as
live captures for a freeze, template or preset. No path change is committed
for a studio move. A single plan refresh can restart all the newly installed
players on the current branch. The project file and history remain unchanged.

Recheck a bound recording when reusing a player in a new plan, including
activation at another sample rate. If the binding or patch fails, retire
that instance from the pool. An earlier plan may finish playing it, but
a freeze, copy or preset must never capture its old or default values for
the new patch. Refuse a live capture whose recording disagrees with the
song. A full patch replacement or a merge that names a new recording can
repair the player without first loading the missing file. A merge keeps
the other stored settings. Restoring the original WAV and running
`music.bring` also retries failed players when there are no files to write.

A generated music instrument can run a [component](music-components.md)
(ADR-0152). Its script carries a body printed from the component's
verified instructions with generated names, never the musician's text,
and its state in per-voice fields reset to the declared values at each
note start. Instrument identity follows the canonical text, so comments,
layout and unused components keep the same CLAP ID and installed
definition, while a different processor installs beside it. A voice that
plays a computed [buffer](music-buffers.md) (ADR-0150) has no live form:
`music.instrument` refuses it with `music.buffer`. `music.trace` describes
a component stage with a `component` object (`name`, `inputs`, `states`,
`instructions`, `cost` and canonical `source`); see
[Read a component](music-code.md#read-a-component).

*(2026-12-17.)* The replies of `music.check`, `music.preview` and
`music.trace` are typed: `supple/engine/music_results.h` defines one struct
and one schema per reply (`Check`, `Preview`, `Trace`, sharing `Summary`,
`Key` and the `Common` members every score operation can add: `part`,
`edits`, `turns`, `midi_lanes`, `controls_dropped`, `fx_hash`, `voice_hash`,
`warnings`). The engine builds the struct and encodes it through the schema,
for a synchronous reply and for the result a job hands to `job.get`. Members
added by shared helpers are read into the struct through the same schema
(the drawing from `describeCurve`, the mix and preview file, the input and
part descriptions), except `inline_audio`, which the bus helper adds after
encoding and the schema still describes. The registered result is
`oneOf` the typed reply or `{job}` with `job:true`, so the command reference
prints every member with its description, and the dispatcher's result check
refuses a member the schema does not describe. A member that applies only
to some requests is optional and absent otherwise, never null or empty; the
exceptions are readings that are null when not finite (a buffer's rate and
levels, a harmonic's level, a drawing point's `scaled`), as before. The wire
shape is unchanged. Consumers read a reply with `readCheck`, `readPreview`
or `readTrace`, which ignore members a newer engine adds and refuse a
missing or mistyped member with its path; the GUI's music editor and
signal view read only these structs (`host/engine/tests/test_music_results.cpp`).
`operationName(op)` gives the name the GUI shows for a stage's or source's
`op`, read from the music library's operation table
(`supple::music::displayName`); it is empty for an operation without one,
and the GUI then shows the stage label.

`fx.patch.list {fx}` lists read-only factory patch documents as `patches`
in declaration order (empty if unsupported). `fx.patch.set` takes exactly
one of `patch` or factory `name`, using the existing validated replacement
path and undo transaction. Omitted parameters take defaults. Names are
case-sensitive; unknown names fail with `fx.unknown_factory_patch` at
`/name` and a hint listing available names; missing/both inputs fail with
`fx.patch_args`. Listing uses the live instance when present, otherwise a
scratch instance. It never changes the plugin or writes preset files.

A plugin's presets, for the FX window's preset menu and for agents:
`fx.preset.list {fx}` returns `presets`, the factory patches first (`source:
"factory"`, the plugin's order, the names of `fx.patch.list`) and then the
user's for that plugin id (`source: "user"`, sorted by name, with `path`).
User presets are `supple.preset/1.0` documents (sandbox.md) in
`AppOptions::presetDir`, by default `<config>/<slug>/presets`, one folder per
plugin id (characters other than letters, digits, `.`, `-` and `_` become
`_`); a file for another plugin id, or that does not decode, is skipped with
a `fx.preset_invalid` warning. `fx.preset.load {fx, name, source?}` is one
undo step: a factory preset goes through `fx.patch.set {name}`, a semantic
plugin's user preset replaces the patch (validated by the plugin), and a
plain plugin's user preset is its base64 state, checked on a scratch
instance before the model takes it (the instance's `params` are cleared).
`source` is needed only when a factory and a user preset share the name
(`fx.preset_ambiguous`); an unknown name fails with `fx.unknown_preset`.
`fx.preset.save {fx, name, replace?}` writes what the running instance has
(editor edits included; else the model's patch or state) and creates no
history; a factory preset's name is refused (`fx.preset_factory`) and an
existing user preset needs `replace: true` (`fx.preset_exists`). Names are
1 to 200 characters without `/ \ : * ? " < > |` or control characters and
do not start or end with a space or a dot (`fx.preset_name`).
`fx.preset.delete {fx, name}` removes a user preset's file; a factory name
fails with `fx.preset_factory`. Wet, bypass and other instance options are
not part of a preset.

`fx.describe` returns `status_available` in both summary and full modes.
When a live instance supports the extension it also returns `problems`,
an array of `code`, `message`, `scope`, optional source `line`, `hint` and
`silent` (audio silenced because of that problem). Queries never clear
observations. Without a live instance or extension, status is unavailable
and `problems` is omitted; a scratch instance cannot establish live health.
When the plugin implements CLAP's `CLAP_EXT_NOTE_NAME` extension and reports
active entries (such as a drum kit's MIDI note map), `fx.describe` also
returns `note_names` in both summary and full modes: an array of `{key,
note, name}` objects (plus `channel` and/or `port` when scoped), queried from
the live instance or from a scratch instance with the saved patch applied.
A failed status query (a crashed bridge, an invalid document) still
describes the plugin: status is unavailable and `problems` holds one entry
with scope `host` and the error's code and hint.
Descriptions and semantic schemas fall back to the live instance when a
scratch query fails, so a saved script that no longer compiles can still
be inspected; normal descriptions continue reflecting model edits.

Modes per instance (session-model §1.7): `in_process`, `shared_bridge` (one
bridge process for all instances in that mode), `dedicated` (one process per
instance).

- On Linux, the bridge executable (`<slug>-bridge`) hosts plugins with the same
  `clap-host` library. Control plane: a Unix socket speaking a small binary
  protocol for main-thread calls (activate, params, state, semantic
  extension, GUI create/set_parent with the host's X11 XID, timers).
  Data plane: a `memfd` shared-memory region per instance with input/output
  audio buffers, event arenas and a cycle header; wake via eventfd/futex
  through the bridge's shared futex wrapper (ADR-0013, distinct from the live
  pool's private `rt::wake`). The shared memory is laid out for the widths the
  host asks for; the Activate reply (protocol version 9) returns the widths
  the plug-in settled on (a VST3 may adapt its buses), and a mismatch
  re-activates once at those widths, so an isolated plug-in exposes the same
  layout as an in-process one.
- The bridge main loop polls its control socket, a coalesced main-thread
  request eventfd and every registered CLAP/VST3 descriptor, even without an
  open editor. Its timeout is the nearest plug-in timer deadline, rounded up
  to milliseconds (0 when due), or -1 when there are no timers. Core-base's
  `supple::MainThreadWake` translates atomic/`rt::wake` requests into pollable
  events (ADR-0029); there is no fixed idle cap.
- Protocol v11 adds a versioned process-level outward eventfd subscription
  and acknowledge/rearm (ADR-0031; sandbox spec §1). The child retains new
  notifications, idle outputs and editor requests and signals once until ACK;
  unchanged queries/repaint-only timers do not signal. A parked parent watcher
  forwards these publications and idle bridge death/HUP to the app's existing
  relay via `Instance::setMainThreadWake`, including remote instances. Main
  acknowledges before refreshing all shared-process members; per-instance pull
  operations drain retained proxy snapshots without IPC on unrelated app wakes;
  subscribed instances refresh only for deliveries or pending control changes.
  Remote editor polling is removed:
  remote instances have no parent timer deadline. Failure publications from
  audio use an internal core-base relay, never fd writes or subscriber locks.
- A bridge's idle audio thread waits indefinitely on its shared request futex.
  Control HUP/EOF and explicit shutdown publish quit, advance/wake that word,
  then join before unmapping; no 100 ms idle wait remains. Audio observes quit
  before accessing a command. Parent in-flight IPC failure deadlines are unchanged.
- The bridge's audio thread sets FTZ and DAZ around each `process()` and
  restores its MXCSR afterwards ([realtime](realtime.md)), so a bridged plug-in computes as an
  in-process one does.
- Each instance's audio thread is named `audio-bridge`. Every command carries
  the class it runs in (protocol POSIX 24 / Windows 25; `audioClass` in the
  header): background, the policy in `audioPolicy`/`audioPriority` (the
  engine's background policy while an engine runs, normal otherwise; [realtime](realtime.md),
  ADR-0026), or live under a live deadline (ADR-0081): on Linux the
  callback's policy in `livePolicy`/`livePriority`, on macOS a
  time-constraint policy for the device period (`livePeriodNs`, a duration
  the engine sets with `host::setLiveBridgeAudioPolicy` from the device's
  period and rate while it runs, so an oversampled plug-in's rate does not
  scale it; without one, the command's block at the activation rate), read
  back after it is set, on Windows MMCSS "Pro Audio" at critical priority
  (the bridge links `avrt`). The thread changes class only when the
  request, period included, changes. The class read back on macOS is `high` for a time-constraint
  policy, else the QoS. A waiting renderer
  or callback therefore never waits behind a lower-priority thread. Applying
  it is best effort: a refusal leaves the thread as it was, and the answer's
  `classRefused` says so; `Instance::bridgeThreadRefused()` and
  `engine.status.bridge_threads_refused` report it.
- **Live deadline (ADR-0081, amended by ADR-0112).** `host::LiveBridgeDeadline` sets, for the
  calling thread, the steady-clock time (`host::steadyNanoseconds()`) by which
  bridged audio-thread calls must be answered. Under it a call spins briefly,
  then makes timed waits on the done word up to the deadline and nothing
  else: no `alive()` check, kill or reap. Unanswered, `RemoteInstance::process`
  returns `ProcessResult::Late`, outputs silence with `OutputEvents::lost` set
  (`Instance::process()` returns true for `Ok` or `Late`), and leaves the request
  outstanding (a flag says so, not its number, which wraps through 0); every
  later call first waits for that answer (under its own deadline) before it
  touches the shared memory, and discards the late output. A block skipped
  meanwhile also returns `Late` with its audio input lost, but its events reach the
  plug-in at offset 0 of the next block it processes, in order and before
  that block's own: no note off, pedal or parameter change is lost. At the
  engine stage boundary (`runStage`, ADR-0112), unavailable processors,
  live `Skipped` calls and `Late` calls keep latency-compensated dry audio
  on every pin. Instruments contribute no sound and aux outputs stay empty.
  `Late` advances the oversampling filters with silence. After `Late` or
  `Skipped` the wet gain ramps from zero to its target over `p.smoothFrames`
  on recovery (crossfading dry to wet for effects, adding sound over
  incoming audio for instruments). Because `OutputEvents::lost` is set (also
  for a failed bridge), the chain's MIDI bus ends what the stage held and resets the
  controllers it moved (ADR-0088, below). At most
  `RemoteInstance::kMaxCarried` (512) are carried. A note-on and its
  adjacent per-voice parameter amounts and expressions at the same frame
  and note ID enter the carry as a unit (a strike) and stay whole. Values
  (parameters, amounts, note expressions) are carried latest-wins: a later
  value takes the place of its target's last carried one (same kind, id
  and address), unless a note boundary for that target lies between or
  that value is a strike's own, in which case it is appended. A note
  boundary is a note-on, off or choke that may address the target's voice
  (equal note IDs; with no ID, wildcard-matching port, channel and key, or
  any note for a `ParamMod` by ID), any note for a global value, or a MIDI
  note on or off for any value. So sustained voices' expression streams
  carry one value per target however long the bridge is late. When the
  carry is full, a note event or global value first displaces the oldest
  per-voice values that are no strike's own (their voices' next values
  restore them); a per-voice value with no room is lost and never resets.
  An addressed amount or expression is discarded with its note on reset or
  overflow. Only global amounts count as parameters for recovery
  (ADR-0133). When still more than 512 remain, or when they and the next
  block's would not fit the arena's 2048, any carried notes and MIDI are
  dropped with the per-voice values, each global parameter keeps its latest
  value, and the plug-in is reset before that block, so no note whose end it
  never heard hangs; a carry of values alone keeps each target's latest
  with no reset. A carry full of distinct parameters still takes a later
  value of one of them; a value for a 513th target is lost. A legal block
  (at most 2048 events) never loses one of its own to the carry: the
  carried values it sets again give way to its later values, as many of
  the rest as fit go before it, and the others wait for the next block,
  except a per-voice value that block reaches a note boundary for, which is
  dropped rather than sent after that boundary. Stop, reset
  and flush asked for meanwhile are kept, once each, and sent first when the
  answer comes, in the order reset, stop, flush; a reset drops the carried
  notes, which came before it. A start not answered by the deadline returns
  false with `startUnanswered()` set; asked again, it returns the answer
  (no second start). Until then the callback only looks for that answer (an
  atomic load, no wait, so those cycles are not late), stop, reset and flush
  are kept, and the start is not judged by the late rule: it fails as hung
  once the lifecycle deadline (5/2 of the bridge deadline plus 2 s) has
  passed since it was posted (ADR-0101), a call off the callback that
  reaches it waiting only the rest of that deadline. A stop reaches such an instance too, and the bridge
  stops an instance still processing before it deactivates it. `host::bridgeLateCalls()` counts late calls
  process-wide. Consecutive late calls spanning 50 ms fail the instance with
  the hung reason; the audio thread only sets the flag, and the main thread
  kills the process when it services the instance. Without a deadline the
  background rules below apply unchanged.
  On Windows a timed wait waits on the done event together with a
  high-resolution waitable timer the client creates with the instance, so it
  ends by the deadline plus that timer's lateness, not a 15.6 ms timer tick
  later (measured before: 15.7 ms against a 2.67 ms deadline). Without that
  timer (before Windows 10 1803) it waits in whole milliseconds only while
  more than two 16 ms ticks are left and spins on the done word, looking at
  the event, for the rest, so it ends at the deadline (ADR-0102).
  Only the wake and each timed wait are inside `rt::ScopedSanctionedSyscall`,
  so the rtsan preset checks the rest of the path; the background wait
  (ADR-0013: `alive()`, kill) keeps one scope over its loop. The rtsan-only
  test `rtsan-bridge-selfcheck` makes a bridged call under a live deadline,
  which must pass, then allocates, which must be caught.
- The bridge is synchronous everywhere. Offline and on rendered-ahead nodes it
  keeps the background deadlines below. On device-callback nodes (armed and
  monitored tracks, input FX, take FX stages, and every node with
  anticipation off) the callback and its live helpers process bridged stages
  and make their lifecycle calls under the cycle's bridge deadline (ADR-0081):
  `Engine::cycle` sets it to the cycle's start plus its period or
  `EngineOptions::liveBridgeDeadlineMs` (default 2 ms), whichever is larger.
  No latency is added and the output is the in-process output. A cycle with a
  late bridged call counts in `Engine::bridgeLateCycles()`,
  `engine.status.bridge_late`, and in `engine.status.xruns`. A pipelined mode
  remains future work.
- Bridge timing. Every bridged call records where its time went
  (`host::bridgeTiming()`, live and background apart): the host's wait, the
  bridge's wake (post to seen), its work and the return (finished to seen by
  the host), wakes over 200 µs and 1 ms, whether the answer came while the
  host still spun, the CPUs the bridge thread ran on, its migrations, and
  calls whose bridge thread did not hold the class asked for (Linux). A wait
  for an earlier late block before the next call (`settles`) counts its wait
  too. `Engine::bridgeOverruns()` sorts each callback cycle with live bridged
  calls that ran past its period. When the cycle's bridged waits cover the
  overrun it is `late_wait` (a call hit the deadline) or `slow_bridge` (the
  bridge answered in time but slowly); otherwise it is `not_waiting`: the
  time went elsewhere, such as another stage's work or the callback thread
  waiting for a CPU, including a call that was late because it was posted
  after the deadline had passed. The longest such cycle is kept.
  `engine.status.bridge_timing` reports both; the call counters are
  process-wide, the cycle counters per engine.
- **Per-stage process fault containment and non-finite separation (ADR-0112).**
  `host::Instance::processBlock` returns a four-way `ProcessResult` (`Ok`,
  `Skipped`, `Late`, `Fault`) and never quarantines by itself: VST3
  `kResultFalse` counts as `Ok` (with out-of-place VST3 output channels zeroed
  before `process()`), `Skipped` covers invalid frame counts, inactive/non-processing
  or already-quarantined instances (silencing main and aux outputs when
  quarantined), `Late` covers missed live bridge deadlines, blocks skipped
  behind an outstanding request, and failed or protocol-violating bridges, and
  `Fault` covers `CLAP_PROCESS_ERROR`, VST3 errors other than `kResultFalse`,
  and bridged `hdr_->result == 0`.
  - **Pre-stage scrubbing and conversion/mixing overflow separation (`sample_safety.h`,
    `plan_process.cpp`).** Before each stage runs, IEEE-754 bit-level
    `scrubNonFinite` zeroes NaN/Inf samples on the main pair, sidechain key and
    pinned/auxiliary channels (leaving finite values untouched, no clipping) so
    plug-ins, resamplers and delay lines only receive finite audio. Oversampling
    `upsample`/`downsample` narrows double-precision halfband results via
    `narrowFinite` (zeroing float overflows without clamping), and wet/dry and
    instrument sums scrub post-mix float overflows (`scrubbed`). None of these
    blames or quarantines the plug-in: it keeps its state and voices, and a
    continuous run of scrubbed blocks increments `processErrors_` once per
    incident (`Stage::badInput`).
  - **Per-instance quarantine and shared-bridge peer survival.** Plug-in main
    and auxiliary outputs are checked with `allFinite` directly as they leave
    the plug-in, before downsampling. In live playback (`self != nullptr`),
    `ProcessResult::Fault` or non-finite plug-in output quarantines only that
    `host::Instance` via sticky atomic CAS `quarantine(ProcessFault::Error |
    ProcessFault::NonFinite)` (waking the main thread and incrementing
    `processErrors_` once), keeping shared bridge processes and peer instances
    running. `clearStageFault` sets `outEvents.lost = true` once so
    `stageMidiBus` ends held output voices at frame 0 and sends Reset All
    Controllers on moved channels (ADR-0088), clears open gestures, lane
    `gesture`/`latched` holds and tracked voices (rack plugin modules call
    `forget()`), and the stage passes compensated dry audio (`st.dry.process`,
    or `delayChannels(0)` on pinned stages, `appliedWet = -1.0f`, `wetRampLeft
    = 0`) without writing aux outputs.
  - **Immediate executor-owned teardown without plan reload.** At the end of
    each executor pass (after worker tasks return; inside the callback's bridge
    deadline), `Engine::Impl::releaseQuarantined(x)` checks if `processErrors_` moved
    since `x.errorsSeen_`, calls `stopProcessing()` and `setOwner(nullptr)` on
    each quarantined owned instance, shrinks `x.processing_` in place and wakes
    the main thread; `startFree` never claims a quarantined instance again. On
    the next `Engine::service()` / `InstancePool::service()`, once `!processing_
    && !owner()`, `Instance::serviceMainThread()` clears pending restart/flush/callback
    flags and calls `deactivate()`. `InstancePool` records
    `engine.plugin_process` or `engine.plugin_nonfinite` (path `/fx/<id>`, hint
    pointing to `fx.restart`). `EngineApp` emits `fx.failed` without a crash
    incident ID. Teardown needs no plan recompile. Live queries in `app_plugins.cpp`
    avoid calling into failed/quarantined instances (returning the failure error,
    empty lists, or `rememberedLatency`).
  - **Explicit recovery only.** Quarantined instances refuse `activate` and
    `setParam` (`host.plugin_process` / `host.plugin_nonfinite`), return false
    from `startProcessing`/`startUnanswered`, ignore `reset`/`flushParams`, and
    are never implicitly recreated by edits, state changes, undo to defaults or
    plan reloads (`prepareStages` keeps `rememberedLatency` for compensated
    dry). Only explicit `fx.restart` (or replacing the plug-in / changing
    isolation) recreates them. Offline renders do not quarantine; see [render](render.md#the-pass).
- Crash handling: a control thread watches the process (pidfd); on crash the
  instance becomes a **failed node** (compensated dry pass-through on effects,
  silence on instruments, with `OutputEvents::lost` ending held MIDI output;
  `fx.failed` event with `engine.bridge_failed`, the signal and last known
  state kept in the model; when the bridge died of a signal or an exception, `incident` names
  the [crash report](diagnostics.md#plug-in-bridges) it left, also in
  `engine.status.failed_errors[]` once the bridge's end was observed), the rest of the session
  keeps playing, and `fx.restart` re-creates it from the last known state.
  In an offline render, a node that fails this way fails the render instead
  ([render](render.md), ADR-0090).
- Acceptance: a deliberately crashing test plugin (a CLAP that segfaults on
  a given parameter value) in `dedicated` mode does not stop the engine; a
  real-time capture around the crash shows its upstream dry signal passing
  through identically to an explicit bypass (and sibling tracks playing on).

### Plug-in notifications and output events

The shared `model::SourceBeatMapping` defines MIDI take offset and playrate
conversion for playback and thumbnails. Looped offsets are cyclic modulo the
source length; playback includes the preceding cycle's crossing notes, chases
notes held at item start, and clips releases to the item end. Drawing retains
its bounded visible-pass enumeration; that drawing limit does not cap playback.

`InstancePool::service(fx)` services owned instances on main, deactivates
released quarantined instances (ADR-0112), records `engine.plugin_process` /
`engine.plugin_nonfinite` failures and drains `restartError`. Refused
reactivations, quarantined process faults and bridge failures are exposed in
`failedErrors()` as `{fx, Error{code,message,path,hint}}` (and in the legacy
string `failed()` API). Their stages pass compensated dry audio with the
remembered latency, preparation skips retrying them and edits leave quarantined
instances in place. `fx.restart` replaces the instance and clears the failure.
`EngineApp::checkFailures()` updates `EngineApp::reportedFailures()` with each
failure's `reason` and optional crash `incident` (for bridge deaths), emits
`fx.failed` once per new failure with structured `error`, `reason` and optional
`incident`, and fills `engine.status.failed_fx` and `failed_errors` with the
same shape when called from `engineStatus()`.

Local CLAP `request_process` is an atomic wake request. The audio owner consumes
it at the next processed block. With `auto_bypass_on_silence`, a stage may idle
only after `CLAP_PROCESS_SLEEP`, with exactly silent main/key inputs and no
input events or pending flush. Notes, automation, nonzero input, queued main
parameter changes and `request_process` resume it. A stopped transport keeps
running every plugin without advancing its position (ADR-0014): the callback's
plan each cycle, the renderer's share at render-block pace (a request can
run early, at least 1 ms after the previous stopped block finishes); play
re-locates the non-live nodes and resets their plugins.
A plain plugin's state reaches the model when it calls `clap.state
mark_dirty` (a coalesced "Plug-in state" step per plugin) and, for every
running plugin, before each save: a sampler's loaded files are saved even
when it never says so (LSP's multi-samplers do not). A plugin that cannot
report its state then keeps the state saved before, and `project.save` /
`project.template.save` name it in `warnings` (code `fx.state`, path
`/fx/<id>`); the GUI shows them after a save. An inactive
instance is activated on main using its last activation configuration; a never
activated instance is configured by plan preparation. Explicit bypass is kept; queued note/parameter events are still processed with
compensated dry output so note releases are not lost while bypassed.
Bridged wake and clear forwarding need the control-protocol extension below.

Rescan requests rebuild an immutable plan from the current parameter list and
schema; envelopes are resolved again, including their value-domain conversion.
A rescan of values or their text only (`CLAP_PARAM_RESCAN_VALUES`, `_TEXT`)
rebuilds it only when the FX has an active envelope, whose values the new
plan sends again, or had automation cleared, which the rescan re-enables: a
plan holds no parameter values (ADR-0092). A rescan without flags counts as
one of the list.
Missing/read-only parameters stop receiving events and produce a warning naming
the FX and parameter. Clear `ALL`/`AUTOMATIONS` suppresses only the matching
parameter's automation until a subsequent rescan or explicit engine load. Clear
`MODULATIONS` has no automation effect (the engine has no modulation lanes).
Envelopes remain in the model. A rescan after a clear in the same service batch
re-enables it; a clear after a rescan remains effective. Changes are heard at
normal plan-adoption boundaries, including the anticipative edit horizon.

While a playrate edit is deferred, `Engine::service()` defers device-latency
reload latching so the deferred compile reads the current latency when it runs
and a failed deferred compile leaves the moved latency pending (ADR-0114).
Consumed plug-in notification reloads and held-live departures during deferral
coalesce into a pending reload flag. A succeeding compile clears the flag. A
failed deferred compile or a reload that becomes deferred leaves the flag set so
`service()` runs one reload on the playing session once deferral clears, and
`stop()` clears it.

`Engine::takePluginOutputs()` is main-thread only. Each record contains FX id,
plan generation, the patch sequence read before its block was processed
(ADR-0092; idle flush records: when drained), transport epoch, timeline
sample, stream sample, the entire
`host::OutputEvent`, and idle/anticipative markers. Note ends and plug-in
note/MIDI output (ADR-0068) are not published there. Timeline coordinates subtract
the stage's input timeline shift ([engine](engine.md)); idle flush records use the service-time
play position.
Parameter values and gesture boundaries are copied after worker tasks finish,
into separate preallocated 4096-entry SPSC rings for renderer and callback.
Publishing a batch (or a drop) notifies main after queue publication. Outputs
rendered ahead of playback are retained until their epoch's played stream
reaches their stream sample. Main arms the earliest pending target with
`Engine::armOutputWake(epoch, stream)` (`INT64_MAX` disarms); callback consumption
notifies only once per arm. Main rechecks after arming, so a crossing cannot be
lost. Seek/stop/plan changes discard stale pending records and rearm. A model
transaction defers model edits and disarms the target until it closes.
Per-executor FIFO is preserved; there is no global ordering between these queues
and idle flushes. Output arenas have 256 entries per stage and idle staging has
4096 entries. Overflow drops newest records and is exposed as a cumulative
`dropped` counter, including host flush/arena drops. This bounded transport is
not the future reliable coalescing channel for automation recording. The consumer
must detect loss and resynchronize values and incomplete gestures.

NoteEnd is consumed on the audio side. Held voices match all specified
`(port, channel, key, noteId)` fields; every `-1` is a wildcard, and id `-1`
uses the tuple. Running note IDs differ from compiled IDs so an old loop's end
cannot terminate a retriggered voice. Each note stage reserves 4096 held voices; excess onsets are dropped before DSP
so every onset admitted by the engine has a release mapping;
`voiceDropped` counts overflow cumulatively (offline renders report warnings).
The engine tracks held input notes, not the plug-in's internal release tails.
The host input arena has its own 8192-event cap; recovery for a dropped release
there remains a reported policy/integration issue.
Plan adoption carries running IDs and held addresses, rebinds compiled IDs by
musical origin, written address and performance after MIDI or tempo edits, and
releases removed or no-longer-current onsets. Loop releases use the running addresses. No output transport or voice tracking allocates, frees, locks,
logs or dispatches from the audio path.

The app-side consumer belongs in `EngineApp::tick()` after engine main servicing:

1. Drain the take API and publish cumulative event/voice drop counts in
   `engine.status`. On a changed drop count, close incomplete
   gestures and resynchronize parameter values on main; do not invent missing
   automation points. Reject removed FX, superseded plan/transport epochs and
   records whose patch sequence is not the engine's current one (produced
   before a patch-only edit, or while it applied, ADR-0092).
   For anticipative records, use `streamSample`/`playedStream(epoch)` to delay
   timeline recording until that stream position has played (discard abandoned
   seeks). Idle records apply immediately.
2. Validate the parameter against the current instance. Global ParamValue
   records (all address fields `-1`) update `FxInstance::params`; per-note values
   retain their address and do not overwrite a global default. VST3 values are
   normalized: call `Instance::plainParam` on main before storing them. Semantic
   CLAP values also update the matching patch key using core-params' conversion
   to physical units. Preserve flags: `DontRecord` prevents envelope recording,
   while the current value may still be reflected in the model/UI. Outputs for
   read-only parameters (meters, readouts) are display values: they never
   enter the model, history or automation.
   An instance retains the keys its prepared plans have automated
   until a new manual gesture on a released parameter or a new instance.
   Music instrument capture and `midi.preview` read the project base at
   those keys, since deleting an envelope can leave its last value in the
   live plug-in. A note audition uses the project's whole stored state
   for an opaque effect with such keys. A retained instance of an older
   plug-in cannot supply a patch for an effect now using another one.
3. GestureBegin starts a pending model edit keyed by FX and parameter; values
   update that pending edit; GestureEnd commits one undo version. Do not invoke
   `fx.param.set`/`Instance::setParam` for these values. For semantic patch changes,
   call `InstancePool::acknowledgeOutputPatch` with the updated patch before a
   head-change rebuild, so `get()` does not echo it through `setPatch`. Only
   plug-in-originated parameter changes may use this acknowledgement; other
   edits still follow normal validation and delivery. Plain outputs capture the
   current opaque state and acknowledge its hash through
   `InstancePool::acknowledgeOutputState`; numeric values remain display/diff
   fields. Replay logs retain the resolved value edit and recorded envelope
   points without executing a setter during output consumption. The consumer
   bounds pending records (8192), gestures (128) and recording points per gesture
   (4096); overflow discards missing recording intervals and resynchronizes
   current values: the writable parameters of the FX whose outputs were
   dropped (all FX when the engine's 512-entry table of them overflows or a
   voice drop names none; read-only outputs never enter the model), and a
   semantic FX's resynchronized value is an edit only when its patch changes.
   Status exposes `dropped`, `voice_dropped`, and
   `failed_errors` alongside legacy `failed_fx` IDs. Failure entries and
   `fx.failed` retain `reason` and add structured `error` details.
   Known limit: a plain plug-in's state is one opaque blob, so when two of its
   parameters have overlapping gestures (an XY pad), the step committed for the
   first also captures the second's in-progress value.

### Trying a plug-in before adding it

In the DAW, `plugin.list` accepts an optional nonempty `feature`. Match
a whole feature name ignoring ASCII case. `instrument` also matches the
instrument flag. For VST3, `audio-effect`, `synthesizer` and `equalizer`
also match `Fx`, `Synth` and `EQ` respectively. Keep the plug-in's own
names in `features`. Combine this with `filter`, the existing
case-sensitive substring of ID, name or vendor. Neither changes the scan
report.

`plugin.describe {plugin, filter?, patch?}` is a query. Resolve the ID
or name as in `fx.add`. Create one temporary instance using this run's
override, including bridge and disable. This loads plug-in code. Never
insert the instance, touch a running player or borrow its state. Apply
any proposed partial semantic patch to factory defaults as in `fx.add`,
and dispose of the instance on both success and failure.

Return `plugin` (ID), `name`, `format`, `instrument`, `semantic`,
`accepts_notes`, `outputs_notes` and `sidechain_channels` even when false
or zero. `params` has the same entries and modulation flags as
`fx.describe {full:true}`. Semantic plug-ins return an object by key and
a separate, complete `patch` suitable for `fx.add`. A generated sampler
reports `requires_material:true`. If the patch lacks a recording, it
also returns `material_hint`. Supply the `sample_input` from
`music.instrument` in `patch.properties.material`. A plain plug-in
returns an array of visible parameters, omits `patch` and rejects a
patch request with `fx.not_semantic`. `filter` matches part of the
parameter name, semantic key or group ignoring ASCII case. Return the
first 512 matches and their total before the limit as `params_total`.
Filtering leaves the complete patch intact. The sandbox's
`plugin.describe` continues to describe an existing instance there.

### Plug-in catalogue scan reports

`plugin.list` and `plugin.scan` return `scan` beside `plugins`, including an
empty catalogue. Its `failures` entries contain `{module, reason: {code, message,
path, hint, details?}, cached}`, `warnings` contains structured reasons, and
`cached_modules` counts reused module results. EngineApp retains this report
with its catalogue so unrelated scans cannot overwrite it. Filtering affects
only available plug-ins; explicit scanning replaces the catalogue/report pair.
`plugin.scan {wait: false}` returns at once with the current catalogue and a
`job`: a worker scans every module in its own process (stock ones
too, since nothing may load in that thread; without the bridge the job fails
with `host.scan.unsupervised`), and the model thread installs the new pair
when the job is done. A background scan still running is returned instead of
a second one. Modules in the stock folder are never served from the scan
cache (2026-10-12): the script player's plugins are the scripts in its
library (ADR-0032), which its file says nothing about. Nor is a script
player or player export anywhere else (2026-10-14): a module whose file
holds the player's mark (`SUPPLE_SCRIPT_PLAYER_MARK`) gets no cache record,
and records written before then (without `version: 2`) are ignored.

### Native hosting boundary

macOS and Windows enable the engine library and CLI with native CLAP/VST3 hosting,
dummy audio and offline rendering. The platform's RT output must equal its
offline output, including the anticipative renderer. A native fixture test
runs this contract through both executors, Console 9, latency compensation and
multiple worker capacities. JACK/fake JACK and the hardware benchmark stay
Linux-only; an explicit JACK request returns backend.unsupported,
path /backend and a hint to select dummy. Both native platforms also enable
sandbox rendering through native audio-file I/O. Shared/dedicated bridge creation
uses the real native bridge through the same InstancePool load boundary; it
never substitutes a local instance. Native tests compare both isolation modes
through render-ahead and offline execution on macOS and Windows. Portable fault
fixtures verify shared-process failure propagation, dedicated-instance survival,
structured errors and restart ownership through InstancePool after crashes and
expired process deadlines.

`engine.start` defaults to JACK on Linux and dummy on other platforms. Its
registry documents `backend.unsupported` and the default difference, so the CLI's
play command also works with no backend flag on the native headless port.
Background jobs and render cancellation use core-base StopToken/JoiningThread;
Linux uses the standard types, while Apple uses the non-RT fallback in core-base.

### Control surface

The headless `play` CLI parses each numeric option completely and rejects
malformed, overflowing or non-finite numbers with `cli.number`, the option's
field path and a corrective hint before loading a project or opening a device.
`--seconds` accepts finite nonnegative durations; integer options require whole
decimal integers. Command schemas still validate the device/transport ranges.

The engine registers the session-model §7 command catalogue on the command
bus and exposes it through the control protocol (Unix socket), Lua and MCP (proxy
or in-process). Engine-specific commands are `engine.start {backend, device,
rate, block, hybrid_scheduling}`, `engine.stop`, `engine.status` and `engine.settings.set
{render_ahead_ms, worker_threads, …}`. `engine.status` (`EngineApp::engineStatus()`)
returns the full engine snapshot, including backend, rate, block, period,
latencies, xruns (device xruns plus `bridge_late`, the callback cycles a
bridged plug-in made late, ADR-0081), `bridge_timing` (live bridged call waits
and overrun causes, [Plug-in isolation](#plug-in-isolation)), callback deadlines ([realtime](realtime.md)), anticipation misses, process
errors, meter drops, MIDI state, scheduling, `cpu_placement` (`method`,
`preferred_live_helpers`, ADR-0120), `workgroup`, warnings, sync and `failed_fx` /
`failed_errors`. For frequent GUI updates, `EngineApp::deviceReadout()` returns
the `DeviceReadout` base fields from one `Backend::status()` read (`running`,
`backend`, `sampleRate`, `block`, `period`, `deviceLatency`, `xruns`,
`bridgeLate`, `processErrors`, `anticipationMisses`, `restartNeeded` and
`deadline`, zeroed while stopped).
`audition.play {path}` (a WAV, FLAC or MP3, absolute or a name in the
project's media folder, returning `path`, `seconds`, `sample_rate`, `channels`
and `truncated`), `audition.stop` and `audition.get` (`playing`, `decoding`,
`path`, `seconds`, `position`) play a file on outputs 1/2 outside the project
("File audition" above, ADR-0094), reporting `engine.stopped` or `audition.file`
on error and emitting `audition.error {path, code, message}` on a failed decode.
`OfflineResult::graph` supplies compiled graph text with input edges, residual
padding, `lat_in` (forward arrival diagnostic), `lat_chain` (compensated chain
latency) and `timeline_shift` (processing position minus node-input timeline
position).
The app emits `engine.restarting` and `engine.error` for device changes and
errors, `fx.failed` for failed processors and `record.error` or
`record.warning` for recording problems.

The GUI, headless socket and stdio MCP servers drive **main-thread service** on
notifications and the nearest deadline (ADR-0030), using `EngineApp::tick()`
as the explicit service call. `serviceFd()` exposes the app's coalesced relay;
`serviceFds()` snapshots local plug-in descriptor subscriptions (including
persistent probes and retired instances). `serviceFdReady()` checks that the
owner and registration still exist before invoking a plug-in. Consumers cancel
old watches before owners/fds can be destroyed or reused. Remote instances use
the same `setMainThreadWake` subscription contract; the bridge owns forwarding.

`tick()` drains and rearms the relay before consuming work, services instances,
consumes outputs and control MIDI, captures dirty state, updates failure
reports (`checkFailures()`), handles backend changes and autosave, then flushes
dispatcher work, job events and Lua events in the same pass. `checkFailures()`
keeps `EngineApp::reportedFailures()` (`FxFailures`) current with each failed
instance's reason and optional crash report ID, emitting `fx.failed` once per
new failure, updating an `incident` observed later without a second event, and
removing entries once recovered or restarted. `engineStatus()` passes its
`EngineStatus` into `checkFailures()` so `failed_fx` and `failed_errors` share
one pass and payload shape with `fx.failed`. Retained work blocked by a model
transaction resumes on commit or rollback. Inactive instances and persistent
probes keep their main callbacks, timers and FDs serviced, and probe outputs
leave unrelated FX untouched. Finished worker threads notify and are joined on
main.

Producers notify after publishing control MIDI (including drops), outputs and
output/voice drops, executor plan adoption, epoch/state transitions, failures,
backend status changes, job events and posted work. Unchanged audio blocks do
not wake main. JACK period changes update status; rate changes/shutdown trigger
restart. The installed backend relay outlives client close and is detached
afterwards.

`nextServiceDelayMs()` returns the minimum remaining service delay, or none;
`nextServiceDeadline()` maps that delay to an absolute steady-clock deadline.
Service time is monotonic (`serviceClockMs()`); command/history timestamps stay
wall-clock. `setFixedClock()` drives both for deterministic tests. Only changed,
named projects arm autosave, at 60 s since the last save/attempt; an overdue
edit is serviced immediately, and write failure waits another 60 s. Plain
learned controls commit after 300 ms at rest, except while a transaction is open.
Local plug-in timers participate even without an editor. Device restart uses
an immediate attempt, then 250/500/1000/2000/4000 ms retries, with the 30 s
give-up deadline taking precedence over a later retry. Give-up retains the
last backend error even when it expires before another attempt.
GUI meter consumers observe `meterActivitySequence()` before draining
`meters()`, then call `armMeterActivity(observed, minimumPeak)` only when visible
meters reach rest. Arm rechecks intervening publication. The default GUI floor
is 0.001 linear (-60 dB); sub-floor readings do not wake main. Moving meters
use GUI frame deadlines and remain disarmed; there is no per-block meter wake.

`engine.restarting {reason}` announces restart; exhaustion emits
`engine.error {reason, error}`. A restart whose device has not taken the
restored position within 1 s emits `engine.error {reason, restarted: true,
error}`: the engine runs, and the position stays queued.
The backend kind, block/options, transport position and loop are restored;
playback stays stopped. There is no global main-thread safety poll.

Replacing the project (`project.new`, `project.open`, recovery) keeps the
device and its options and starts another engine on them, stopped at 0, with
no loop or punch range. A restart under way then comes back at 0 too. When
that engine cannot start, the project is open and the engine stopped:
`engine.error` and a warning of the command say why.

The GUI shares one FD watcher for the app relay, local plug-in descriptors
and ModelLoop's wake pipe. Its nearest panel/service deadline bounds SDL's
wait; there is no service/control poll. Editor service does not duplicate
app timers, and remote editor work relies on the bridge wake contract.

The tick drains the devices' **control messages** for MIDI learn
(ADR-0027): each callback copies its notes, CCs, program changes and pitch
bends into a 1024-entry SPSC ring (`Engine::takeControlMidi`; overflow
counted, `controlMidiDrops`), and `EngineApp::pollControl` drains it, hands
the messages to `onControl` (the window app's action bindings and learn
dialog) and moves what is bound to them (`MidiLearn`), in this order: plug-in
parameters (fx `learn`), rack modules' knobs (module `learn`), then tracks',
sends' and VCAs' own controls (track/route/vca `learn`, ADR-0058). Each moves
through its own command (`fx.param.set`, `module.set`, `track.set`,
`route.set` or `vca.set`) with one gesture per movement, so group links, the
strip rules and touch/latch/write recording apply as for the fader. A plain
plug-in parameter moves on the running instance at once and enters the
project when the control has rested for 300 ms, as an edit in the plug-in's
own editor. A level follows the fader's travel (`supple::fader`),
a button flips per press (a note, a program change, a CC in toggle mode) or
follows an absolute CC (on above 63); a frozen strip's bindings move only its
volume, pan, mute and solo.
Nothing moves while `setLearning(true)` (a learn dialog listens); bindings
with `when_*` conditions ask `learnGate` and wait without one. The callback
publishes a batch and wakes main at once; the GUI needs no binding timer.
`lastTouched()` is the
parameter edited last from the window or a plug-in's editor (not by agents or
controls); `moveControl` moves any of these the way a binding does, for the
"last touched" actions.

### Benchmarks

- **B1 capacity:** generated session: N tracks, each a stock synth
  (Marram's pad in `host/engine/bench/session.json`; Orrery's reference
  patch until 2026-10-21) + stock EQ + stock
  compressor playing a 4-bar notation loop, one armed audio track with the
  same chain monitoring input; at 48 kHz / 64 frames on this machine: find
  the largest N with zero xruns over 5 minutes, with and without
  anticipative processing. What matters is the capacity itself, above all
  with anticipation, and how it compares with REAPER's (B2); there is no
  required ratio between the two modes (2026-10-21: the earlier target,
  anticipative on ≥ 3× off, is dropped).
- **B2 REAPER comparison:** the same structure in REAPER 7 (the stock synth
  loaded as CLAP in REAPER, ReaEQ/ReaComp substituted where needed and
  noted), same device settings, anticipative FX at its default; report N for
  both.
- **B3 latency/PDC:** impulse through chains with known latencies across a
  folder/send topology; outputs must align to the sample.
- **B4 determinism:** repeated offline renders (1, 2, 8 worker threads)
  byte-identical; real-time capture vs offline null.
- **B5 edit responsiveness:** 1000 random edits via the bus while playing:
  main-thread time per edit (p95 < 2 ms), no xruns, plan swap latency.
- **B6 isolation:** crash test ([Plug-in isolation](#plug-in-isolation)) + CPU overhead of synchronous background bridge vs
  in-process for 16 instances. `bridge-bench` (host/clap-host/tools) times
  bridged against in-process calls on the gain fixture per block size,
  stage count and isolation, paced like a callback; it prints its
  results.

Results are recorded with kernel, PipeWire version, quantum actually
granted, and CPU governor (read-only facts).

B1/B2 tooling: [tools/bench/README.md](../../tools/bench/README.md).
The command-built shared session, paced search and REAPER offline generator
are dry-verifiable. Real measurements require `SUPPLE_AUDIO_DEVICE_TEST=1`
exactly. The search retains every trial, independently confirms its candidate, and labels
a passing search cap as a lower bound. REAPER counts observed audio/media
underrun timestamp changes (multiple events between polls can be undercounted).

### Benchmark-only measurements

`EngineOptions::benchProbe` and `JackOptions::benchProbe` default to null.
Only `engine-bench` enables these pointers; there is no GUI preference.
`BenchProbe` owns preallocated, bounded single-producer sample arrays, one for
the backend and one for the renderer. Allocate it before start, retain it until
both stop, and inspect it only after producers join. One measurement interval
per probe; an atomic gate excludes preroll. Newest samples are dropped and
counted on overflow; a benchmark with dropped samples is invalid. No sorting,
allocation, formatting or logging occurs on a producer. Disabled probes read
no clock and allocate no engine storage.

The JACK timer surrounds the whole process callback, including all engine
chunks and backend bookkeeping in a granted period. Paced timing surrounds
one synthetic callback. Benchmark input is silence and physical outputs are
silenced after measuring the pre-output peak. Render-job timing surrounds
playing `processRendererBlock`, including pool join, excluding ring publication
and idle/pacing waits. Nearest-rank p50/p99/p99.9/max and mean are in microseconds;
load divides total time by the captured frame duration. Timing start/end reads
add measurement overhead. A sample begun before the gate closes may finish
after it; aggregate status snapshots can differ by one boundary cycle.

Ring low-water is a callback observation before consumption, after priming in
the current epoch: published renderer stream frames minus consumed stream
frames, clamped to zero. Publication of the stream counter can lag ring
publication; this is a conservative observed ahead distance, not an atomic
snapshot of every frontier ring or an assertion about minimum wake latency.
It is null when there is no sampled anticipative boundary (including an
all-live graph); observations and anticipation misses are reported separately.

`tools/bench` accepts 16 to 4096 frames per block and `--hybrid-scheduling
on|off` (default `on`, B1 JACK). B1 run JSON uses `supple.capacity-run/2.6`. It
records the `hybrid_scheduling` request and the actual `cpu_placement` so a
comparison can detect OS fallback. `preferred_live_helpers` excludes the
callback, and paced or non-RT JACK runs always report `system` placement.
`tools/bench/README.md` lists the fields added in each version.
`xruns` is a JACK server counter delta or null for paced runs.
`live_helpers` reports enabled live capacity (zero means serial).
`synthetic_over_budget` and `synthetic_late_wakes` are paced-only
counters (null for JACK). Callback `over_budget` is a duration test, never a
hardware xrun count. Requested block, granted quantum/rate and
`requested_settings_granted` are separate. Mismatched grants remain useful
fixed-run data but cannot pass a requested-setting capacity search. A model
tick that retires the engine after device loss aborts the run with
`bench.device_changed`, cancels automatic restart and never samples the retired
engine. No forced quantum or rate is applied. Optional third-party effect
fixtures take an
installed module path and descriptor ID; binaries are never vendored by the
harness. See the tooling README for schemas, limits and invocation details.

### Headless platform mechanisms

`EngineApp::serviceWaitable()` borrows its relay's typed source; `serviceFd()`
remains POSIX compatibility (-1 on Windows). Headless loops/MCP wait on the typed
source. Dummy/offline scheduling stays normal. Linux live affinity follows
[realtime](realtime.md) (ADR-0120). Windows High is a verified thread priority, macOS High a self-applied
QoS class; neither promises real-time callback scheduling. Backend helper setup
remains mandatory for real-time live multiprocessing. Process memory locking with
future/on-fault semantics and the CPU latency-device preference report unsupported
on macOS/Windows when requested; defaults remain off. RuntimeProtectionOps exposes
portable MemoryLimit/ProtectionWriteSize types, aliased to rlimit/ssize_t on Linux.
Chain/template/work-directory paths use core-base's platform roots.

Media cache identities use Linux/macOS stat fields or Windows volume/file ID,
size and last-write time; content hashes take precedence on every platform.
Preset/media publication never replaces an existing destination unless explicitly
requested. Linux retains reflink and hard-link publication; macOS copies to a
private temporary file before linking; Windows uses a non-replacing same-directory
MoveFileEx. Cache identity strings are internal and are not serialized.

### Native audio files

The audio-file library, engine/CLI and sandbox build on Windows as well as
Linux/macOS. Recording creation is exclusive: an existing take or link is
never replaced. Recovery opens the final path without following links; Windows
rejects reparse points and directories on the opened handle. Windows opens use
CreateFileW and permit read/write/delete sharing. Audio-file error messages
convert native paths explicitly to UTF-8, avoiding Windows ANSI conversion
exceptions for Unicode take names. Inspection and recovery can
coexist with a flushed writer. Recording and recovery positions are 64-bit on
all platforms (Windows long is only 32-bit). Recording's existing RIFF limit
and complete-frame recovery rule are unchanged; no file operations run on audio
threads.

RF64 rendering streams into an exclusively created sibling temporary file,
flushes its contents to disk, closes it, and atomically replaces the destination.
POSIX syncs the containing directory; Windows uses MoveFileExW with replacement
and write-through. External Windows readers denying delete sharing can prevent
publication; failure removes only our own temporary file and returns audio.write
with a corrective hint. Small renders retain core-base writeFileAtomic.

### JACK and the engine commands

- **JACK backend** (`jack.h`, `jack_backend.cpp`): libjack is dlopen'ed
  (default `libjack.so.0`) through our own declarations of the API subset we
  use, loaded once per path and never unloaded. The engine block is the
  largest callback: a device period larger than the block is split into
  block-sized calls (an odd period leaves a shorter last call), so period
  changes need no restart. The block is requested from PipeWire as the
  client's latency (`PIPEWIRE_LATENCY=<block>/<rate>`, set only for the
  `jack_client_open` call and only when the user has not set it) — a request
  the graph honours unless another client needs a longer period;
  `PIPEWIRE_QUANTUM` is not used because pipewire-jack maps it to
  `node.force-quantum` + `node.force-rate` (the whole graph).
  An explicit rate (`JackOptions::requestRate`, engine.start's `rate`) is
  suggested as `PIPEWIRE_RATE=1/<rate>` (`node.rate`: applied only while the
  devices are idle and the rate is allowed). `forceGraph` (engine.start's
  `force_graph`) sets `PIPEWIRE_PROPS={ node.force-quantum=<block>
  node.force-rate=<rate> }` (the rate only when given), forcing both on the
  graph while the client is active (ADR-0050). Every variable is set only
  for the `jack_client_open` call, and one the user set wins.
  `forceBufferSize` (`jack_set_buffer_size`) is the opt-in for benchmarks.
  The granted rate is the engine's rate, read once the client has run its
  first cycle (at most 1 s after activation): before that pipewire-jack
  reports its default rate or the latency request's denominator, and its
  rate callback flips while the client joins (a graph a browser started at
  44.1 kHz reads as 48 kHz). Only a later reported rate that differs from
  it is a rate change. A project at another rate plays at the device's
  (positions are in seconds, media is resampled to the plan's rate, plugins
  are activated at it; renders stay at the project's rate). Stop:
  the next process cycle makes the final zero-frame callback; if the server
  is gone or no cycle comes within 2 s, the client is deactivated and closed
  and the engine stops its plugins on the main thread. Xruns (server
  callback), rate changes and server shutdown are atomics read by
  `engine.status` (`restart_needed`); the model thread's service tick ([Control surface](#control-surface))
  restarts the engine after a device change. Tests use a stand-in libjack
  (`host/engine/tests/fake_jack.cpp`) that drives the
  process callback from its own thread and injects period/rate changes,
  xruns, stalls and shutdown; the real server is used only when
  `SUPPLE_AUDIO_DEVICE_TEST` equals exactly `1` (unset, empty, `0`, and
  all other values skip it):
  `SUPPLE_AUDIO_DEVICE_TEST=1 engine.tests -tc='real JACK*'` (2 s of silence
  at a 64-frame block). First run on this machine: 48 kHz, period 128 for a
  64-frame request, 0 xruns, final callback on the JACK thread.
- **Control:** `engine.start {backend: jack|dummy, block, rate, force_graph}`, `engine.stop`,
  `engine.status`, `transport.play|pause|stop|seek|get`. Transport actions
  wait (≤ 1 s) for two audio cycles so their answer is the new state; if
  the device has not run them by then (a stalled device, a starved
  renderer), the action is refused with `engine.transport`, whose hint
  points at `engine.status`, rather than answered with the old state. The
  request stays queued and takes effect when the device runs again, so it
  is not to be repeated. A
  recording started from stop under a scheduled playrate waits the same
  way for the renderer to take its start, and is refused alike; a restart
  whose device has not taken the restored position reports `engine.error`
  with `restarted: true` (below). The 1 s is `transportWaitSeconds()`: tests raise
  it to 60 s, so a starved runner never becomes a refusal (in process with
  `setTransportWaitSeconds`, for a binary a test starts with
  `SUPPLE_TEST_TRANSPORT_PATIENT=1`, which every engine and GUI ctest entry
  sets), and a test of the refusal sets a short bound of its own.
  `transport.stop` returns to where play started. `<slug>-engine play FILE`
  plays a project through the device from the CLI.

### Native device backend

`PortAudioBackend` implements Backend on macOS/Windows. `start()` accepts the
existing BackendConfig rate/block/channels; PortAudioOptions selects exact host
API and input/output names (empty: defaults). `driverDevices()` uses its injected
API for tests; static `devices()` uses the native API. Library initialization
and teardown stay off RT. Failed opens release every acquired stream/reference.
The Linux build compiles the driver-independent wrapper for fake-driver tests,
but never builds or initializes the PortAudio library.

`engine.start` accepts backend `jack|portaudio|dummy` and optional `host_api`,
`input_device`, `output_device`, `rate` (1..768000), `inputs` (0..64), `outputs`
(2..64) and `hybrid_scheduling` (boolean, defaulting to the application
preference, ADR-0120). Native stream audio inputs default to zero, outputs to two (the
GUI asks for every output of the chosen device, up to 64); JACK registers one
output per physical playback port, 2 to 64, unless `outputs` is given. The
engine writes every opened output channel (Device outputs, [realtime](realtime.md)). Both
native and JACK backends also clear any additional opened output channels to
silence before invoking the engine. `engine.inputs` lists `outputs`, one
`{channel, port}` per opened output (JACK: the playback port it connects to;
native: empty).
engine.start enables native MIDI inputs (ADR-0042). JACK keeps its capture/MIDI behavior. Native default backend stays
dummy (the GUI starts the saved device instead, ADR-0050); Linux's existing
default stays JACK. An explicit `rate` sets `PortAudioOptions::changeDeviceRate`:
CoreAudio switches the device's nominal rate (`paMacCoreChangeDeviceParameters`,
converting what it cannot run). WASAPI shared mode always requests Windows'
rate conversion (`paWinWasapiAutoConvert`) and the MMCSS `Pro Audio` task
(`paWinWasapiThreadPriority` with `eThreadPriorityProAudio`, leaving the WASAPI
callback at normal priority when MMCSS applies, while ASIO callback priority
remains the driver's choice, ADR-0120). These go through the optional
`PortAudioApi::streamInfo` hook (null in the fake driver), for both stream
directions. The CLI play command forwards these
fields through --host-api, --input-device, --output-device, --rate, --inputs and
--outputs. Device recovery retains them alongside block, anticipative and
`hybrid_scheduling` settings.

`engine.devices {backend: portaudio}` (the default) returns `devices` containing
`host_api`, `name`, `inputs`, `outputs`, `default_rate`, `default_input` and
`default_output`. It enumerates without opening a stream.
The result schema declares these required fields: host API/name strings,
integer input/output capacities, a numeric default rate, and boolean default
input/output indicators. `{backend: dummy}`
returns an empty list without library initialization. Linux portaudio requests
return backend.unsupported, path /backend and a JACK/dummy hint; JACK device
queries direct the caller to engine.inputs. A failed start carries its cause
in the code, set where the backend holds the PortAudio error number and host API
(or the JACK client status), so callers switch on the code, never the message
(the message stays the driver's text), each with a corrective hint:

| Code | Cause |
|---|---|
| `backend.host_api.not_found` | no host API by that name (`/host_api`) |
| `backend.device.not_found` | no device by that name, or no default (`/input_device`, `/output_device`) |
| `backend.device.ambiguous` | two devices of the host API share the name |
| `backend.device.no_inputs` | the input device is listed but has no inputs (an output-only device asked to record) |
| `backend.device.channels` | fewer channels than asked (`/inputs`, `/outputs`) |
| `backend.device.invalid` | `paInvalidDevice`: the device is gone, or (WASAPI) held in exclusive mode by another app |
| `backend.busy` | `paDeviceUnavailable`: held by another stream of this process (ASIO), or taken over by another app (Core Audio hog mode) |
| `backend.driver` | the driver or server did not start: on ASIO `paUnanticipatedHostError` (the driver failed to load or `ASIOInit`, as when another app holds a single-client driver); on JACK, no server answered |
| `backend.rate` | `paInvalidSampleRate` only: the device does not run at the rate (`/rate`); on ASIO also an interface that is not present (`ASE_NotPresent` maps to it), which the engine cannot tell apart. An omitted rate is the project's, so the hint names engine.devices' `default_rate` |
| `backend.unavailable` | the JACK library is missing or lacks the JACK API |
| `backend.config` | an invalid rate, block or channel request, or an invalid stream rate returned |
| `backend.open` | any other failure (another PortAudio error, port registration or activation on JACK, the device monitor) |

Duplicate matching names are rejected. No numeric device index is persisted across restarts.

Callbacks use non-interleaved float32 and paClipOff/paDitherOff. They call the
engine in chunks no larger than blockSize; period reports the complete device
callback size. Status exposes device input/output latency in frames, affected
callback xrun counts, and restart_needed/reason for loss or changed rate.
Period changes need no restart. A native device monitor observes state every
250 ms and wakes the app only for a restart transition. The monitor alone queries
native driver rates, including the initial observed baseline, and publishes
rate/loss flags through atomics. Owner-side status reads those flags and cheap
PortAudio stream info/activity; it never calls the native driver rate query.
Normal stop supplies a
final zero-frame callback on the device thread; a lost/stalled device closes and
joins before owner-thread lifecycle fallback, as with JACK. All native threads
and device-library initialization references are released on stop/destruction.

Backend's optional nativeThreadPolicy/prepareCurrentThread/releaseCurrentThread
hooks apply native policy on each owned thread before work and undo it at exit.
Native prepareLiveThread refuses cross-thread setup rather than silently
accepting normal-priority helpers; injected normal drivers retain normal setup.
Each helper class's non-RT startup barrier verifies all results before enabling
it, rolling back the class on refusal. Live setup failure disables that pool;
background/renderer failures warn and report the actual fallback class. Windows uses MMCSS `Pro Audio` (`AVRT_PRIORITY_CRITICAL` for live helpers and
`AVRT_PRIORITY_LOW` for render-ahead threads, independent of
`hybrid_scheduling`, ADR-0120), macOS device-derived Mach time constraints
(ADR-0038), reported as high/priority 0. On macOS the live helpers (excluding
the renderer and the background pool, which work ahead of the device cycle)
also join the opened device's CoreAudio IO workgroup
(`kAudioDevicePropertyIOThreadOSWorkgroup` of the stream's output device) from
their own thread, after the time-constraint policy and before receiving jobs,
and leave when they exit (stop, restart or device change all end the helpers).
A refused lookup or join never fails the start: the helper keeps its
time-constraint policy and `engine.status.workgroup` reports `state` (`none`,
`ready`, `joined`, `partial`, `failed`), the `joined` and `failed` helper
counts and the last refusal's `os_error`, `message` and `hint`. `partial` and
`failed` also add a start warning. The per-block path makes no workgroup call.

When `hybrid_scheduling` is active, `PortAudioBackend::placeLiveThreads`
applies platform hybrid placement before publishing the live pool (ADR-0120):
- **macOS (`method: "workgroup"`).** Under Automatic workers (`workers < 0`),
  reads `os_workgroup_max_parallel_threads` from the device workgroup. A
  positive width `W` reports `preferred_live_helpers = min(W - 1, helpers)`
  (counting the HAL callback as one thread) to bound automatic `LiveDemand`
  growth while preserving the blocking bridged floor. An unknown width (`<= 0`)
  or an explicit worker limit falls back to `system`. `cpu_placement` reports
  this width guidance while `engine.status.workgroup` separately reports actual
  helper joins.
- **Windows (`method: "ideal"`).** When a single active processor group exists,
  the process and every live helper thread have unrestricted group-0 affinity
  and no CPU Sets, and `GetSystemCpuSetInformation` exposes an unallocated
  hybrid layout with uniform efficiency class per core and at least two fast
  physical cores, applies advisory `SetThreadIdealProcessorEx` hints to the
  first `min(helpers, P - 1)` live helpers in wake order (one logical processor
  per fast core, leaving one fast core unhinted for the driver callback).
  This applies to both Automatic and explicit worker counts. On refusal the
  backend tries to restore earlier hints and reports `system`.

The native callback reports none because PortAudio
does not expose its thread policy; the OS/host API owns it. These are distinct from core-base's generic High
QoS/priority helper. Offline and dummy threads stay normal; background Normal opts out. Native
background elevation also requires leaving two usable CPUs free, as on Linux;
an oversized explicit pool stays normal with a corrective warning.

The fake API tests cover device selection, odd-period chunks, both executors'
exact offline equivalence, PDC/Console 9, several worker counts, failures and
final callback ownership. Real native device tests are skipped unless
SUPPLE_AUDIO_DEVICE_TEST equals `1`; default CI never opens a stream.

Native CoreAudio may perform host-side rate conversion when its nominal hardware
rate differs from the requested stream rate. Engine config reports the stream
rate; the monitor separately observes nominal hardware changes and requests a
restart. Hardware output conversion is outside the engine's exact-output
contract, which is verified at the float callback boundary.

### Native MIDI inputs

PortAudioBackend accepts BackendConfig.midiInputs and opens up to 16 native
sources: CoreMIDI protocol-1 channel messages on macOS, WinMM CALLBACK_FUNCTION
on Windows. `engine.start` enables these inputs without adding arguments;
`engine.inputs` lists their display/device names while running, empty while
stopped. Existing midiPortMask/routeMidi filtering, rechanneling, monitoring,
MIDI learn and recording use the same Backend MIDI interface as JACK.
The injected PortAudio constructor accepts an owned detail::MidiSource for
device-free tests; audio-only injected drivers return empty MIDI lists.

OS receive threads produce timestamped short channel messages through one
preallocated SPSC ring (2048 entries) per port, with a single producer per
source. Audio snapshots and drains each ring into `MidiPeriodBuffer` (shared by
native `MidiInputBuffer`, JACK and `DummyBackend`, ADR-0111), accepting at most
`kMaxMidiInputEvents` (1024) channel messages and `kMaxSyncMidiEvents` sync
messages per device period in port-index/arrival order. `MidiPeriodBuffer::finalize`
sorts with the shared allocation-free `supple::host::stableTimeSort`
(`host/clap-host/include/supple/host/time_sort.h`): linear pass when already
sorted, binary insertion sort for runs `<= kTimeSortSmallRun` (16), and
bottom-up `O(n log n)` merge reusing preallocated `block_` as distinct scratch
(falling back to `O(n log^2 n)` in-place `mergeInPlace` with recursion depth
`< log2(n)` when scratch is absent, short or aliased). Equal frames retain
port-index order, then arrival order within a port. Events rebase into each
engine chunk, including the final short chunk. No allocation, lock, wait or
logging on receive/audio paths. `Backend::midiDropped()` defaults to zero;
PortAudio, JACK and `DummyBackend` validate channel voice messages
(`validChannelMidi`: status `0x80..0xEF`, exact length, 7-bit data bytes) and
sync messages (`validSyncMidi` / `syncMidiSize`), counting rejected,
unsupported, out-of-range-port, non-finite-timestamp, zero-frame and
ring/period-overflow messages in `midiDropped()` and
`engine.status.midi_dropped`. Sync messages (Clock, Start, Continue, Stop,
Song Position, MTC quarter frames and the MTC full-frame SysEx) go to
`Backend::syncMidi()` instead (§ External sync); other system messages and
SysEx are dropped and counted per reported packet/buffer; driver-unreported
SysEx loss cannot be counted.
Two fixed WinMM long buffers are recycled on the monitor, never inside its
MIDI callback. Short-message reception does not depend on recycling them.

CoreMIDI host ticks use mach_timebase_info; WinMM milliseconds since start
use an immediately preceding QPC anchor, with nearest-epoch 32-bit wrap
reconstruction. At callback entry, timestamps in the preceding audio period
[end - frames/rate, end] map to [0, frames-1], rounded to nearest frame and
clamped at endpoints. This preserves received spacing with up to one period
of delivery delay; it is not sample-accurate hardware/ADC synchronization.
WinMM has millisecond resolution. Existing recorder capture-latency compensation
still applies. Names/indices remain fixed while running. The native monitor
observes source topology changes and publishes `engine.status.midi_devices_changed`
(true until stop/start), with midi_devices_message "MIDI devices changed; restart
the engine to pick up the new set". This advisory does not set restart_needed,
stop playback/recording or restart the engine. Removed inputs go silent; opened
ports/names remain fixed. Only an explicit user/LLM engine stop/start adopts the
new set. The monitor keeps checking audio rate/loss and recycling WinMM buffers
for surviving inputs after this advisory. Identical WinMM
device replacements with indistinguishable caps/names may not be detected.

No sources is success. Each refusing input is closed and skipped without
preventing audio startup or other MIDI inputs from opening. `engine.inputs`
and midiPorts() contain only opened inputs, with compact indices fixed before
audio starts. `engine.start`/`engine.status.midi_warnings` reports each skipped
input as {device, os_error, message, hint}; os_error is the numeric OS result,
and hint is "close the other application and restart the engine". A text copy
also appears in warnings. Source-wide setup failures are warnings too; audio
startup fails only for audio reasons.
Stop joins the monitor/audio callback before resetting/disposal of MIDI and
queue destruction. Linux keeps JACK and builds only device-free shared logic.
Real-device tests require SUPPLE_MIDI_DEVICE_TEST exactly 1; they use fake
audio and never open an audio device. Native SDK tests do not establish physical
input timing, disconnect reliability or performance on every driver.

### External sync

**Device input.** `Backend::syncMidi()` holds each callback's sync
messages from every MIDI port, sorted by frame: F8, FA, FB, FC, F2 lsb
msb, F1 dd and F0 7F id 01 01 hh mm ss ff F7 (`SyncMidiEvent`, up to ten
bytes, at most `kMaxSyncMidiEvents` = 512; more are counted in
`midi_dropped`). `syncMidiSize()` classifies them. JACK takes them from its
events; the native buffer keeps a 512-entry queue per port (`pushSync`,
`syncChunk`) beside the channel queues; CoreMIDI sends UMP type 1 through
`push` and reassembles SysEx7 (start/continue/end or complete) into the
full frame, keeping no other SysEx; WinMM's MIM_DATA system messages go
through `push` and a ten-byte full frame in a long buffer through
`pushSync`. `midiInput()` is unchanged. The dummy backend's `sync` option
scripts them for tests.

**Settings and status.** `EngineApp` holds `SyncSettings` (`sync.get`,
`sync.set`; ADR-0071 §2) and resolves them for the engine: the MIDI port by
exact name, else the first containing it (case-insensitive), none (with a
warning) while that input is disabled in its MIDI port record (ADR-0072;
its `offset_ms` moves played and recorded MIDI, not the chase, whose
latency is §9's and whose offset is `sync.set`'s); the input and
output channels against the device; the project's timecode; the freewheel
time from its frames. Unresolvable members become warnings in
`engine.status.sync.warnings` and `sync.set`'s warnings, as does an LTC
output channel a master's `hw_output` plays to. An LTC output channel the
device lacks uses its last output instead, with a warning. The owner-thread
`EngineApp::resolvedLtcOutputChannel()` shares that resolution with the GUI
(1-based, zero when LTC is off or no engine/output is available); the setting is
kept. `engine.status.sync`:
`{source, input, present, running, locked, state, bpm, timecode, rate,
chase_rate, error_ms, locate_ms, ltc_output, warnings}`.

**The callback.** `Engine::setSync(SyncConfig)` builds a `SyncRuntime` on
the main thread (libltc's decoder and encoder are allocated there) and
publishes it; the callback adopts the newest at the start of a cycle, and
`service()` frees those before the adopted one. After each cycle's
transport work (`cycleTransport`, count-in included) `runSync` gives the
runtime the cycle's sync messages, inputs and outputs, its device frames
(counted from start), the timeline it played (start and end, from the
rate clock), the plan's and the device's output latency and the device's
input latency, and the plan's time map. The runtime feeds the configured
port's messages to the clock or MTC receiver (ADR-0070 §3-4), or the
configured input channel to the LTC decoder at device frame − input
latency; gives the tracker each observation and the receivers' jumps; and,
while the source runs, updates the tracker with the heard local position
(processed timeline − output latency × speed) in the source's units: beats
for MIDI clock (the plan's time map; nominal speed bpm/60 there), timecode
seconds (timeline + project start + offset; nominal 1) for MTC and LTC. A
loss is final when nothing was observed for the freewheel time (0: at the
receiver's timeout); the tracker then resets. The chase rate is the
tracker's while the transport plays and the source runs (MIDI clock only
with follow tempo), held through a freewheel, else 1. The first clock after
Start or Continue has no tempo yet: its position is counted on at the
project's tempo. LTC output renders into its output channel after the
masters, labelled with what leaves with it: the runtime keeps the timeline
each cycle processed as spans (device frame, start, seconds per frame; two
at a loop wrap, split where the loop's end was reached; a ring of 4096) and
writes output frame d from the span covering d − the plan's latency, so LTC
names the audio it is heard with (the device's own latency delays both;
so does the hardware MIDI lead's audio history, which runs after LTC is
written, so the lead is not part of that latency).
Frames before the oldest span, or processed while stopped, are silent; a
start, locate or wrap (a step of more than a frame) starts the encoder
again at the next frame boundary; stopped, it is silent at once. The status is published
under a sequence lock (`Engine::syncStatus()`); the main thread is woken on
a change of presence, running, lock, a start, stop, jump, relocate request,
final loss, or a chase rate change (at most every 10 ms). Everything here
is `SUPPLE_RT`.

**The main thread.** `EngineApp::tick` re-resolves the settings (a no-op
when unchanged) and acts on the status (ADR-0071 §4): MIDI clock: Stop
pauses; running after Start/Continue (the first clock) seeks to its beat
plus (the measured seek time + the heard latency) × tempo / 60 (the
master's tempo, the project's before a second clock), − offset, and plays;
a Song Position change while stopped seeks there;
with follow tempo a relocate request seeks to the prediction. MTC/LTC:
running while stopped seeks to the prediction (timecode − start − offset at
the heard time) plus the measured seek time × the master's speed, and
plays; a relocate request seeks likewise; running backwards pauses; a jump
(full frame) while stopped seeks. A final loss pauses. Then
`Engine::setSyncRate(chase rate)` while playing, 1 otherwise.
The measured seek time (`locate_ms`) averages how long these seeks took on
the steady clock, each new one weighing half, clamped to 0-500 ms and
starting at 50 ms. `AppOptions::syncLocateSeconds` fixes it instead, for a
device whose time stands still while the main thread seeks: the dummy
backend's manual mode, in tests, which must not pass or fail by the wall
clock.

**The sync plan and the chase scale.** While `SyncConfig::listens()` (an
input source) `load()` compiles with `SyncOverrides`: the plan
follows it, and on an anticipative engine every node is live. When
`SyncConfig::chases()` too (MTC, LTC, or MIDI clock with follow tempo) it
is also `syncRate`: `rateEnabled`, `masterPlayrate.preservePitch`, clips'
stretch converters even at 1.0, `masterPlayrate.rate` = saved × scale.
Stretch at 1.0 is not a null: a chasing session's audio clips differ from
unsynced playback even when locked (a 441 Hz sine by about −25 dB of its
level in the tests); MIDI clock without follow tempo and LTC output alone
play the same samples as without sync. LTC output alone compiles no sync
plan. A change of `listens()` or `chases()` reloads; `setSync` resets the
scale to 1 when nothing chases. `setSyncRate(scale)` (0.25..4) publishes saved × scale as a scalar
control through `tryLiveEdit` and `applyScalarRate` (ADR-0046, ramp, 150 ms
low-pass, both
executors); on a plan without renderer nodes the control lands after the
consumed position plus headroom, not the render-ahead. The saved rate and
`transport.playrate.get`'s `requested_rate` never change; `setSyncRate` does
nothing on a plan that is not `syncRate`. `startRecording`
skips the queued-trajectory check on `syncRate` plans (the saved-rate check
stays), and its recorder is drift-tolerant there: a block whose timeline
position is within a block of the expected one continues the run (the take
drifts by the chase rate's distance from 1), only a larger jump starts a new
run. Offline renders compile without overrides.

### Native MIDI outputs

`BackendConfig.midiOutputs` opens up to 16 destinations; `engine.start` enables
it. `Backend::midiOutputPorts()` names them, fixed while running;
`engine.inputs.midi_outputs` lists the same names (empty while stopped).
Clock and MTC generation is § MIDI clock and MTC output. `writeMidi(MidiOutputEvent)` is
callback-only: 0-based port, frame within that engine chunk, size 1..10 and ten
inline bytes. Messages must be complete MIDI 1.0, including system realtime,
SPP, quarter-frame MTC and full-frame MTC SysEx. Running status and SysEx longer
than ten bytes are rejected. The default Backend has no destinations.

One fixed 1024-event budget spans the entire device period, even when audio
splits it into chunks. `MidiOutputCycle::write` validates each message via
`validMidiOutput` (`shortMidiLength` or bounded 10-byte `0xF0..0xF7` SysEx with
7-bit payload), rejects invalid messages, out-of-range ports/frames and budget
overflow, and `sorted()` orders accepted events with the shared `stableTimeSort`
using preallocated scratch (ties retain write order, ADR-0111). `writeMidi`
returns false on immediate rejection; accepted output can still be lost
downstream. `MidiOutputSender` tracks per-port drops (`portDrops_`, exposed via
`Backend::midiOutAsyncDropped(port)`) alongside aggregate `dropped_` so both
`midiOutDropped()` / `engine.status.midi_out_dropped` and per-port
`midi.outputs.get` count validation/budget, queue and device-write rejection,
non-finite timestamps and non-closing queued events discarded at stop. An event
due before the last one on its port is sent with it. Counters reset on start.
OS-accepted output cancelled at stop is not counted. DummyBackend can declare
ports/latencies and captures bounded output with absolute frames since start.
Read its capture only after manual run/stop, as for audio capture.

`midiOutputLatency()` / `engine.start/status.midi_output_latency` is a signed
frame array parallel to the port names: **audio output latency minus MIDI port
latency**. Positive L means an event at cycle frame f leaves MIDI L frames before
audio at f reaches the speakers. Future routing must delay MIDI by L plus the
user's signed offset; negative values require advance/lookahead. The backend
never applies that alignment itself. MIDI latency refers to the first byte;
external instrument processing latency still needs user calibration. JACK
subtracts each MIDI port's maximum playback latency from the first audio port's
maximum; optional missing latency reporting means zero. CoreMIDI/WinMM currently
assume zero MIDI wire latency, so the delta is the audio output latency estimate.

JACK registers midi_out_N connected to physical MIDI playback ports, clears
all buffers every period and writes sorted events at their frames. Native
audio publishes to one preallocated 2048-event SPSC queue per destination. Its
frame zero in the sink's clock is callback entry time plus PortAudio's
`outputBufferDacTime - currentTime - audioOutputLatency`; f adds f/rate, with
chunk offsets applied once. With no callback time info, frame zero is entry
time. Source clocks are Mach host time on macOS and QPC on Windows.

CoreMIDI shares the input client and sends protocol-1 UMP event lists with host
timestamps from a sender thread. Apple promises future timestamp scheduling,
but does not document a realtime-safe send call. System messages use system
UMPs and bounded SysEx uses SysEx7 UMPs. WinMM's sender uses MMCSS Pro Audio
(or highest thread priority), a high-resolution waitable timer and
midiOutShortMsg/midiOutLongMsg, all off audio. Eight preprepared long buffers
per destination bound in-flight SysEx. Expected WinMM jitter is roughly 1 ms;
no hardware timing measurement is claimed. There is no timeBeginPeriod or
system-wide configuration change. Both senders poll within 1 ms; CoreMIDI
submits future events to its scheduler immediately, WinMM sends when due. Late
events are sent late; future routing must provide scheduling lead time.

Refusing outputs are skipped, audio remains running, and
`engine.start/status.midi_output_warnings` contains device, numeric os_error,
message and hint (also copied into warnings). Names contain only successfully
opened/connected destinations. Topology changes latch midi_devices_changed
without automatic restart. JACK's optional registration callback conservatively
includes audio port topology. Native output monitoring uses the existing device
monitor. Stop first emits held-note releases from the final audio callback, joins audio,
then submits queued releases with sink timestamps of now and joins the sender. Other
future queued events are discarded. CoreMIDI never flushes endpoints; submitted
events drain and only the owned port/client is disposed (ADR-0072). WinMM
resets, unprepares buffers and closes owned devices; reset can send all-notes-off.

Device-free fake clocks exercise the production queue path, including scheduling,
loss and shutdown. `SUPPLE_MIDI_DEVICE_TEST=1` alone enables native device opens
with fake audio and no explicit MIDI sends. macOS/Windows native CI and physical
timing/disconnect validation remain pending. No additional SDK/library is linked.

### MIDI clock and MTC output

**Settings.** Clock output reads the same per-port record as hardware MIDI
routing (`MidiPortPreferences`, `midi_ports.h`; see "Hardware MIDI routing
(ADR-0072)"): routing owns `enabled`, `offset_ms` and `reset_on_stop`, and
the record adds `clock`, `transport`, `spp`, `mtc` and
`clock_while_stopped` (booleans, outputs only, validated by
`parseMidiPortPreferences`; `MidiPortSettings` carries them). The records
live in `midi_ports.json` (see "Hardware MIDI routing (ADR-0072)");
`EngineApp` is their only writer (`midi.outputs.set`),
and a malformed record is skipped at startup with a warning, as for
routing. `midi.outputs.set` resolves its port by a unique case-insensitive
match among present and recorded names (a port that is neither is refused,
as for routing: a record is made while its device is connected), applies
the edits, drops a record back at every default, then rebuilds the plan and
`applySync()`. `syncConfigFor` resolves each output
of `Engine::midiOutputPorts()` by its exact name into
`SyncConfig.outputs[i]` (`kMaxSyncOutputs` = 16): for an enabled port the
kinds, and `delay` = `midiOutputLatency()[i]` + offset in frames; a
disabled port sends nothing. While the sync
source is MIDI clock or MTC on an input whose device is that output (names
equal without capture/playback, in/out, input/output, midiin/midiout), the
kinds the master sends are cleared (clock, transport, SPP, clock while
stopped; or MTC), with a warning in the sync warnings and on the port;
`sameRuntime()` compares the kinds, so a kind change builds a runtime and a
delay change adjusts in place.

**The callback.** A runtime with any sending output keeps the span ring
(as for LTC output: the timeline processed per cycle, the stopped position
in stopped spans, two spans at a wrap, 4096) and per output a
`ClockGenerator`, an `MtcGenerator` (the project's timecode) and where the
last piece ended. Each cycle, after LTC, for each sending output i with
total delay D = plan latency + hardware MIDI lead + delay_i (never
negative once the plan's lead covers the port; see below), the window `[c, c + n)` reads the
timeline at `[c − D, c + n − D)` as pieces: spans clipped to it (before
the oldest: unknown, nothing sent), then, past the newest span (D < 0), a
prediction at its speed wrapping at the loop's end. Each piece at output
frame a: stopped: Stop if running, MTC stops, and when it is a stop or a
seek (more than 5 ms from where the last piece ended) Song Position and a
full frame where it stands; with `clock_while_stopped` F8 every
60 / (24 bpm) seconds at the tempo there, continuing the last clock's
phase. Playing: start (Start at or before beat 0, else Song Position of
the next 16th and Continue) when not running, locate (Stop, Song Position,
Continue; MTC full frame) on a step over 5 ms, then clocks and quarter
frames inside the piece, beats through the plan's time map with its exact
inverse. Events go through a 2048-entry buffer, filtered by kind (F8
clock; F2 spp; FA, FB, FC transport; F1 and the full frame mtc), to
`writeMidi` at `ceil(frame) − c`, while the period's buffer is short of
the release reserve (`kMaxMidiOutputEvents` − `kMidiReleaseReserve`, every
writer counted). A Stop may use the reserve. `Port::slaveRunning` is what
was last written to the slave (Start or Continue, or Stop), not the
generator's state. A Stop for a running slave that does not go out
(refused, or no room in the event buffer) sets `Port::stopOwed`, which
only a written Stop clears: the owed Stop goes at frame 0 of each later
period until the device takes it, and nothing else goes to the port
before it. If the transport resumed meanwhile, the generator is stopped
as the owed Stop goes and starts again in the same period, so the slave
hears Stop, then Song Position and Continue (or Start at beat 0), then
clock. A Start or Continue that does not go out (refused, over the
ordinary limit, which they may not exceed, or no room) leaves the
generator running for a slave that is not: the generator is stopped
without a message and begins again the next period, so the slave hears
Song Position and Continue from where the transport is then, until the
device takes them. Refusals and a full buffer count in
`Engine::syncOutputDropped(i)`, sent messages in `syncOutputSent(i)`
(reset at start). Count-in cycles do not play, so nothing but the
optional free clock goes out until the timeline moves. Offline renders
send nothing.

**Leaving.** `SyncRuntime::farewell()` writes Stop (FC) at frame 0 on each
port whose transport is running or owed a Stop, stops the generators and
ends the runtime's MIDI output. The callback calls it on the old runtime as it
adopts a new one, and on request: `Engine::stop()`, when the callback last
published `syncTransportRunning_`, sets `syncFarewell_` and waits for
`syncFarewells_` to count it (at most max(50 ms, 4 periods)), then the
plan's and device's latency (at most `detail::kMidiOutputCloseWaitSeconds`,
250 ms), before it sets `shutdownRequested_`. The next running cycle is
silent and calls `HardwareMidiRuntime::finish(closing)`, which releases the
routed notes still held: one shutdown path, the Stop before the note-offs
on each port. `Backend::stop()`'s final zero-frame callback calls both
again as the fallback for a device that ran no more cycles; every backend
delivers its MIDI (JACK in a real period, PortAudio to the native sender
as closing, the dummy backend into its capture). The sender's `stop()`
keeps `closingMessage()`s from its queues (note-offs, CC64/CC123 at zero
and FC), stamped `max(now, lastDue[port])` on CoreMIDI and now on WinMM,
drops the rest, and on CoreMIDI waits for the latest stamp (at most
250 ms) before the port is disposed.

**Status.** `midi.outputs.get` returns `{ports}`, and
`engine.status.midi_outputs` the same list (`EngineApp::midiPortsState`):
routing's port list (see "Hardware MIDI routing (ADR-0072)") with, for each
output, `clock`, `transport`, `spp`, `mtc` and `clock_while_stopped` as
set, `sends` (what goes out now), `suppressed` (set but not sent to the
sync master's device), `delay_ms` (plan latency + latency + offset) and
`sent` (clock and MTC messages since the engine started). `dropped` sums
routed MIDI, clock and MTC and the backend's asynchronous loss. The
routing grid's hardware column `clock` flag (`route.matrix`
`hardware_midi`) is true when `sends` has `clock`.

### Pan control MIDI learn

`track.learn.*` accepts `width`, `pan_left`, `pan_right` on channels and
busses with the pan shape (−100..100, centre detent, one percent per encoder
step), soft takeover allowed, and `pan_boost` as a switch like mute.
Masters refuse them with `track.strip_type`. Compensation edits preserve
the effective law's dB value and set its boost through `track.set {pan_law}`;
this records a writing envelope when the effective boost changes. Linked
manual edits carry positions relatively and mode/law absolutely; playback
of a member's envelopes never propagates through its group.

### MIDI sends

Every channel has prepared `midiPreFx` and `midiPostFx` event buffers,
independent of its instrument. Timeline events (including loops and master
playrate), monitored device events and incoming routes merge at exact frames
before feeding its instrument. MIDI routes can form A → B → C chains through
channels without instruments. Post-FX is the chain's MIDI bus after the
chain (below; ADR-0068). A frozen channel's
pre/post-FX MIDI is its timeline MIDI; no MIDI is recovered from its audio
print. Outgoing MIDI send changes do not invalidate the audio freeze hash;
incoming external MIDI remains unsupported for freeze.

Channel/Note Out → channel/Notes edges participate in graph order, mixed
cycle checks and read-ahead PDC. Source-track incoming routes also feed that
track's Notes readers, ordered before the rack without depending on the
track's audio result. All MIDI sources of live destinations run live; no
MIDI crosses frontier audio rings. Event queues and voice storage are
prepared on the model thread, bounded by `engine.midi_budget`. Route mute
releases delivered notes and unmute restarts keys still held. Post-fader
sends additionally follow source-strip mute; earlier taps do not. No audio
fader, pan or Console 9 stage alters MIDI.

Each channel's held notes take slots of a prepared pool sized by how many
can sound at once: the most item notes its timeline overlaps (plus a margin
of 16 for late releases), every live key when it has a MIDI input, and the
voices of each incoming send's source (16 per Note Out). Its sends carry
slot ids, a send's voices are its source's slots, and every queue and
budget multiplies these voice counts, never the number of notes in the
timeline. Event buffers are sized per block: a channel's timeline window,
a release per slot, live input, and for each incoming send the events its
source carries in any `block` consecutive frames (`midiWindow`) plus a
release and restart per source voice per mute transition. A PDC delay only
shifts a send's stream, so one such window covers a block whatever the
delay (the queue holds two, plus the delay at the source's per-frame rate):
a relay chain grows by each hop's own voices, never doubling per hop (a
six-hop chain of 32-note chords reserves 1767 events at its end). Adoption on the audio thread therefore walks the held voices:
item notes keep their slots by musical identity, live keys by key, routed
notes through the unchanged send that delivered them. A send whose route,
tap, channel filter or remap, PDC delay or ends changed starts afresh: what
it delivered ends at the next block's start (also downstream through relay
channels), then the notes still held start again, so an edit anywhere
upstream releases and retriggers instead of doubling a voice. An onset on an
input that is still held ends the held note first. Equal pitches from
separate sources stay independent: each holds its own slot. Notes or events
past a prepared capacity are dropped and counted with `voice_dropped`
(offline: a warning naming the track). The instrument retains its existing
4096-voice timeline/device budget; incoming routes add their voices. A send's
channel filter and remap apply to channel messages only; system messages
pass unchanged.

MIDI sends ignore solo: a solo-silenced source still plays its MIDI. In the
solo signal path a MIDI send between channels counts downstream only:
soloing its source keeps the destination it plays audible, while soloing
the destination does not un-silence the source's own sound (an audio send
does both ways, since the destination's signal contains the source's). At a shared frame releases normally precede onsets. If that
would put a voice's release before its own onset (late events or playrate
compression), the frame retains input chronology. Prepared sorting scratch
keeps both channel and Notes event ordering allocation-free. All-notes-off
releases stay at their controller, before a same-frame reattack.

### Hardware MIDI routing

Project schema 2.10 additionally accepts MIDI-only routes from channels/Note Out
to `to.midi_device`, addressed by `route.add/set {to_midi: name, midi: {}}`.
Taps, mute and MIDI channel filtering/remapping follow internal MIDI sends.
Hardware source nodes and their dependencies run live in both executors.
The callback uses prepared descriptors and fixed queues; offline renders
never write devices. Missing output names warn; duplicate ambiguous names fail.

Route delay is `plan.outputLatency - source.timelineShift - tappedLatency +
backend.midiOutputLatency[port] + offset_ms * sampleRate / 1000` (rounded to
frames). Negative minimum delay adds prepared audio lead to all MIDI delays and a
final audio delay; lead is limited to one second and reported by `midi_lead_frames`.
Ports that send clock, transport, SPP or MTC (ADR-0073) count with
`plan.outputLatency + backend.midiOutputLatency[port] + offset`, so a clock-only
port faster than its audio gets the lead too; the sync runtime's plan and heard
latencies include it, and clock follows a lead change at once (no slew).
Engine output latency, heard timing and recording account for it. History is
allocated on the owner thread only when publishing a plan with non-zero lead, and
runs only during non-zero lead or a tap crossfade. It continues across stop, locate,
loop wrap and lead-unchanged edits while lead is needed. The first negative-offset
route after an inactive history primes silence once. On return to zero lead,
owner-thread reclamation waits for the final crossfade acknowledgment and retirement
of every plan that could use it.

Boundaries drop only queued timeline-origin note-ons, retaining delayed live onsets,
releases, other messages and mute markers on reset-off ports; reset-on routes
invalidate their queues through the route generation. A lead change crossfades fixed
old/new integer-delay taps over 5 ms without clearing history or changing their
playback rate. Rapid edits finish the active fade, then fade to the latest target.
The initial plan primes its full lead normally.

No hardware delay may exceed ten seconds. Limits: 256 routes, 65,536 pending
messages, 16 ports, and the existing 1,024 messages per device period, shared by
routed MIDI, clock and MTC (`Backend::midiOutputUsed()` counts every writer):
stop-time releases, clock, MTC and every routed message but a release
(note-off, CC64 or CC123 at zero) stop at 1,024 − `kMidiReleaseReserve`
(512), and what that refuses counts as dropped, so the last 512 are left
for routed note-offs, a clock Stop and a stop's CC64/CC123 resets.
`HardwareMidiRuntime` (`hardware_midi.h`, ADR-0111) tracks active route slots in
one partitioned permutation array `slots_[256]` (`[0..activeCount_)` active,
`[activeCount_..256)` free) plus `activeRoutes_` for the current plan, visiting
only active slots/routes per cycle; `finish()` still processes port-disable
releases and deferred release retries even when a failed audio block skips
`collect()`. Conversion distinguishes channel-filtered or non-MIDI events
(`Ignored`, not counted) from malformed messages (`Malformed`: out-of-range
channel/key, non-finite NoteOn velocity or invalid short MIDI), counting
malformed messages alongside scheduling/queue/backend rejections per port in
`outputDrops_[port]` / `inputDrops_[port]`. Equal-frame
messages preserve route/event insertion order. Overflow is counted. Timeline origin
is captured with each stream event before a slot can be freed or reused, carried
through the FX bus and hardware queue, and retained for mute-retriggered notes.
Live/device and generated plug-in notes keep device time across boundaries on
reset-off ports. Route and source mute automation is evaluated on the tapped
stream's compensated clock, including its source shift and master playrate
trajectory. Channel post-FX and post-fader routes read the chain's final MIDI bus
(ADR-0068), including plug-in note output; pre-FX routes read the original stream.
The bus keeps the chain's input clock, so its tap latency cancels against delivery
compensation. New or re-timed post-FX routes restart the bus's held notes, including
plug-in voices, rather than the pre-FX pool. Rack Note Out events already include
their latency.

Port disable gates the next callback and releases notes before the render-ahead
horizon; enabling and timing changes adopt with their prepared plan.
Held notes release on removal, mute, disabling/re-timing, stop/locate when
reset is on, and engine shutdown. Releases include sustain-off; boundary and
shutdown resets add all-notes-off on used channels. These controllers share
hardware channel state. `reset_on_stop: false` retains timeline notes across
transport stops/locates; engine shutdown always releases. While stopped, this
preference suppresses only timeline-origin releases whose pre-block slot was
high and Timeline. Live onsets and releases pass even when a slot is newly
allocated or reused from a timeline note.
CoreMIDI shutdown
stamps closing releases at `max(now, lastDue[port])`, after accepted events,
then retains its port/client until the latest submitted timestamp, capped at
250 ms from sender stop (`kMidiOutputCloseWaitSeconds` and
`midiOutputCloseDeadline`, shared with a future final clock Stop). The wait is
on the control thread and covers the remaining scheduled plan/device delay.
Longer horizons can outlast that cap and require native validation. No
endpoint-wide flush is used. WinMM still drops future onsets and sends releases
immediately; JACK still writes its final period.

`midi.outputs.get` and `midi.inputs.get` return `{ports: [...]}` with name,
index (-1 absent), enabled, offset_ms, latency_ms, dropped and structured warnings;
outputs also have reset_on_stop. `.set {port, enabled?, offset_ms?, reset_on_stop?}`
(input omits reset) applies a machine preference. Port names resolve by a unique
case-insensitive match among present or recorded names, stored with the exact
spelling; unknown or ambiguous calls refuse with the available exact names. Offsets are finite -1000..1000
ms, positive later. Input advances clamp to this callback's start; positive
input offsets carry across callbacks. Existing record MIDI routes perform input
routing. Disabled inputs do not reach monitoring, recording or MIDI learn.
Status includes `midi_inputs`, `midi_outputs`, and `midi_lead_frames`. Each output reports `lead_ms`, the shared added latency
from the prepared note routes, also applied to live monitoring.
Per-port dropped counts route scheduling/rejection and attributable output
sender/device loss; native input losses without a retained port remain in the
aggregate `midi_dropped`. Port latency_ms is the signed backend latency before
user offset/lead; inputs currently report zero device latency.

The records are saved in `<config>/<slug>/midi_ports.json`
(`supple.midi_ports/1.0`: `{midi_inputs, midi_outputs}`, each a map keyed by
exact enumerated port name; `AppOptions::midiPortsFile`, `loadMidiPorts`).
Records retain unknown members, so a later version's survive edits. Defaults
are enabled, zero offset, output reset_on_stop true and every clock member
false. A disabled input also stops the sync chase from following it. The app
and the headless engine use the same file; embedded hosts may provide their
own persistence. Versions before this file kept the two maps in
`preferences.json`: while there is no `midi_ports.json`, they are read from the
`preferences.json` beside it and saved in their own file at once.

`EngineApp` is the records' only writer. A file it cannot use (damaged, or a
newer version's) gives the defaults and a warning in `midi.inputs.get` and
`midi.outputs.get`, and is kept as `midi_ports.json.bak` (core-json.md, "Settings files").
Startup skips each malformed MIDI record while retaining valid peers; a malformed input/output section is skipped as a whole.
`midi.outputs.get` / `midi.inputs.get` retain skipped names with structured
`midi.preferences` warnings (code, path, message, hint). A successful correction
clears that record's warning. Skipped raw JSON records (and malformed whole
sections) are retained and written back unchanged on unrelated edits. An explicit correction merges into the raw
object, preserving its other fields, then validates strictly before replacing it.
Command edits still use strict validation.

Hardware routes preserve scalar-rate and mix-only edit paths. Route, source
and VCA mute values are part of the coherent four-bank mix publication (ADR-0093,
ADR-0111); the callback updates its hardware gate consumers without a
plan compile.
Fader edits retain the running plan and prepared audio history.

### The FX chain's MIDI bus

A track's chain carries a MIDI bus (`midi_bus.cpp`). Per block, before the
note target's releases, `beginMidiBus` decides which note-output stages are
on the bus: running in this executor, processing, not quarantined and not
bypassed (a stage that faults mid-block emits its `lost` releases once before
dropping off the bus). Part −1 is the
pre-FX stream; part *q* is the *q*th note-output stage. A part reaches
stage *k* when it comes before *k*, is on the bus, and no replacing stage on
the bus lies between it and *k*; the pre-FX part reaches *k* when no
replacing stage on the bus lies before *k*. What a stage holds of a part
that no longer reaches it ends at the start of its block (the note target's
with its own releases); if the pre-FX part no longer reaches the note
target, its pre-FX voices end and it no longer hears that part.

After `finishTrackMidi`, `fillMidiBus` copies `midiPreFx` onto the bus,
marking a take's own notes and controllers (`midiChain`) so no plug-in of
the track hears them; sends still do. Before each stage, `feedMidiBus`
gives a note-accepting stage the bus, notes under `kBusNoteBase` + their
bus id (the note target skips the pre-FX part, which it already heard under
its own ids), validating note/MIDI addresses (`validNoteOnAddress`,
`validNoteEndAddress`, finite/clamped velocity, valid short MIDI bytes) and
merging by time via the shared `stableTimeSortWithScratch` (inline threshold
`kEventSortInlineLimit = 16`, per-node scratch ceiling `kMaxEventSortScratch =
65536` with allocation-free in-place fallback; `host::midiout::sortByTime` and
`MidiOrder::sort` fallback share the same `stableTimeSort`, ADR-0111;
`rack_midi.cpp` likewise validates addresses before voice tracking and releases
the actual held key without redundant channel sweeps). A track whose
`chain_midi` is `instrument` (`Node::midiBusOn` false) has no note-output
stages on the bus and feeds no stage: only the note target hears the
track's MIDI, and post-FX equals pre-FX, as before 2.10. A plug-in with
note ports and no audio ports runs in either mode, the audio passing it. After each
stage, `stageMidiBus` turns a note-output stage's output into bus events:
notes (and MIDI 1.0 note messages) take its voice slots, keyed by the
plug-in's `(port, channel, key, note id)`, with an end before an onset on a
held address and CLAP wildcard ends; all-notes-off ends that channel; other
MIDI passes. It also records, per output port below 8, the channels the
stage's MIDI moved a controller (not a channel mode message), pitch bend or
pressure on; Reset All Controllers clears one. A block whose output is lost
(`OutputEvents::lost`: a late or skipped bridged block, a failed bridge, or a
stage quarantined in this block via `clearStageFault`, ADR-0088, ADR-0112) ends
every held voice at frame 0 and sends Reset All Controllers
on each recorded channel, as the stage's output; `carryBus` keeps the
record with the held notes. Replace makes that the bus; merge interleaves it after the
bus's own events at each frame. `finishMidiBus` writes `midiPostFx`: first
the releases of post-FX voices of parts no longer reaching the end, then
the bus; `midiPostHeld` follows it, and post-FX send restarts read its
block-start copy. Every listening stage tracks its voices (`trackVoices`),
bus notes marked `kBusNoteOrigin`.

Bus ids are the pre-FX slots, then `kBusVoices` (256) per note-output
stage. Adoption (`carryBus`) keeps a continuing stage's held notes and maps
their old bus ids to new ones (same instance and FX id), maps pre-FX ids
by the pool's remap, carries `midiPostHeld`, remaps listening stages'
bus notes (else they end, at the start of the next block, also on a
listener other than the note target) and lets post-FX sends carry their
voices by the same map. A seek ends the pre-FX part's post-FX notes and what other stages
than the note target hold of it.

A note-output stage's sink holds `kBusOutputEvents` (1024, the bridge
arena's room). Bounds: a stage adds 256 voices and `kBusStageEvents`
(2 × 1024 + 2 × 256) events per block to the bus; `midiPostWindow` and
`midiPostRate` add two blocks and one of that per stage, plus a release per
bus voice; post-FX taps size their queues and voices from them. A
listening stage reserves what can reach it: the pre-FX part unless it is
the note target, and the stages ahead of it; a chain without note-output
stages reserves what it did before. A stage with note ports and no audio
ports (`midiOnly`) runs with no audio buffers; the audio passes it through
its compensation delay, and it is never oversampled. Bus notes keep the
chain's input time; post-FX taps add `latChain`.

### Audio hit and quantize commands

- `take.hits.detect {takes:[tk], sensitivity?:0..1}` starts a job. Multichannel
  positive log spectral flux, local thresholds, low-frequency weighting and
  sample-envelope refinement with an energy-rise gate generate stable original-source
  positions (the gate rejects periodic flux on sustained bass). Source
  content is checked before/after analysis. The posted completion checks project,
  branch, source identity and unchanged hit state, then records one atomic result
  edit for all takes.
  `job.get` becomes done only after that edit commits. Actions are not batchable;
  `take.hits.set` provides the batchable result edit. Cancellation/stale results
  commit nothing, and the log stores positions rather than rerunning the detector.
- `take.hits.set {take, positions:[seconds], source_hash?, algorithm?, sensitivity?}`
  replaces candidates; empty positions records analyzed silence. Positions are
  ordered and within the original source. The default algorithm is `manual`.
- `take.stretch.add {take, source_pos?, item_pos}`, `.move {take,index,item_pos}` and
  `.remove {take,index}` edit anchors. First add pins the item boundaries. Indices
  are zero-based in item-time order; move/remove operate on interior anchors.
  Linked peers receive the same source-relative edit, atomically.
  Omitting `source_pos` inserts an identity point on the current source map at
  item-local `item_pos` seconds, including the take's offset/rate and existing warp;
  audio timing stays unchanged until the marker moves. An identical existing point
  succeeds without duplicating it. A conflicting point still fails map validation.
  Warp peers receive the point once, with existing lock/freeze/mode checks;
  ordinary item/track edit groups do not propagate take-content edits.
- `audio.quantize {items:[it],grid,strength?,swing?,mode?,reference?,hits?,crossfade?}`
  consumes nonstale stored hits. Defaults: strength 1, swing 0, mode `warp`, first
  selected item as reference, hits `reference`, crossfade .005 seconds. `hits:merged`
  unions candidates in project time, coalescing within 5 ms. Grid is quarter-note
  beats in 1/1024..1024; strength/swing are 0..1. Odd grid points are delayed by
  `swing*grid/2`; nearest ties go earlier. Strength blends in project beats, then
  the tempo map converts back to seconds. Crossed/colliding anchors or boundary
  targets refuse the whole edit with a finer-grid/lower-strength hint.
- Warp quantize authors one shared map for aligned item spans, rates and pitches;
  all existing linked peers must be selected. Slice mode requires unwarped takes,
  splits all selected items at common times, then moves them identically. Strength
  zero splits without quantization. Short linear fades use pre-attack material;
  gaps fade to silence rather than synthesizing or repeating attacks.
- `audio.warp.reset {items:[it]}` removes active-take maps while preserving hits,
  scalar rate and pitch. `audio.warp.detach {items:[it]}` explicitly detaches selected
  active takes from phase bundles while retaining maps. Membership changes update
  all affected peers and respect locks.

`take.list` exposes `stretch_markers`, `transients`, `warp_peers`, `hits_stale`;
`session.describe` includes hit/anchor counts. All edit commands are one history
step, with structured errors and no source I/O in the quantization handler.

`take.set` accepts `rebase_seconds` for an item-left trim: it evaluates the source
map at the new origin and translates all anchor item times. It is mutually
exclusive with `start_offset`, which slips the map in source time. Changing
`playrate` scales anchor item times. `item.split` applies the same rebase to the
right take. Clipboard copies remap a complete warp bundle to fresh take IDs;
partial copies are independent. Edits that break a remaining bundle's alignment
fail at transaction commit, allowing a batch to move all members together.

### Mixing items to a new track

`item.mix-to-track {items:[it...]}` is a background action returning `{job}`;
`job.get` becomes done after one internal `item.mix-to-track.commit` edit (one
undo step) and its result holds `track`, `item` and `file`. It sums material
mid-session like a buss, rendering FX and joining files into one.

Only the selected items sound. Each plays through its channel's full strip:
take FX, item and take gain, fades and pan, the track's FX chain, its
automation (mute automation included), polarity/mono, fader and pan and the
console encode. The encoded outputs are summed and decoded by a
neutral buss with the project's `console_decode`: the render reads the pre-FX tap of a fresh buss under
the main master in a private snapshot whose only children are the source
channels (parent sends enabled), so the file is exactly what a new buss fed by
those channels hears at its input. With `none` the stages run
linear as everywhere else. Sends and the channels' own parent busses are not in
the path; every track's mute switch and solo, and VCA mute and solo, are
cleared in the snapshot, so the selection alone decides what is heard. MIDI
items play through the track's (or take's) instrument. Unselected items are
left out of the snapshot view, so plug-in key inputs fed by other tracks hear
silence. The master rate is not applied (the result plays under it).

The span runs from the earliest selected item's start to the latest one's end,
with no tail, as `item.consolidate` and `item.apply-fx` do; effects ringing past
the last item's end are cut. The result is a project-rate stereo 32-bit float
WAV in the project's media folder. The commit adds a new
channel, muted, named "<source> mix" for one source channel and "Mix" for
several; it goes after the last source track in arrange order, under their
common parent, else under the main master after the top-level strip holding
the last source (at the end of the main master's strips when that is under
another master). One item covers the span from its start; the source items
stay untouched. Selected items not on a channel refuse with
`item.mix_not_channel`, items on a frozen channel with `track.frozen`, a
selection with no unmuted material with `item.mix_empty`. Changed selected
material (`itemEditFingerprint`) or another project or branch at completion
refuse with `item.mix_stale` / the render target error; mixer changes made while
the job runs do not. Render warnings (missing media or plug-ins) and nonfinite
output fail the job with `item.mix_render`.

### Consolidating items

`item.consolidate {items:[it...]}` is a background action returning `{job}`.
`job.get` becomes done only after one atomic edit publishes all results; its
result contains `items` and audio `files`. Partition the explicit selection by
track and active source kind: one audio and one MIDI result at most per track.
Each spans its group's first start to last end. Audio uses only active takes;
inactive alternatives remain available through undo. A MIDI group of several
items becomes one item from the first start to the last end with what each
item's heard take plays (looped passes unrolled, notes ending by their item's
end; gaps empty, overlaps layered), keeping the earliest item, its id,
settings, take name and take FX. A lone MIDI item whose takes are all MIDI
(two or more) has them layered into one take; any other lone MIDI item stays
unchanged. A selection with only such unchanged groups has nothing to
consolidate (`item.consolidate_empty`).

Audio capture bakes item mute/gain/fades, take gain/pan/polarity/channel mode,
take envelopes, source looping/rate/pitch/warp and take FX with their automation.
Track/input FX, strip controls, routing, VCA and master-rate conversion stay live.
The existing renderer captures PreFader from a derivative snapshot with the target
track's processing/input routes neutralized; PreFx is before item sources and
is not a suitable capture tap. Take output is cropped to its item bounds as in
playback, leaving silence in gaps and layering overlaps. No extra tails are added.
The result is project-rate stereo float WAV, placed with project sample-boundary
rounding, in the project's media folder. Keep the earliest item ID, placement,
lane/timebase/group and presentation, replacing its takes with one neutral take:
zero source offset/pitch/gain/pan, unity rate, normal channels, no envelopes/FX,
looping, mute or fades. Track processing then applies once.

`model::consolidationGroups` is the shared read-only command/menu planner.
Different lanes or item-group tokens within a partition refuse with
`item.consolidate_layout`. `completeItemSelection` reuses audio-warp validation
and requires all affected warp owners and linked edit peers, respecting locks,
freeze and group suspension; incomplete selections report a repair hint.
There is no additional item-count cap: existing source and render sample budgets
apply to each capture. `itemEditFingerprint` guards selected material and owned
automation/timing without including unrelated mixer controls; IDs normalize for
branch replay. Input hashes include all preparation peers (even inactive takes
whose channels influence bundle phase), are checked on the worker, and file stamps
again before publication. Project/branch/destination changes or changed selected
material refuse the completion with `item.consolidate_stale`.

One internal `item.consolidate.commit` edit verifies saved media, attaches all
audio results and merges MIDI atomically. Replay reuses those files rather than
rerendering FX. Published files remain available to history, undo and project
copies. Errors carry paths and repair hints; source/render problems must be fixed
before retrying. No sample processing or I/O is added to audio executors.

### Exporting an item

`item.export {item, path}` is a read-only action: it writes a file and changes
nothing in the session. It exports the active take over the part the item covers,
so trims and splits are respected: a split piece exports only its own part.

Audio is written raw: the source's own samples, sample rate and channel count,
with no item or take gain, fades, pan, polarity, channel mode, take or track FX.
The span is in source time: from the source position at the item's start to the
one at its end. Without an active warp map that is `start_offset` to
`start_offset + length * speed`, where `speed` is the playrate times the pitch
ratio when pitch is not preserved (the playback variant's speed); with one it is
`audioSourceAt` at the item's two ends. Rate, pitch and warp decide the span but
are not applied, so the file lasts the source time the item reads, not the item's
length, when the rate is not 1. A looping item ignores markers, as playback does,
and wraps around the source as heard (a loop longer than its source repeats it);
a non-looping item's span outside the source is silence. Ends round to the
source's sample grid (`samplesAt`), so a split's pieces tile the source without a
gap or an overlap. A 16- or 24-bit PCM WAV source keeps its format (written
without dither, so it is bit exact); every other source is written as 32-bit
float WAV. Exports over the renderer's 2^28-sample budget refuse with
`item.export_too_long`.

MIDI is what the item plays (consolidation's heard-take helper: the source window,
looped passes unrolled, a note held into the start begins at 0, notes ending by
the item's end), in item beats from 0 at the source PPQ, as a format-0 Standard
MIDI File with the tempo and meter in effect at the item's start (one of each).

Relative paths resolve against the work directory like `project.save`; a path
without an extension gets `.wav` or `.mid`; a mismatched one is
`item.export_extension`. Missing folders are created and an existing file is
replaced, except the project's own media (`item.export_path`). An empty take is
`item.export_empty`; an unreadable source is `item.export_source` with a relink
hint. The result gives `path` and `format` (`wav` or `mid`), plus
`sample_format`, `sample_rate`, `channels` and `frames` for audio or `notes` for
MIDI. The source is decoded on the command thread (as analysis commands do); no
audio executor is involved.

### Healing audio splits

`item.heal {items:[it...]}` is a pure edit returning surviving `items`, one per
track, in one undo step. `model::healingGroups` is the shared read-only eligibility
and reconstruction helper. Each selected track must have at least two consecutive
audio pieces on one lane, with complete linked/warp selection. No source I/O,
sample search, live-plugin queries or rendering happens in the handler.

Touching pieces must meet at the same project sample boundary, without interior
fades. The one overlap exception recognizes unchanged Slice-at-hits pre-roll:
at most 50 ms, bounded by half the preceding logical slice, matching linear
zero-curve interior fades, and the same global source map through the overlap.
Gaps, moved pieces, nesting, unrelated overlaps and altered interior fades refuse.
Healing restores continuous pre-split/pre-slice audio; removing the generated
internal fades intentionally differs from the currently faded slice mix.

Items must match lane, stored/effective timebase, loop, mute, gain, group token,
take count/order and active index. Every corresponding take must be audio from
the same media ID, with matching stored properties, including rate/pitch/mode,
gain/pan/polarity/channels and original-source marker/transient metadata. Source
offsets and complete stretch maps must represent the same rebased source map on
the project sample grid. Keep the first item/take IDs and full authored maps,
first fade-in and last fade-out (complete shapes/curves), and first presentation/
snap point. Extend only the full span and remove redundant right-hand objects.

Take FX chains must match their complete stored plugin/settings/patch/parameter/
state-blob values and normalized owned automation; instance activity is irrelevant.
No special normalization of drifting stored FX state is performed. Corresponding
FX envelopes retain their full matching original curves/automation. Take-relative
envelopes may join constant or linear seam continuations, with copied automation
rebased to the original origin. An unrecoverable nonlinear seam refuses with
`item.heal_envelope`; differing stored FX refuse with `item.heal_fx`, and so do
corresponding FX whose modulation routes differ (the same source, parameter,
depth, `enabled` and `lane` per route; ADR-0096 M5, the contract), with a hint
of their own: make the routes match with `modulation.set` or
`modulation.remove`. The right-hand routes go with the right-hand FX. Their
twins live on at the left, so no `modulation.removed` warning is given for
them. Other
incompatibilities use `item.heal_incompatible`, all with a Consolidate hint.

All original left-side warp peers must be represented by compatible selected
chains. Retain their original take IDs and reciprocal ordering; right copies
must be detached as the split command leaves them. Validate restored spans/maps
with existing `validateAudioWarp` and group validation, without a second bundle
alignment implementation. Removing takes also removes owned envelopes' automation
items, so neither healing nor consolidation leaves orphaned automation blocks.

### Splitting at a prior zero crossing

`item.split {item, at, snap?: none|zero_crossing, bypass_groups?: false}` keeps
the existing `{left, right, linked_left?, linked_right?}` result. `at` is a project
beat strictly inside the item (`item.split_range` otherwise). Default `none`
preserves the ordinary audio/MIDI split. `zero_crossing` requires an active audio
take: MIDI and empty takes return `item.split_not_audio` with a hint to use
`snap: none`. The GUI skips those items before issuing calls.

The command searches the existing immutable prepared playback source, before
take FX, fades, gain/pan, track processing and master transport-rate conversion.
Scalar resampling/stretch/pitch, source offset, looping and item-local warp audio
use the playback clip's sample/offset rules. Channel mode is applied first; normal
stereo uses the channel with greater squared-sample energy in the search window,
left on ties. This avoids anti-phase cancellation and silent-channel bias; only
the first stereo pair is heard by current playback. MonoMix explicitly sums that
pair. ReverseStereo swaps the pair; temporal reversal is not a take feature.

Search at most 100 ms backward in item/project time, excluding item boundaries.
Choose the latest sample boundary at or before `at` with an exact zero or a sign
change from its predecessor; do not interpolate or search forward. Nonfinite
pairs are ignored. A fractional cursor in silence stays exact; without a crossing
(including DC), keep the requested cursor. A crossing in one channel does not
guarantee silence in the other or account for discontinuities caused by FX.

The source snapshot must match the active take's source settings and media
identity; warped data also requires matching item duration and phase peers.
`item.split_source_pending` asks callers to start the engine if necessary, wait
for preparation and retry. `item.split_source` asks them to repair/relink failed
media. No decoding, stretching, file access or new cache is introduced in this
edit handler. Multi-item batches may consume the same matching source snapshot.
Linked peers split at the initiating item's resolved beat, without independent
searches. Existing locks, freeze and warp-bundle validation remain in force.
History logs the resolved beat with `snap: none` so branch replay needs no audio
search or source preparation. Each successful command or batch is one undo step.
