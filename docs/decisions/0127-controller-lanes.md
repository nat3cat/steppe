# ADR-0127. Give the player a whole controller lane

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0125](0125-keeping-a-performance.md) and
[ADR-0126](0126-a-played-part.md).

## The musical problem

The score raises the damper at beat 3. The pianist holds it until 3.1.
A new version of the score lifts at 3 and presses again at 3.05.
Combining those messages one by one would lift the pedal twice and
cut off the next chord. The pianist made one musical decision.

## Decision

Music code can write pedals and controller messages alongside notes.
Use the same 960 PPQ sequence that the piano roll edits and that a
second score can read as a part. A pedal span is shorthand for a
press and lift. The original MIDI values remain available, including
partial lifts and repeated changes. A reference voice lets the writer
hear the pedal. The channel instrument decides how it plays the rest.

On `edits:"keep"` compare the player's entire lane against the one
the previous score wrote. If it changed, keep the whole played lane,
even if the player cleared it. Otherwise use the whole new lane.
Keep linked messages such as the two halves of a high-resolution
controller together. The player can return individual lanes to the
program and leave other edits in place.

A writer needs to know when the program changes a lane that is
still in the player's hands. Report both the owner and which version
changed. The editor lets the writer hear either choice before writing
a take. As in ADR-0125, establish a new reference from the program's
pure output and preserve the earlier performance on its own take.

## Consequences

The comparison works for an edit, an overdub and a complete rewrite
from notation. Removing a controller lane in a rewrite counts as a
deliberate deletion. An old pedal can smear the harmony after a new
bass line arrives. Listen through the change of chord and decide which
pedal to keep. If both versions agree again, future changes follow
the code.

The project already stores all three sequences. Replay reads the
published result, including its lane choices. There is no new source
of mutable state and no change to real-time playback. See
[the controller rules](../specs/music-code.md#midi-expression).
