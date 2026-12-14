# ADR-0117: Playrate scalar edit agreement, converter lookahead and unity continuity

**Accepted 2026-12-14.** Amends [ADR-0045](0045-master-playrate.md) and
[ADR-0046](0046-live-scalar-playrate.md). See the
[engine contract](../specs/engine.md) §1.6 and Master playrate DSP building
blocks.

**Amendment, 2026-12-14:** [ADR-0119](0119-streaming-stretch.md) adds a 10 ms
quantum-rounded work spread to `StretchReader::lookahead()` (3392 frames and
3456-frame `launchWarm` at 48 kHz), which `rateHorizon` and `rateReserve`
absorb automatically without changing device latency.

## Context

Publishing live scalar playrate edits through a single release/acquire sequence
counter could still land behind an executor if the main thread stalled between
reading the frontier and committing, causing late edits or executor divergence
and forcing recovery seeks. Retrying a missed prepared-plan adoption could also
retain stale queued edits from the failed attempt. Meanwhile, a fixed 150 ms
lookahead heuristic over-reserved for tape or MIDI-only plans while risking
under-reserving longer stretch or launched-clip warm-up lookaheads, and
recompiling a preserve-pitch plan at 1.0 mid-glide switched to tape too early
or deferred subsequent edits.

## Decision

Both playrate timelines reserve the range they are about to read before
checking for committed edits. The producer queues an edit for both readers
before committing it. A single compare-and-swap settles its device frame
on the 64-frame grid, past the reservations of any timeline that could have
missed it. A reader resolving a visible edit can use its own current window.
The sequentially consistent order makes the two cases exhaustive. Either
the reservation precedes the commit, or the reader sees the commit.

Use that frame for playback, history and invalidating launch predictions.
Unpublished plans discard stale queued edits before retrying preparation.
The two queues and shared frame table have matching bounds, so a slot is
reused only after both readers release it.

Reserve the lookahead of the actual converters plus source margins and
two quanta. Include launch preparation and any outgoing reader for as long
as it can still play. A preserved-pitch glide through unity stays on stretch
through unrelated edits. A compile may return to tape when the consumed
clock proves the glide has settled and no scalar move remains pending.

## Consequences

A publishing stall can postpone a knob move without forcing a recovery
seek. Tape and MIDI-only plans avoid the old fixed stretch lookahead. The
renderer horizon and the smoothing ramp still contribute to response time.
The engine contract specifies the reservation, adoption and retry tests.

## Alternatives considered

A control-thread lock would let publication block playback. A fixed
lookahead spends latency on readers that need none. Waiting for a glide
to finish before accepting the next plan also delays later knob moves.
