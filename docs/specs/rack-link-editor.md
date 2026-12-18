# Linked captures in the rack window

**Status** Implemented in `daw/gui/app/rack_window.cpp` for MIDI links.
Contract for the commands: [rack](rack.md) §7.4, ADR-0156. This page is the
window's part; [gui](gui.md) §4.12 describes the rest of the capture menu.

## What it is for

A capture from the rack window keeps a link to its rack (`rack.capture
{link: true}`), so the musician can later see whether the printed notes still
match the rack and render them again on request. The window never refreshes
on its own, never renders to find out, and never discards notes edited by
hand.

## Capturing

Capture notes to track… (a module with pitch and gate outputs) runs
`rack.capture` as before (gui.md §4.12), now with `link: true`. The status
bar, Stop and the messages are unchanged.

## Linked captures…

The capture's channel menu (`rack.capture.track`) ends with a separator and
**Linked captures…**, disabled while a capture or refresh job runs. Choosing
it reads `rack.capture.links {rack}` for the module's rack, once, at that
moment (nothing is polled or rendered), and opens `rack.capture.links`: one
row per linked take, in the listing's order (items in arrangement order,
then clip takes).

A row's label says where the take is: `<channel>, bar <N>` (the item's
position), `Launcher clip`, or `Take <id>`; ` (inactive take)` when the item
plays another take; `: <take name>`; and ` [<kind>]` for a link that is not
MIDI. Its right-hand detail and whether it can be picked:

| `status` | Detail | Picked |
| --- | --- | --- |
| `current` | `current` | refreshes (re-renders the same state; audio upstream of a route is not fingerprinted, so this is still useful) |
| `stale` | `<changed…> changed`, e.g. `rack, timing changed` | refreshes |
| `edited` | `edited by hand` | not offered |
| `missing` | `missing: <what is gone>` | not offered |
| `unsupported` | `not supported` | not offered |

With no links the menu holds one disabled row, "No linked captures of this
rack". When any row is edited, a disabled "Edited takes keep their notes"
ends the menu. To overwrite hand edits the musician uses the command
(`discard_edits: true`) or captures again; to drop the link,
`rack.capture.detach`. Neither is offered here.

## Refreshing

Picking a row runs `rack.capture.refresh {take, expect_hash: <the row's
state_hash>, async: true}`. `discard_edits` is never sent.

- The state hash covers the link, its four fingerprints, the notes' hash and
  the take, so a take edited, a rack changed, or a tempo moved after the menu
  opened refuses the refresh (`rack.capture_stale`) before anything renders.
  The status bar reads "The capture changed since it was listed; open Linked
  captures again". `rack.capture_edited` reads "The notes were edited by
  hand; the refresh kept them". Other errors are shown as the engine gives
  them.
- Accepted, it is a job like a capture: the status bar reads "Refreshing
  notes… 40 %" with **Stop** (`job.cancel`, nothing is replaced: "Refresh
  stopped"), and capturing or refreshing again waits for it. It is polled
  with the window closed too.
- Done, the status bar reads "Refreshed: N notes on <channel>" (without the
  channel for a clip take). The take keeps its id, item, position and
  settings, gains a new source and reads `current`; one undo step.
- If the state changed while it rendered, the engine's commit refuses it:
  "The rack or what it plays changed while refreshing; refresh again", or
  "The notes were edited while refreshing; they were kept".

## Audio and CV links

The menu does not filter by `kind`. A link of another kind (ADR-0156 "Reuse
for audio port capture") is listed with its kind in brackets. While this
build cannot render it, the engine lists it `unsupported` and the row is not
offered; once the engine renders it, it reads `current` or `stale` and
refreshes through the same request, since `rack.capture.refresh` dispatches
on `kind`. The window's done message counts `notes` and falls back to
"Refreshed: 0 notes" if a future audio result carries no count; a follow-up
should word that result for audio when its backend lands.

## Tests

`daw/gui/tests/test_racks.cpp`, "rack window: linked captures are listed and
refreshed from the capture menu": empty listing; a window capture is linked
and current; a rack change reads `rack changed` and renders nothing until
picked; the pick refreshes as a job in one undo step and reads current; a
change between listing and pick is refused by `expect_hash` and replaces
nothing; a hand edit is listed, not offered, and kept; a removed module reads
missing and is not offered.
