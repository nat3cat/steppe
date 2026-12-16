# ADR-0141. Play a word on piano-roll notes

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0139](0139-instrument-words.md) and [ADR-0133](0133-playing-a-turn.md).

## The second player

In *The Kept Seat*, a pair of steel wheels learns to sing. The composer
wrote five words for the tune and copied it to the piano roll. Another
player rewrote the last four bars there. On the long F the player
closed the vowel and softened the wheel strike. The composer’s *ah*
sets Sing and Vowel. What should happen to that quieter wheel?

A player starting with *da* may want the original *ah* in full. Someone
refining that F may want to open the vowel and keep the quieter wheel.
The note contains the amounts. They tell us how to play the note. They
cannot tell us which of those two edits the player intends.

## Decision

The instrument owns a vocabulary. Its scope is the union of the knobs
used by its words. Applying *ah* sets Sing and Vowel and returns the
other knobs in that scope to their bases. An option keeps those other
turns instead. Knobs outside the vocabulary are independent in both
cases. The player's saved settings never move. An empty word, such as
*ping* on Pane, clears the vocabulary's turns by default.

Read a vocabulary on request from the installed independent voice. Check
its identity against both the generated script and the player's plug-in
ID. The script identity includes the word definitions. A sampler can
read its words without opening a recording. Its program must produce
exactly the same script with a single silent frame standing in for the
sample. Opening a roll performs no such compilation.

Choose which player's definitions to use on a layered track. A note
still has one set of turns. Each matching instrument hears them. A
different name or range on an occupied key is a conflict. Refuse the
whole operation if the final performance would combine two strikes.
The roll's individual turn edits still allow a deliberate merge.

Resolve the name once. Record the concrete offsets and resets in
`midi.edit` so that replay works without the instrument. A change to
the instrument tomorrow leaves the performance intact. The score
keeps the written words. No one has to decide whether a plain note in
the roll was written *ping* or whether the player cleared its turns.

## Checks

On all 83 attacks of *The Kept Seat* I chose the next word in the
vocabulary. Applying those changes to the roll in one edit and changing
the written attacks before copying them gave identical MIDI notes and
byte-identical WAV files on the same channel. One undo restored the
original audio. Two different Console 9 channels have their own dither
streams. With linear summing the files matched across channels too.

## Implementation, 2026-12-16

Keep an unavailable player in its place in the layer list. Choosing
another layer's meaning requires an explicit choice. Read the words
by regenerating and comparing the exact script without playing test
notes. A sampler may need a nonzero sample. Probing every mapped key
also delays edits. Installation still tests the actual sound.

[ADR-0142](0142-hear-the-selection.md) describes hearing a proposed
word on the track before applying it.

When an earlier plug-in is missing, it can be impossible to tell
whether the original notes even reached a later instrument. Stop
listing players there and explain the gap. A word can still come
from a layer whose position on the note path is known.
