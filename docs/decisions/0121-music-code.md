# ADR-0121. Music code on the timeline

**Status** Accepted for development on 2026-12-16. Extends ADR-0006 (Lua),
ADR-0082 (media), ADR-0095 (song context) and ADR-0105 (listening).

## Why

A score, the sound for each note, and the rules that vary a performance fit in
a short program. Importing the result as a recording leaves the musician with
no way to change a rule or play the instrument. A plug-in can play live but
has no business arranging the project from inside an audio callback.

The first acceptance test is a glass bell. Write its partials and its phrase
together, hear it before editing the project, keep the phrase on the timeline,
change one partial, and undo that change. Close the project, reopen it, and
recover both the sound and the means of making it.

## Decisions

1. The unit a musician keeps is a **take**. It can carry the source text,
   language version, controls, seed, original length and a fingerprint of the
   generated material. Its source is ordinary audio or MIDI. Playback, project
   loading, undo and branch replay never run a music program. A copied take
   can be edited independently. A generated take is a record of a particular
   performance, even after a change of tempo or a piano-roll edit.
2. Evaluation is explicit. Read a snapshot of musical time and harmony.
   Build a score of events and a graph of signals. Execute the graph in
   native code, offline. A successful write publishes a complete result
   through the command bus in one undo step. A failed attempt leaves the
   previous performance intact. Keep earlier takes available to the musician.
3. The first front end is a small library for the Lua 5.4 already shipped
   with the DAW. A fresh, restricted state describes each score. It cannot
   dispatch commands, open files, or use the persistent globals of script.run.
   Bound program size, instructions, memory, graph complexity, sample work
   and output. Seed musical randomness explicitly. A Lua loop can phrase
   notes, while a native operation can process a whole block of samples.
4. A signal is data. Keep enough structure to run the same expression for
   multiple notes, identify its source, and translate suitable instruments
   to the existing DSP language. Score control flow runs once. A live voice
   must work without Lua or a project reference in the audio callback.
5. A person and an agent use the same commands. Keep preview separate from
   publication, expose the controls by name, and give failures a source line
   and a recovery action. A performance can be detached without changing
   the sound.

## Alternatives and limits

Embedding an unrestricted scientific runtime would make project behaviour depend
on installed packages and grant source files capabilities unnecessary for a
score. A separate Python client can still build scores and exchange media.
A new grammar would freeze design choices before we have evidence from making
music. Try the musical vocabulary first. If another front end proves useful,
it can produce the same events and signals.

A generator cannot in general be inferred from its edited output. Retain the
human performance and generate a separate take. Automatic dependency tracking,
reconciling individual edits with regeneration, and a visual graph editor are
separate design problems. Cross-platform playback relies on the saved media.
Floating point library differences can affect a fresh render.

## Implementation, 2026-12-16

[ADR-0125](0125-keeping-a-performance.md) defines how a new MIDI take can
retain edits from the previous performance, and when Steppe must ask the
writer to resolve a conflict.
