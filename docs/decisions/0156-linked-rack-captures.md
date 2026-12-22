# ADR-0156. A rack capture remembers its rack, and renders again only on request

A take printed from a rack forgot where it came from. When the patch or tempo changed nothing said that the notes were
old, and printing again meant remembering the ports, range and grid, and putting the new item in the old one's place.

## Decision

- **A capture can keep a link** on its take: what to render, and fingerprints of what it read.
- **The link never acts.** It says `current`, `stale` or `edited`; a refresh is a command, guarded by what the caller
  saw, in one undo step.
- **Edits by hand win.** An edited take is refreshed only when the caller says to discard the edits.
- **Fingerprints hash objects**, in four groups, so that the listing can say what changed, and saving or reopening
  changes nothing.
- **What lies upstream of the rack's routes is not in them.** Following it would mark every link stale after any mix
  edit.

How it works is in [scores and racks](../specs/music-racks.md#linked-captures).

## Alternatives

- **Render on every change.** A capture is an offline render of up to ten minutes, and would overwrite the notes that
  somebody corrected.
- **Compare versions or times.** Every edit of the project would make every link stale.
