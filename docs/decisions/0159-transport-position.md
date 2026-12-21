# ADR-0159. Keep transport placement independent of the workspace design

**Status** Accepted on 2026-12-20. Amends [ADR-0158](0158-appearance.md).
See [GUI §4.1](../specs/gui.md#41-main-window) and
[GUI §7](../specs/gui.md#7-visual-identity).

[ADR-0160](0160-transport-display.md) revises the control order.

## Context

Musicians reach for the counters and transport keys repeatedly while
working. A change in lighting or a switch to a different design should
leave those controls where the musician expects them. The wordmark
duplicated the Appearance action and displaced menu titles on small
screens.

## Decision

Start the menu row with the first menu. Keep Appearance in View and the
four blades on the desktop icon. Give every workspace the same single row
of bars, time, transport keys, time signature, tempo and playrate. All
four designs share a horizontal master meter.

Choose Top or Bottom under Workspace in Preferences. Top places the
transport just below the menu. Bottom places it above the status line.
Moving the bar repositions the existing controls and work area in place.
Design changes preserve both the placement and the size of this area.

## Consequences

The host records the placement alongside the design in version 2.1 of
the appearance file. Both settings apply across projects and screensets.
Version 2.0 keeps its design and defaults to Top. A one-run design
override stays temporary even if the user moves the transport. The
engine's preferences format is unaffected.
