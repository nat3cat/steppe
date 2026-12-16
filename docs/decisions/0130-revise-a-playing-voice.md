# ADR-0130. Revise one instrument on its track

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0129](0129-instrument-revisions.md).

## The musical problem

Two tracks play the same glass piano. The player wants the left hand
to sound more like a bell. They have recorded the phrase, drawn a curve
for the ring time and learned that knob from their keyboard. The right
hand should still play the original instrument.

## Decision

Keep the effect ID and change the plug-in and its patch in one edit.
Compile the new voice as an independent, editable instrument. Give it
the same immutable library installation it would get on a new track.
This keeps every old definition available for undo and for other songs.

The player opens a particular instance with its current settings. Its
`fx_hash` guards the edit. Applying a source patch starts from those
settings. Sending an entire program explicitly chooses its own controls
and defaults. Only the chosen voice goes on the track.

An envelope, MIDI binding or modulation route belongs to a particular
control. Require that control to keep its name, semantic key and range.
A name alone misses collisions between generated keys. A key alone
can refer to a different knob after reordering the voices. Narrowing a
range could clip a curve. Refuse a change that would break a connection,
including a disabled one. The musician can still try the voice on a new
track. A narrower key map keeps the original performance and reports the
lost keys.

The history step carries the new sound, the compatible parameter keys
and a fingerprint of the previous **stored** sound. A merge can keep a
different label or wet level. It checks new connections and refuses a
concurrent sound edit. Replaying a revision needs no instrument file.
In the other direction, when the revision is already on the destination,
check the two plug-in descriptions before accepting a new connection.
It must still address the same knob with the same range. A change to
the starting value alone can merge either way. Built-in keyboard controls
have reserved keys and keep their identity when the display needs an extra
word to distinguish a musician's knob with the same name.

## Consequences

A replacement can cut a ringing voice. The existing plan keeps its
instance alive until the audio engine releases it. The UI drops old
parameter gestures and reattaches the native editor where possible.
An open editor cannot send changes from its old knobs to the new sound.

A revision leaves its files in the local library even after an undo.
A draft can therefore keep the exact sample by its installation and
recording digests. Editing a knob, updating to a different sample or
undoing a project edit cannot retarget a local code edit.
Rendering the project on a different computer still requires installation
of its instruments. The portable instrument file remains the way to take
one voice to another studio.
