# ADR-0125. Keep a player's edits when the score changes

A pianist moves a note, leaves out another and holds the pedal longer. Then the writer changes the bass. Both should
survive.

## Decision

- **Keep what the program wrote beside what the player made of it**, from the first edit on. A new version is compared
  with both. It becomes a take of its own; the older one keeps every edit.
- **A player owns whole notes and whole lanes.** A changed note is theirs with its timing, touch and length. A
  controller lane they touched is theirs entirely, erased or not, until they give it back.
- **Refuse rather than guess.** Where a removed note could be one of two, or a new one runs into a played one, the
  write stops and names the place.

The matching rules are in the [spec](../specs/music-code.md#keeping-a-players-edits).

## Alternatives

- **Run the old program again** to learn what it wrote. It may have read another tempo, harmony or recording.
- **An identity for every note**, kept by every editing tool. Comparing sequences needs nothing from the piano roll,
  the text notation or a recorded overdub.
- **Merge controllers message by message.** Two versions of one pedal gesture would lift twice and cut the next
  chord.
- **A link to the played part** that a second score answers. An ordinary edit of the first would change the second, so
  a score takes a copy, with the pedal and loops played out.

## Cost

An edited take stores a second sequence. A new introduction cannot be recognised: the notes after it have all
moved, and the player's edits have to be moved by hand.
