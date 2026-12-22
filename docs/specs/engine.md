# The engine: from a session to sound

How a version of the project becomes a *plan* that audio threads can run, what a plan promises, and how it is
edited while it plays. The other specs of `host/engine` build on this one: [who runs a plan](realtime.md),
[what moves its parameters](automation.md), [the launcher](launcher.md), [the playrate](playrate.md),
[plug-ins](session-plugins.md), [rendering](render.md), [racks](rack.md).

| Part | Where |
| --- | --- |
| the plan, by subject | `host/engine/src/playback/plan.h`, `plan_signal.h`, `plan_clips.h`, `plan_automation.h`, `plan_mix.h` |
| compiling a session | `host/engine/src/playback/plan_compile.cpp`, `plan_notes.cpp`, `plan_modulation.cpp`, `host/engine/src/launcher/clip_player.cpp` |
| latencies, buffers, starting plug-ins | `host/engine/src/playback/plan_prepare.cpp`, `buffer_pool.cpp` |
| running one block of a node | `host/engine/src/playback/plan_process.cpp`, `plan_stage.cpp`, `plan_events.cpp`, `plan_takes.cpp` |
| faders, pans and console stages | `host/engine/src/playback/strip.h`, `pan.h` |
| locating, carrying state into the next plan | `host/engine/src/playback/plan.cpp`, `plan_carry.h` |
| edits without a new plan | `host/engine/src/playback/mix_runtime.cpp` |
| plug-in instances | `host/engine/src/plugins/instance_pool.cpp` |

## What a plan is

A plan is compiled on the main thread from one version of the session, for one sample rate and one largest
block. It owns or leases everything it plays, and its graph never changes afterwards. An executor changes only
the running state in it, and only of the nodes it runs.

- **The audio path finds everything ready**: buffers, cursors, room for events and for the voices that can
  overlap. A block that needs more than was reserved drops and counts, and never allocates.
- **The same session gives the same plan.** `dumpPlan` (`host/engine/tests/playback/plan_dump.h`) writes out every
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
[realtime](realtime.md) ([ADR-0024](../decisions/0024-live-multiprocessing.md)). Windows High is a verified thread priority, macOS High a self-applied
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
