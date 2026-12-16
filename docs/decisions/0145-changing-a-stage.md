# ADR-0145. Change one oscillator or filter from inside a note

Accepted for development on 2026-12-16. Extends
[ADR-0124](0124-inside-a-note.md).

## A bow turns into a reed

Hold B3 on *The Skater*. Try a bandpass in place of the lowpass. The
same string, bow motion and note can give a very different impression of
what the player is holding. The musician should be able to try that on
the signal path and keep the change in the score.

## Decision

Use the same source for playing, inspecting and editing the instrument.
A trace stage can list other operations with the same inputs. Pick one
and hear the complete dry strike compiled from the proposed text.
Return the precise function-name replacement and the number of written
notes and names of instruments that share this part of the sound.

Only the source can make the change permanent. Applying it to a draft
is one local undo step. Writing a take, exporting an instrument or
changing a live player remains an explicit action.

## What one change means

A line number locates the call approximately. A line may contain two
identical oscillators, a string that looks like a call, or a call that
runs several times. Look for direct calls with the right name in the
Lua tokens, ignoring strings and comments. Limit the line to four
candidates. Recompile each proposal separately under the normal limits.

Accept only a change to the chosen operation and its other channel, if
any. Compare the wiring before common expressions are shared. For
example, changing the second of two identical sines can split one player
operation into two. Check every voice root, the performance, the control
settings, the words and the effects as well. Account for shifts in the
byte columns of later phrase tokens on the same line.

Follow the dependencies of the changed operation through all voice
roots to count uses. A loop playing one instrument can affect thousands
of notes. A loop building several instruments from one call changes
several operations and needs a deliberate edit in code.

## Limits

The check applies to this performance, including its current seed,
settings and inputs. Another setting may take a different path through
Lua. A report can change and the resulting sound may be louder.
Try the whole phrase before writing it.

Editing a second, saved graph would introduce two answers to which
instrument to play. Patching only the running graph would offer changes
we could not necessarily express in the score. We accept the extra
compile during a trial to keep the proposed sound and edit together.
