# ADR-0159. Keep one transport bar in every design, at the top or bottom

**Status** Accepted on 2026-12-20. Extends [ADR-0158](0158-appearance.md).
See [GUI §4.1](../specs/gui.md#41-main-window) and
[GUI §7](../specs/gui.md#7-visual-identity).

## Context

Musicians reach for the counters and transport keys repeatedly while
working. A change in lighting or a switch to a different design should
leave those controls where the musician expects them. Splitting the
position and tempo readouts across the buttons requires looking in two
places to check the musical position against the meter.

## Decision

Give every workspace the same single row. The transport keys come first,
then one central display with bars, elapsed time, time signature and
tempo. Playrate stays on the right. Centre the display where possible and
keep the four fields together even at the minimum window width. All four
designs share a horizontal master meter. The menu row starts with the
first menu and Appearance stays in View.

Choose Top or Bottom under Workspace in Preferences. Top places the
transport just below the menu. Bottom places it above the status line.
Moving the bar repositions the existing controls and work area in place.
Design changes preserve both the placement and the size of this area.

## Consequences

The visual order follows the order in which the controls are created. The
project card can narrow to make room. The host records the placement
alongside the design in version 2.1 of the appearance file. Both settings
apply across projects and screensets. A version 2.0 file, which holds the
design alone, keeps its design and defaults to Top. A one-run design
override stays temporary even if the user moves the transport. The
engine's preferences format is unaffected.
