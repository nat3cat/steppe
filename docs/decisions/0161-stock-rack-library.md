# ADR-0161. Build the stock rack library around patchable signals

**Accepted 2026-12-21.** Amends [ADR-0062](0062-modular-racks.md).

## Context

A composer needs to change orchestration without rebuilding a melody.
Someone designing a pedal needs to choose the gain, load and coupling
between stages. Both need to see and rewire intermediate signals.

## Decision

Ship one library of individually editable modules. Expose musical
decisions as cables, including scale, note attacks, voice assignment and
section changes. Expose useful intermediate audio and control signals
such as voltage drop, gain, rail level and feedback. Each circuit element
models a particular connection with explicit inputs, outputs and units.
Cables carry signals in one direction. There is no implicit circuit solver
or mutual loading between modules.

Keep stock oversampling off on creation and in every factory setting.
Where needed, expose a switch on a nonlinear stage. A paired Send and
Return can use the polyphonic bus for memoryless shaping at four times
the rate. See [rack §9](../specs/rack.md#9-stock-modules-modulesstock)
for the channel contract.

## Consequences

- The browser groups modules by musical purpose. Factory patches show
  how to combine them and include a playing tip. Their signal paths and
  output levels are tested in the engine.
- Each script must run both from the stock build and as an editable copy.
  The tests compare signals, controls and drawing in both forms.
- The [recipes](../guides/rack-recipes.md) double as engine fixtures.
  They exercise note capture, orchestration and edits as well as audio.
