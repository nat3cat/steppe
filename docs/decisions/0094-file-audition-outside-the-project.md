# ADR-0094: A file is previewed beside the project, not through it

## Decision

- **The preview is added to the device's first two outputs, after the project.** No meter, plug-in,
  recording or export can contain it.
- A file is read from the disk while it plays, from any place in it, so its length has no limit. The place
  is found in a compressed file too: nothing is converted first.
- When the disk is late the preview falls silent, holds its place and goes on. It never holds up the
  project.
- It is not saved and not an undo step.
- Selecting a file does not play it.

## Alternatives

- **A hidden track into the master:** meters and master plug-ins would react to it, and it would be in what
  is recorded from the master.
- **The start of the file in memory:** simple, but it ends too early for a long recording, where the place
  one looks for is often late, and even a short listen waits for all of it to be decoded.
- **Writing a compressed file as WAV first,** as for a project's audio: a wait of seconds for a long file,
  and gigabytes for something heard once.
