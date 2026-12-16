# ADR-0126. Give a score a copy of a played MIDI part

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md) and
[ADR-0125](0125-keeping-a-performance.md).

## Musical question

A player lifts the damper pedal halfway through a rest. Can a second
instrument come in just there, answering with notes the player actually
played? Can the writer compare two answers, take one to another song
and play it back after the original performance has gone?

## Decision

A score can read one explicitly chosen MIDI item alongside one recording.
The part is a copy of the visible performance in quarter beats. Unroll
the loops, resolve pitches against harmony and keep the controller
changes. The program can then count the space after the player lets go,
including a note held by the pedal. The same list of notes works with
the phrase functions.

Keep the captured part on the written take or drawing. Keep a reference
to its origin to show that something has changed. Reading the origin
again takes an explicit choice. A later edit to the piano roll never
changes a saved answer. The player can record a different ending, try a
new answer and switch between takes. Updating an answer in MIDI can
also preserve the player's edits to that answer.

A library file shares the program, controls and an indication that it
uses a part. It leaves the performance in the song. Programs can supply
their own demonstration notes.

## Why a copy

A recording already has a stable content hash and can supply samples
by reference. A MIDI source is editable in place. A reference alone
would mean an ordinary piano-roll edit could break regeneration, and a
link that always follows would make one person's edit change another
track. Pasting notation would lose the pedal and the relationship to
the source. Keeping the two inputs separate lets an instrument made
from a recording play a different person's performance.

## Cost and scope

Each saved answer can add up to 4096 notes and 4096 controller events to
a recipe and its history. This is the sound of one item in isolation.
The player may have left the pedal down in a previous item. The copy
has no knowledge of that earlier gesture. Combine the performance first
when the part depends on it.

See [Working from a MIDI part](../specs/music-code.md#working-from-a-midi-part)
for timing, limits and refresh rules.
