# ADR-0133. A note can turn an instrument's knobs

Fourteen syllables, each with its own vowel and slide. Turning the size of the mouth once should change them all, and
two singers on one pitch may sing different vowels at the same moment.

## Decision

- **A strike adds a signed amount to a knob**, for as long as it sounds. The instrument's settings stay the player's,
  and the difference between notes comes back when a knob leaves its stop.
- **A piano-roll note owns its turns**, with each knob's key, name and range written in the note. It can move
  between projects, and is played only by an instrument whose knob matches all three.
- **A turn reaches exactly its voice**, right after its note-on and at the same frame. A stolen voice or a loop never
  inherits one.
- **An instrument may name sets of turns: words.** `E5:e(oh)` is written on the note, and the instrument says what *oh*
  is. The score keeps the word; a piano-roll note keeps the amounts, so a changed instrument does not change a
  performance.
- **Applying a word clears the other knobs of that vocabulary**, unless told to keep them. The amounts on a note
  cannot say whether the player wanted a refinement or a fresh start.
- **How a voice answers finger pressure belongs to the voice** (the `pressure` signal), and what the finger did to
  the performance, as MIDI.
- **A piano-roll selection is heard on its track**, through a private render from the start of the item, with the
  other layers, effects and automation. A word can be tried in it before it is applied.

## Alternatives

- **Set the knob instead of adding.** The player's knob is dead for that phrase.
- **An automation lane or controller.** It also moves the notes that are still held.
- **A MIDI channel for each sound.** Channels run out and are not the player's any more.
- **A curve inside a note.** A turn sets the depth, speed or direction of a gesture that the instrument makes.
- **A list of gestures beside the tune.** Inserting one note shifted seven of thirteen; words on the notes stay where
  they are.
- **Built-in words.** They would tie the language to one kind of sound.
- **A test instance of one instrument for auditions.** It knows nothing of the knobs' automation at that point, or of
  the second instrument on the track.
