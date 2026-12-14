# ADR-0111: Coherent mix controls, bounded MIDI ordering and streaming loop history

**Accepted 2026-12-14.** Amends [ADR-0060](0060-mix-value-edits.md),
[ADR-0061](0061-automation-write-holds.md) and
[ADR-0080](0080-midi-recording-recovery.md). See the
[engine contract](../specs/engine.md) §1.4, §1.6, §4 and the MIDI sections.

## Context

The two audio executors could apply parts of different mix edits in one
block. The previous sequence check detected a race after it had already
changed the running controls. A reverse-ordered MIDI burst could cost
quadratic work, and recording could run out of space for loop boundaries
after 4,096 wraps even if the disk writer was keeping up.

## Decision

Keep the work of each audio block bounded independently of the edit rate
and recording length.

- **Mix.** The control thread publishes one complete bank. Two readers can
  each pin one older bank, so four banks always leave one free for writing.
  The renderer and the whole-graph callback share a reader slot because
  those modes are mutually exclusive. The split callback has the other.
  A reader pins the index and checks the entire versioned token before
  copying any controls. If publication raced it, it keeps the last coherent
  controls for this block. Helpers see only the executor's copy.
- **Holds.** Seed the first bank and the executor's initial values before
  publishing a plan. Carry release generations by envelope ID. A release
  followed by a new hold must clear the old latch even when the control
  thread defers both changes or an executor skips an intermediate bank.
- **MIDI.** Validate messages before indexing voice tables and count
  malformed or dropped traffic. Share one stable time sort from the host
  through the graph and device. Use preallocated scratch when available and
  an in-place merge otherwise. Keep the graph's same-frame note rules.
  Track active hardware routes and retry pending releases until they drain.
- **Recording.** Stream the file frame and timeline position at each
  discontinuity to the writer through a 4,096-entry single-producer,
  single-consumer ring. The writer owns the growing history. It drains
  boundaries before publishing journal progress. The recording and recovery
  formats stay the same.

## Consequences

Coherent publication can delay an edit by a block. Ordered MIDI takes one
linear pass. Unordered events cost O(n log n) with scratch or O(n log² n)
without it. Neither path allocates on the audio thread.

The ring limits outstanding boundaries, independent of how many passes
the take already contains. If the writer falls that far behind, stop capture
at the last placeable frame and wake the main thread. Report
`recording.loop_runs_full` immediately through `record.error` and again
with the retained take at stop. Sidecar recovery accepts up to 256 MiB.

## Alternatives considered

Retrying a sequence check in the callback would let sustained writes delay
audio. Unstable sorting can reorder simultaneous notes. A larger fixed
array of loop boundaries would only postpone the same recording failure.
