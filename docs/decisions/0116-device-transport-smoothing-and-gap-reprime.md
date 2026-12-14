# ADR-0116: Device transport smoothing, gap re-priming and interim monitoring

**Accepted 2026-12-14.** Amends [ADR-0012](0012-anticipative-processing.md) and
[ADR-0107](0107-unified-executor-lifecycle.md). See the
[engine contract](../specs/engine.md) §2.1, §2.3, §2.5 and implementation notes.

## Context

Transport stops, pauses, seeks, epoch changes and anticipation misses cut
device playback abruptly at arbitrary sample levels, producing audible clicks.
In non-split anticipative playback, resuming immediately after a miss could
play a few frames at a time and stutter instead of rebuilding pre-roll. In
split anticipative plans, a seek or pause awaiting renderer placement silenced
the whole device until `epochDone_` caught up, cutting monitored inputs.

## Decision

Smooth playback once, where the callback writes the device. At a cut, let
the last finite sample decay under the next output. Raise the next valid
program frames from zero. Both curves last about 3 ms, use a raised-cosine
table and can span callbacks. An explicit silence on process failure or
oversize cancels the decay. First play, uninterrupted loops and ordinary
plan swaps retain their samples.

Exclude every output reached by monitored input, including a channel that
also carries playback. Keep exclusions from both sides of a plan change
until the transition ends. Add clicks, audition and LTC afterwards. In a
split plan use the playback frontier to identify gaps. A missing recording
chunk has no bearing on what the listener hears.

While waiting for a seek or pause to be placed, run live monitors as if
stopped. Hold position and capture until placement. An exact handoff from
the renderer stays silent during this interval to protect its carried state.
After an underrun in a non-split plan, allow up to one pre-roll to refill
the playback ring, counting each missed cycle.

## Consequences

Recording, metering and offline export keep the raw program. Equivalence
tests disable device smoothing with `EngineOptions::smoothTransport`.
Device tests exercise the default directly, including gaps, mixed monitored
outputs and delayed placement. A channel carrying monitored input can still
have an audible playback cut.

## Alternatives considered

Fading a master before splitting its outputs would color live input or
recorded audio. Fading old queued chunks would play audio from the wrong
position. Waiting indefinitely for a full pre-roll could stall playback
when the renderer needs space in the ring.
