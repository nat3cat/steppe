# The engine: from a session to sound

How a version of the project becomes a *plan* that audio threads can run, what a plan promises, and how it is
edited while it plays. The other specs of `host/engine` build on this one: [who runs a plan](realtime.md),
[what moves its parameters](automation.md), [the launcher](launcher.md), [the playrate](playrate.md),
[plug-ins](session-plugins.md), [rendering](render.md), [racks](rack.md).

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
and MIDI notes held across a loop or the item's start are struck there and end where they should
(`model::SourceBeatMapping`, which the pictures of takes use too). A take's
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
and overrun causes, [plug-ins in a session](session-plugins.md)), callback deadlines ([realtime](realtime.md)), anticipation misses, process
errors, meter drops, MIDI state, scheduling, `cpu_placement` (`method`,
`preferred_live_helpers`, ADR-0120), `workgroup`, warnings, sync and `failed_fx` /
`failed_errors`. For frequent GUI updates, `EngineHost::device()` returns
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
reports (`PluginFailures::check()`), handles backend changes and autosave, then flushes
dispatcher work, job events and Lua events in the same pass. `PluginFailures::check()`
keeps `EngineApp::reportedFailures()` (`FxFailures`) current with each failed
instance's reason and optional crash report ID, emitting `fx.failed` once per
new failure, updating an `incident` observed later without a second event, and
removing entries once recovered or restarted. `engineStatus()` passes its
`EngineStatus` into `check()` so `failed_fx` and `failed_errors` share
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
- **B6 isolation:** crash test ([plug-ins in a session](session-plugins.md)) + CPU overhead of synchronous background bridge vs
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
