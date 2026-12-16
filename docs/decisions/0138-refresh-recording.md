# ADR-0138. Keep the recording an answer heard

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0135](0135-revising-scores.md).

## A singer takes another breath

The third phrase in *The Landing* ends on F♯. The singer comes in
late, holds her last word and lands on C♯ instead. Four scores read her
recording. One plays pieces of the last vowel. A reed picks up the
pitch. A bass player hears the new cue, and a volume drawing opens up
the room. They should be able to change together without disturbing
a bass pickup someone moved by hand.

The previous answer also works. The bass comes in under the long
note, and the higher reply gives the phrase a different lift. A singer
trying another take should get to hear it with that accompaniment.

## Decision

Keep the recording range each score actually used. Remember which
audio item supplied it when that is known. On request, compare the
saved range with what a fresh selection of the item would read today.
A different trim can move the downbeat even when the WAV is unchanged.
A different item name or fader setting cannot.

The comparison uses project data alone. A matching interval says
nothing about a file's availability on disk. Compiling still checks
the recording. A score made before Steppe remembered the source has
no origin until the musician chooses one. Several items can play the
same recording. Guessing would make a later take change on the wrong
item look like an edit to the lead.

Reuse the explicit list, check, write and undo of a group revision.
Guard each chosen recording interval as well as each answer and its
editable MIDI. Do not update a lead and refresh its readers in the same
step. A review of the new lead, even just listening to it once, is a
useful place to stop.

## Consequences

A score can still borrow an earlier take's original recording after
its source item goes away. Branch replay can renumber the item hint
without changing the audio or its range hash. A changed input does
not tell a score what musical response to make. The author has to
listen for something. In this example it is a stretch of quiet and
the pitch of the last syllable before it.
