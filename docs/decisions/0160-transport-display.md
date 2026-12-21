# ADR-0160. Group the transport readouts in one central display

**Status** Accepted on 2026-12-20. Amends [ADR-0159](0159-transport-position.md).
See [GUI §4.1](../specs/gui.md#41-main-window).

## Context

Splitting the position and tempo readouts across the buttons requires
looking in two places to check the musical position against the meter.

## Decision

In all four designs, place the transport keys first, then one central
display with bars, elapsed time, time signature and tempo. Keep playrate
on the right. Centre the display where possible and keep the four fields
together even at the minimum window width.

## Consequences

The visual order now follows the order in which the controls are created.
The project card can narrow to make room. Top and Bottom use the same
layout and the saved appearance format stays unchanged.
