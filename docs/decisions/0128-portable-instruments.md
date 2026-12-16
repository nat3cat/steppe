# ADR-0128. Take the instrument to another song

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md) and
[ADR-0122](0122-music-source-library.md).

[ADR-0129](0129-instrument-revisions.md) adds recovery from a live instance.

## The musical problem

A producer wants the reed in the second verse. It plays a short stretch
of piano through a filter. In the next studio the original project and
the pianist's performance are private. A copy of the score would require
that song's chords, its tempo and a recording on somebody else's disk.
The producer needs the reed, an honest account of which audio will go
with it, and a way to keep working on its sound.

## Decision

Save a named, playable signal graph as a small independent program.
Write ordinary music code declaring a local instrument called `voice`.
The current knobs become its defaults. Choices the score already made,
including tuning and key maps inferred from a performance, become values.
The recipient can play a key, use the code in a score or install a local
Script Player instrument. Each of these is an explicit action.

Put the program, the keyboard seed and any audio the voice reads in one
`.instrument` file. For sample playback include the entire bound interval.
A different key or knob position may reach any of it. Omit the recording
altogether for a synth, even when the score used the sound to measure
tuning. A user sharing a sampler must be willing to share the recording.
Names and numbers in the voice can also describe the original work.

On export, reconstruct the instrument in an empty song and require the
same generated script. On import, read the declared language in the
bounded music sandbox, reconstruct the graph and extract it afresh.
Accept compatible changes in how Lua is printed. Never take a plug-in
identifier, a path, generated C++ or a binary from the document.
Installing a local script uses the ordinary generator and library rules.

## Consequences

Writing a take imports its recording into project media and stores
the edited program as usual. Opening, undoing and replaying that edit
are independent of the exchange file. A project containing a live
Script Player instance still depends on the local script library.

Keep the instrument file and the personal source library distinct.
Use the library for the author's functions, comments, examples and
the logic that adapts to each performance. Use the instrument file for
one sound that works immediately in the next song. A native plug-in
export remains a separate way to play a script in another host.
