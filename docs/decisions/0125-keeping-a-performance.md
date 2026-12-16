# ADR-0125. Keep a player's edits when the score changes

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md). [ADR-0127](0127-controller-lanes.md)
extends the controller rule to scores that also write controllers.

## The question

A pianist moves an eighth note a little late, plays a run into the next
bar and leaves out a downbeat. Now the writer changes the bass line.
Can they try the new bass with the pianist's timing and touch intact?

## Decision

Keep the three performances needed to answer that question. The first
time someone edits a generated MIDI source, retain its original sequence
alongside what plays. On a request to keep the edits, compare that pair
with a fresh reading of the program. Do this after generating the notes,
before showing, auditioning or publishing them. Write a separate take.
When it still differs from the new score, keep the new score's untouched
sequence as its reference.

A player owns an entire note, including the two velocities, channel,
timing and length. Moving it removes a generated note and adds a played
one. The played note stays at its own time. Match the removed note by
key, channel and onset, allowing a small shift only where there is a
clear correspondence. Protect unaltered neighbours first. Refuse a
rewrite if it would guess between nearby attacks or introduce a collision
with a held note. Give the location in the revised program. The writer
can revise that passage or make a clean take and compare the two.

Use the existing source coordinates. A trim or loop of the item still
refers to the whole performance. Preserve its period, controllers and
system-exclusive events. Hash what plays separately from the program's
output. Recheck the previous performance before publishing and when
replaying into another branch. Replay installs the recorded result.

## Why this representation

The earlier program may have read different harmony, tempo or material.
Running it again would give an unreliable account of the past. Source
lines also move, and a loop can make hundreds of notes on a single line.
A comparison of sequences works for piano-roll changes, text notation
and a recorded overdub. It needs no new identity field on every MIDI
note or participation from each editing tool in a separate history.

## Costs and limits

An edited generated source can cost an extra sequence in memory and on
disk. Ordinary sources and untouched generated notes have no such cost.
Steppe cannot infer an inserted intro, or decide whether a new repeated
note at the same position has the old musical role. A deletion is
satisfied once the program drops that note. If a later revision brings
it back it plays again. The earlier take still holds the earlier choice.

Programs from the personal library travel without the performance.
Detaching lets the musician continue with the played MIDI alone. Copies
and pools may still rely on the same comparison sequence.

See [Keeping piano-roll edits](../specs/music-code.md#keeping-piano-roll-edits)
for the matching rules and the command contract.
