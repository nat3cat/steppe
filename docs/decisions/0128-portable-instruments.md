# ADR-0128. An instrument leaves its score as a small program

A producer wants the reed from the second verse in another song, on another computer. The score needs that song's
chords and somebody's recording. The generated plug-in cannot be edited.

## Decision

- **A named voice is written out as Lua of its own**, with today's settings as its defaults. What the score had
  decided is a number in it. The same small program is in an `.instrument` file, beside an installed instrument, and
  in the editor when a playing instrument is opened.
- **Trust the program, never the product.** A script, id or path that comes with an instrument means nothing: the voice is
  compiled, written again and compared byte for byte.
- **The id is a digest of the script.** An id names one sound for ever, and two versions live side by side. The price
  is that no byte that a signal writes may change.
- **Recordings go along whole, and only on purpose.** Another key may read any part of one. Every export says how
  much audio leaves.
- **A project names a recording by its hash**, and each studio finds its own copy. Bringing instruments to a studio
  therefore never edits the song.
- **Changing an instrument on its track keeps its effect id** and everything connected to it, or is refused with the
  connection named. Only that instance changes.
- **The Script Player ships with the program**, since an installed instrument is part of a song. It is not among the
  plug-ins offered to other hosts; `dsp.export` makes one for them.

## Alternatives

- **A path in the project.** Installing in a second studio then changed the song, dirtied every branch, conflicted in
  merges, and was refused on a frozen track, whose player is exactly what was missing.
- **Install on opening.** Opening a file would run code from it.
- **A version number for the generator**, so that it could change and still read older scripts. Only one has ever
  existed. If its output has to change, that is when old scripts need a second writer.
- **A fingerprint of the voice beside the id**, to recognise one voice under two generators. Nothing ever read it.
