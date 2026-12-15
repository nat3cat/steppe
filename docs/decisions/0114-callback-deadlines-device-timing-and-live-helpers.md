# ADR-0114: Callback deadline telemetry, live device timing and adaptive helpers

**Accepted 2026-12-14.** Amends [ADR-0012](0012-anticipative-processing.md),
[ADR-0024](0024-live-multiprocessing.md),
[ADR-0028](0028-renderer-wakeups.md) and
[ADR-0085](0085-live-helpers-park-while-bridged.md). See the
[engine contract](../specs/engine.md) §1.6, §2.1–§2.3, §4 and plug-in
notifications.

**Amendment, 2026-12-15:** [ADR-0120](0120-hybrid-cpu-scheduling.md) refines
Automatic `LiveDemand` expansion, retirement and edit carryover around Linux
fast-core width and bounds Automatic width on macOS by the device workgroup
recommendation.

## Context

Device callbacks lacked deadline telemetry, oversize block guards on both
callback executors and a final non-finite output scrub after audition and sync
mixes. Backends can change device periods or port latencies mid-run while audio
rings stay fixed once callbacks start, and a failed deferred playrate edit could
drop pending device-latency or plug-in notification reloads. Fixed live-pool
width also woke helpers on light graphs, held idle helpers through serial master
chains and ran large callback transport resets sequentially.

## Decision

- **Deadlines, oversize guards and output scrub.** Time every nonzero-frame
  callback quantum (including MIDI lead delay and wakes) against its frame
  budget in a single-writer histogram with 1% buckets capped at 200%.
  Report the counts and p99 from one copy of the histogram in `engine.status.deadline` (`quanta`,
  `over_budget`, nearest-rank `p99_load`, `max_us`, `oversize`,
  `nonfinite_samples`), separate from `xruns`. Both callback executors reject
  callbacks exceeding the plan block size by outputting silence, holding
  position and counting `oversize`. After audition and LTC and before MIDI lead
  delay, a branch-free pass zeroes NaN and infinite samples on opened outputs
  and leaves finite values unchanged.
- **Live device periods, latencies and deferred reload retry.** Fix anticipative
  ring room at start to cover render-ahead at `max(192 kHz, requested rate)`,
  `max(8192, requested block) + renderBlock` and two render blocks, allocating
  whole chunks plus two so rings keep fixed storage. Update the atomic
  render-ahead horizon and pre-roll (covering render block, cycle frames and
  device period up to the horizon) when the device period moves, waking the
  renderer on growth and warning if a period exceeds ring room. JACK binds
  optional graph-order wakes. Device latency changes update sync, LTC, meter
  clocks and new recordings immediately and recompile once per new output
  latency when the active plan depends on it (rate-enabled plans or hardware
  MIDI lead). During a deferred playrate edit, defer device-latency latching and
  coalesce consumed plug-in or held-live reloads into a pending flag so a failed
  deferred compile or newly deferred reload retries once deferral clears.
- **Adaptive live helpers and parallel callback resets.** Compute each graph's
  serial suffix (`serialFrom`) once at build time. The live pool publishes only
  the parallel prefix `[0, serialFrom)` and the queue head count where all
  prefix tasks are claimed. Idle helpers exit immediately once every prefix task
  has an owner, and the callback closes the job and runs the serial tail while
  helpers finish departing before the final join. Under Automatic workers,
  `LiveDemand` publishes chosen width (blocking stale wakes from wider jobs),
  seeds helpers from static prefix cost (1 per task, stage or module, plus 28
  per runnable instrument, 160 weight per helper) with a parallel bridged floor
  and adapts over 128-callback windows (growing after 16+ callbacks when more
  than one passes 28% of period for elevated helpers or 40% for normal helpers,
  doubling quiet hold up to 64 windows on rebound and shrinking after 4+ quiet
  windows at or below 15% p99). Explicit counts keep full capped width. On
  callback transport resets with 16+ owned instances and `parallelism > 1`,
  share in-process `reset()` calls across the live pool and keep bridged resets
  sequential on the callback under its bridge deadline.

## Consequences

Callers observe callback headroom, oversize drops and scrubbed outputs without
callback locks or allocations. A period past ring room warns for a restart and
keeps playback and recording running. Light graphs avoid wake cost, heavy or
bridged graphs scale automatically and helpers leave before master summing.

## Alternatives considered

Resizing rings on a period change would pause the callback or replace storage
under active readers. Holding helpers through the master chain or waking them on
small resets adds synchronization cost with no parallel work left. Reacting to
single-callback spikes would oscillate on ordinary scheduler jitter.
