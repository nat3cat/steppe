# ADR-0160. Show the same buss hierarchy in the track panel and mixer

**Status** Accepted on 2026-12-20. See [GUI §4.2](../specs/gui.md#42-track-control-panel-tcp).

## Context

The model already stores ordered children and a main output to a buss or
master. The track panel sorted siblings by type and the mixer sorted the
entire project by type. A nested channel could appear far from its buss
and users could neither create nor undo that arrangement with the mouse.

## Decision

Walk the project's stored order in both views, with the mixer's masters
pinned last. Dragging among siblings only changes order. Explicit menu
actions move tracks into or out of a buss and can create one around a
selection. Fold the same subtree in both views using the existing project
field. Keep ordinary sends and linked control groups independent.

## Consequences

Older projects can display a different order without any edit to the file
or signal flow. Grouping changes where enabled main outputs go. A move
that would double a main-pair send fails as a unit. Ungrouping keeps the
buss and its processing available. Folding changes visibility and leaves
audio, export choices and FX access intact.
