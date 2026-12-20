# ADR-0158. Switch the whole workspace between four designs

**Status** Accepted on 2026-12-20. Extends [ADR-0005](0005-gui-and-windowing.md)
and updates the artwork in [ADR-0059](0059-renamed-to-steppe.md). See
[GUI §7](../specs/gui.md#7-visual-identity).
[ADR-0159](0159-transport-position.md) supersedes the in-app mark,
transport placement and saved settings below.

## Context

A light or dark surface and a separate accent left little room to vary the
construction of the controls. A luminous note on a dark clip, ink on paper
and a two-tone tape label need different foregrounds even when the project
assigns them the same track colour. Meter scales, transport position, tab
shape, typography and the legibility of a selected take also depend on the
design.

## Decision

Ship Slate, Linen, Ion and Ochre as complete built-in designs. Slate is the
default. Each uses the same actions, session data, retained nodes, hit
targets and signal sources. The design can change layout, type, materials,
marks, the construction of a clip and the way a level is drawn. The four
rising blades on the desktop icon and the Appearance button share a
silhouette at every size.

Keep the differences in a small set of drawing and layout functions in
the host. The arrangement, launcher and preview use one clip style
calculation, including foreground selection for arbitrary sRGB colours.
Dense layers still use the instanced GL renderer. Switching design
rearranges and repaints every host root, preserving the project, focus on
visible controls, open editors and the current edit. A control hidden by
layout releases its pointer and keyboard state after layout completes.

Record one design name in the user's appearance file. A prior accent,
mode or external palette has no unique mapping to this model. Leave those
files alone on startup, start in Slate and write the new setting only on
explicit selection. Migrate saved menu references to the Appearance action.
Keep appearance out of projects, screensets and the engine command set.

## Consequences

Appearance can show how the same material looks in each design before
selection. A one-run command line override makes screenshots reproducible.
Tests include a live switch of one session through all four designs,
responsive control placement, arbitrary track colours and offscreen
images. External theme files and individual accent picks are retired.
Plug-in editors and module drawing programs retain their own sources and
contracts. Generic parameter controls, rack hardware and surrounding host
windows follow the selected design.
