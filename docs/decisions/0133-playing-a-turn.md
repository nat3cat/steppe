# ADR-0133. Let each strike turn a knob

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md), [ADR-0130](0130-revise-a-playing-voice.md)
and [ADR-0132](0132-harmonic-bands.md).

## The musical problem

The [Glasshouse hook](../demos/glasshouse/mouth.lua) has fourteen
syllables. Each starts on a particular vowel, slides into pitch by a
different amount and takes a different time to open. We'd like to
change the size of the singer's mouth once for the whole passage. We'd
also like to take a little bend out of just one note. Two singers on
the same pitch may sing different vowels at the same instant.

## Decision

Let a score add a signed amount to a knob for the lifetime of a single
strike. Keep it in the knob's units, including when the sum reaches a
limit. If the player turns the main knob back, the difference between
notes can reappear. Give the musician the three numbers together when
inspecting the strike. The instrument itself keeps the player's
settings. A key on the keyboard knows nothing about these fourteen
notes or how long the next key will be held.

A piano-roll note owns its turns. Compare the knob's parameter key,
display name and range by value. A note copied between projects can
carry all the information needed to decide whether it can play through
another instrument. Preserve an unmatched turn for a later reconnection.
Share the definitions in the file and leave the old form of an
ordinary note alone. Put the changes on the row itself so older readers
that don't understand it refuse to open a performance they would damage
on save. See [the session model](../specs/session-model.md#51-shape).

Only deliver the changes to a matching generated instrument. Resolve
parameter IDs and convert the amounts to host units off the audio
thread. Once a note gets its running ID, send the changes to that
specific voice, immediately after its note-on and at the same sample.
Starting a voice clears its previous modulation. A stolen voice or a
new loop pass must never inherit another note's vowel. Treat the group
as one strike when the buffer fills. Global automation and ordinary
modulation stay available to the player.

## Alternatives and limits

An absolute override disables the player's knob for part of a phrase.
An automation lane or a controller also moves held neighbours. Using
MIDI channels to encode combinations would take channels away from the
player, rule out most combinations and make channel changes alter the
timbre. Key maps are good for drums and cannot distinguish unisons.

A turn is constant through the note and its release. Use it to set the
depth, speed or direction of a gesture built into the instrument. It
doesn't add a curve editor, a real-time controller protocol or an
extension to Standard MIDI Files. A MIDI-only route carries ordinary
notes. Capturing a part also reads plain notes and reports how many
strikes carried turns. The audible comparison is a rendered pass of the performance
through the matching instrument.
