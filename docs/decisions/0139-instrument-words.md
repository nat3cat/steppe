# ADR-0139. Let a player give names to the sounds of a note

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0133](0133-playing-a-turn.md) and [ADR-0128](0128-portable-instruments.md).

[ADR-0141](0141-words-in-the-roll.md) describes applying those words
to an existing piano-roll performance.

## A change in the middle of the tune

A piece of glass rings, then starts making vowel sounds. Lua can already
describe each sound with a few knob turns. In the first four bars of
*Pane* the tune sat on four lines, followed by thirteen entries
giving those sounds in order. One chord used three entries. Putting
a short C♯ in place of the rest in bar 2 changed seven of the thirteen
existing attacks when I left the second list alone. With words written
on the notes, all thirteen kept their original turns.

## Decision

Let an instrument define up to 32 words. Each is a named group of turns
in the player's units. Write the word on the attack in a music phrase,
as in `E5:e(oh)`, or supply `word="oh"` with a strike. A whole chord
takes one word. The player decides what *oh* means. Another voice can
sing the same phrase with an entirely different definition.

Keep the join between notation and the sound explicit. Notation checks
the spelling and remembers the word and its position. It can still
expand a bar copy or join a tie before an instrument has been chosen.
Lua may change the word or the note. Resolve it when `play` assigns
that note to a voice. A wrong name identifies the writing position
and the available choices. Ordinary MIDI notation has no player to
interpret the word and refuses it.

A word can be tried on any of the voice's keys. Its additions and any
other explicit turns have to name different knobs. The combined limit
is eight. The renderer, live DSP and note playback already understand
the resulting turns. Only the score keeps the author's spelling. A
piano-roll performance keeps the amounts, so redefining *oh* leaves
that performance alone.

## Taking it home

Include the dictionary in the extracted Lua. Exclude the tune. A studio
has one editable definition for an installed player, so include a digest
of that dictionary in the generated script when it exists. Sort words
and knob names and write amounts independently of the current base.
This keeps two vocabularies for the same sound from overwriting one
another. A player's existing ID stays unchanged when it has no words.

## Alternatives

A parallel table remains useful when several pitches take a repeating
sequence of gestures. A built-in dictionary would tie the language to
a particular set of sounds. A second general-purpose score parser
would have to learn how the current bars, meters, copying, spelling
and error locations work. The suffix leaves all of those jobs in one
place.

## Evidence

At 84 BPM the four bars rendered byte for byte like the original Lua
loop, including the chord. The independent tests also change a knob
under a whole phrase, try a second attack on the same key, carry words
through extraction and exercise the live copy. Those are checks of
sound and identity. The question for the next musician is whether
inserting a note now leaves the phrasing they meant.
