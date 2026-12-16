# ADR-0129. Reopen the instrument a player shaped

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0128](0128-portable-instruments.md).

## The musical problem

Two channels use the same instrument. The player makes one of them
brighter and turns down the touch response. Later they want that sound
in another piece. The score that built the instrument is gone. Even if
they still had the score, it would produce the old settings.

## Decision

Keep an independent Lua definition of the voice in the local script
folder. It is the same small program we can put in an instrument file.
The generated DSP remains the instrument that runs. Reading or playing
a project never runs the extra Lua. An explicit request to reopen a
voice verifies it against the installed DSP and then applies the current
instance's settings. Use the stored base for a knob under automation.
Keep the seed when the script uses noise or drift. Decline to flatten
internal modulation routes into a fixed setting. The result is ordinary music code with the knobs
already turned. The player can keep editing it in a different song.

Treat a keyboard's response as part of the sound. The gain, how many
notes can ring at once, and how touch affects level and articulation
belong in the voice alongside its knobs. A written phrase can still
set each strike independently. When copying that phrase to MIDI, the
player can hear and keep the compromises made for a single velocity.

## Consequences

Several instances share one immutable script and voice definition.
They can each have their own recording, settings and notes. No new
project field or path resolution rule is needed. Only the recording
installed with the script can be recovered this way. Exporting a
sampler still shares that entire recording.

A new set of defaults can produce a different plug-in ID. Keep both
definitions available. Changing the shared script under the old ID
would also change the sound of every project that uses it.

Independent source is optional for playback. Instruments installed
before this decision can acquire it when the same voice is installed
again. If a large key map cannot be expressed within the music source
limit, the instrument can still play. Keep its original program to edit
it. A hand-modified DSP script cannot be recovered as a music program.
