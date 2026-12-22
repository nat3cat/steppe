# ADR-0121. Music code on the timeline

A phrase, the sound of its notes and the rules that vary them fit in a short program. Importing a recording of the
result loses the rules; a plug-in can play live but has no business arranging a project from the audio callback.

## Decision

- **What a musician keeps is a take.** It carries the program and what it read, beside the audio or MIDI that came
  out. Playing, opening, undoing and merging never run a program. Generated code can be old, slow or broken without
  touching a finished song.
- **Evaluation is an explicit command**, offline, on a snapshot. The result is published whole, in one undo step.
- **Lua writes events and a graph of signals; native code runs the graph.** The graph is data, so it can be traced,
  shared between notes and translated into a live instrument that needs no Lua.
- **The Lua state is new for every score and can reach nothing.** Bounded in time, memory and size.
- **People and agents use the same commands**, with hearing and writing apart.
- **Scores keep copies, not links.** The program library is a folder of plain files; a take has its own copy of
  the source and of the MIDI it read, and the hash and interval of its recording. Updating several scores is an
  explicit list, checked first and applied as one step (`music.revise`).
- **A drawing on a mixer lane is an automation item** with a program. The curve below it stays.
- **A signal operation is added when a voice cannot be built without it**, and does one thing: `travel` integrates a
  rate, `wrap` finds the place in a cycle, `resonate` is one ringing mode, `formant` one band of harmonics,
  `harmonics` a series with fixed weights. Loops, crossfades and choices stay with the author.

## Alternatives

- **A scientific runtime** (Python, NumPy) would make a project depend on installed packages, and give a score access
  to the machine. [Buffers](0150-music-buffers.md) cover the need inside the sandbox.
- **A new language** would have fixed the vocabulary before there was music to test it on. Another front end can
  still produce the same events and signals.
- **Live links** between a score and its sources, or between scores that share an instrument, let one edit change
  a performance that somebody had finished. `status` says what changed instead, and the musician decides.
- **Importing modules** from the library has the same fault: a take would change with a file.
- **Limits as a choice** (three named profiles saved with a take) asked a question nobody could answer. A call has a
  small budget because someone waits for it, a job a large one.
