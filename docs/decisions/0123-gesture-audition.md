# ADR-0123. Draw automation and hear a draft in the mix

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md).

## A rehearsal before an edit

A musician can ask a sustained chord to give the singer room before each
word. A score can measure the recording a little ahead of the beat, so it
can anticipate a consonant. The musician needs to hear the two parts together
and move individual points by hand afterward. Committing every experiment
to the project would leave a trail of items, WAVs and undo steps.

## Decision

The caller chooses one existing mixer envelope. The score can read its
underlying values, the project clock, harmony and one bound recording. It can
return points for that lane only. A gesture is an ordinary automation item
with a copy of its program. Playback, history, recovery and branch replay
use the saved points. No code runs on their behalf.

The original envelope stays in place. A changing curve needs explicit
permission to cover it. Block an overlap, a writing lane or regeneration
over hand edits or a pool. A take has a list of alternatives and an
automation item has one set of points. The different replacement rules
follow from that distinction. A musician can always move a drawing aside,
draw a second one and compare the two.

Preview uses the same compiled result as publication. Apply it to a private
edit transaction, prepare its sources in a local cache and render the
affected time span through the offline mix graph. A generated WAV can be
supplied by content hash in memory. A generated MIDI part goes through the
chosen track's instrument. The transaction never enters the version store
or the live engine. An audition can play directly on the device, including
in a loop. The optional file is the requested listening copy.

## Consequences

- Mix previews cost an offline render. Job cancellation can stop between
  sources and render blocks. An individual decode or stretch may finish first.
- The result follows the render snapshot, including mute, solo and the
  saved state of available plug-ins. A dry listen remains useful when a
  channel is silent or an instrument has yet to be chosen.
- The underlying curve supplies a reference, independent of neighboring
  items. Effective playback uses the same item expansion and boundary
  interpolation as a drawing made by hand.
- Project edits can change the context between previews. A device preview
  checks that the snapshot is still current before it starts. Exported
  audio describes the snapshot taken at the request.
- The first targets use continuous mixer units. Switches, playrate and
  arbitrary plug-in parameter domains need their own interpolation and
  admission rules. They are outside this decision.
