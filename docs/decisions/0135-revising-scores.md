# ADR-0135. One change across a song

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md), [ADR-0125](0125-keeping-a-performance.md)
and [ADR-0126](0126-a-played-part.md).

## The musical problem

The piano in [Glasshouse](../demos/glasshouse/README.md) plays nine
sections. Each section ends with enough time for the last chord to
ring. Brightening the instrument should leave a bridge that a player
deliberately darkened alone. The kick has the opposite problem.
Moving one footstep should move the drum and both dips in the mix
together. A series of separate writes can leave a song half changed.

## Decision

Let a musician choose exactly which performances to change and hear
the result in one undo step. `music.list` finds related scores without
running code. `music.revise` takes explicit destinations and hashes.
Its default is a check that reports every section needing attention.
An exact source patch lets a musician change an instrument's defaults.
An explicit control change sets the value on every chosen section.
An explicit refresh lets several scores read the same new performance.

Keep the original recipes independent. A matching source prefix is a
search aid. It gives no permission to edit another score. A live link
would let one edit change every use, including a performance someone
had already finished. For one sound that should always change across
a track, there is already a [playable instrument](0130-revise-a-playing-voice.md).

Use the same preparation, validation and commit commands as individual
edits. Check the whole group before rendering. Bound the staged audio
and compile one score at a time so long recordings and synthesis graphs
can be released between sections. Run the expensive work in a job.
Resolve destinations and publish on the model thread. Recheck guards
before publication, record one transaction and remove any newly
created files on failure. The recorded edits suffice for branch replay
and history. No new project objects or script dependencies are needed.

## Consequences

A hand-edited drawing or a MIDI conflict can hold back the whole
group. The musician can resolve the conflict, remove the score from
the selection or edit it separately. At most 32 scores and 32 million
stereo frames fit in one change. A check can show the intended settings
and their cost. To audition a whole alternate arrangement, write on a
branch or use Undo. See [the command contract](../specs/music-code.md#revising-several-scores-together).
