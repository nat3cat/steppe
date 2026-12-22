# ADR-0095: The song knows its sections, key and chords

The contracts are [harmony](../specs/harmony.md) and [session model](../specs/session-model.md#the-songs-context).

## Decision

- **A context track holds key changes and chords.** Everything that names or moves pitches reads it: note
  names, the piano roll, commands, descriptions, racks and clips.
- **Sections are regions.** People already make regions for them.
- **Each point is an object**, so two branches that change different bars merge.
- **It can be read and written as a lead sheet**, one line for each bar. Writing changes only the points
  that differ.
- **Names follow the harmony.** A chord tone is named by its degree, so the third of E is G# in any key. Other
  notes follow the key. With neither, one default table is used. Names never change what is stored.
- A chord or key this version does not know is kept and shown as written.
- The harmony library is MIT and knows nothing of the session, so that modules can use it.

## Alternatives

- **One list for the whole track:** any two edits would conflict.
- **A key for each track:** not needed so far, and there is room for it.
- **A key in the notation's header:** unclear whether it would mean the clip or the song.
