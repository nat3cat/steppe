# ADR-0158: Four complete designs, one layout to learn

The contract is in [gui](../specs/gui.md#designs-and-colour).

## Decision

- **Slate, Linen, Ion and Ochre are whole designs.** They differ in type, material, and how clips, meters
  and tabs are drawn, not only in colour. Themes from files and single accent colours are gone.
- **Controls stay where they are in every design.** There is one transport bar, with position, time, metre
  and tempo together in the middle, at the top or the bottom as the user chooses.
- The design and the bar's place belong to the user, not to projects, and agents cannot change them.
- **The track panel and the mixer show the same order and folders:** the project's. Dragging changes order
  only. Moving a track into a buss is a menu action, because it changes what is heard.
- Plug-in editors keep their own look.

## Why

Users reach for the transport without looking. And a clip that glows on a dark ground needs other colours
than ink on paper, even for the same track.

## Alternatives

- **A palette for one design:** could not change how a clip or a meter is built.
- **Sorting the panels by kind of track:** put a channel far from the buss it feeds.
