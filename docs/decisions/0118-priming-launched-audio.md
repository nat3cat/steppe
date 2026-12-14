# ADR-0118: Prepare stretched launches before a change of trajectory

**Accepted 2026-12-14.** Amends [ADR-0097](0097-clip-launcher.md),
revisiting the 2026-11-24 removal of the phase-2 launcher mirror.

**Amendment, 2026-12-14:** [ADR-0119](0119-streaming-stretch.md) adds a 10 ms
work spread to `StretchReader::lookahead()`, raising 48 kHz priming from 45 to
53 quanta (3456-frame `launchWarm`); spare preparation and miss handling are
unchanged.

## Context

A playrate envelope edit during stretched playback can cost 45 converter
quanta per launched track in one block at 48 kHz. For a monitored track
that work falls in the device callback even with render-ahead enabled.
The earlier launcher mirror also predicted warm-ups from live slots. Its
time budget left it dormant in the default render-ahead mode.

## Decision

Use the acknowledged launch history on the main thread to predict one
playing clip per track. Prime a fresh converter for the new trajectory,
including that cost when measuring how far ahead to prepare. Repeat the
prediction if preparation misses its deadline and the switch moves.

The executor checks its actual reader, timeline and transport loop at
adoption ([engine spec §1.4.2](../specs/engine.md)). A match lets it swap
converters without allocating or freeing memory. A miss leaves the normal
first-use path intact. Both paths use the same seek and prime sequence.
A prediction never changes a committed launch target.

## Consequences

Edits can take longer to prepare and need temporary storage for a spare
converter per predicted track. On a match the switch block does no priming
for that clip. A relaunch or a change of loop can still require a cold
start. The trajectory and take-chain tests check per-callback prime counts,
late retries, stale predictions and the audio across the switch.
