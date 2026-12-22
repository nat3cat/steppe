# ADR-0098: Clips follow the song's harmony

The contracts are [harmony](../specs/harmony.md) and [the launcher](../specs/launcher.md#following-the-harmony).

## Decision

- **A clip remembers the key and chords it was written for.** Placed or launched where the song has others,
  it can follow the key, or the chords, or neither.
- **Notes are stored as written and mapped when they play.** Changing the song's harmony changes what
  follows at once, and turning it off returns the original. `take.bake` writes the result into the notes.
- **A note is mapped by where it starts**, and keeps that pitch until it ends.
- **Chord tones keep their function**: a third stays a third. Other notes keep their degree of the scale.
  The nearest octave is used.
- **Following never fails.** What cannot follow, such as drums on channel 10 or a clip without a key, plays
  as written and says why.
- One function decides, for the launcher, the timeline, exports and the piano roll.
- Splitting, trimming or moving a take does not change what its notes sound.
- **Recording over a take that follows** makes a new take beside it. What was played is stored as heard, and
  does not follow.

## Alternatives

- **Mapping the notes when a clip is placed:** a later change of harmony left them wrong, and doing it again
  lost edits made by hand.
- **Snapping to the target's scale or chord:** a note that happens to fit would stay where it is, and its
  function would be lost.
- **Refusing clips that cannot follow:** a refusal means nothing while playing.
