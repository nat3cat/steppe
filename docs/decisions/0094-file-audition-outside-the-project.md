# ADR-0094: A file is previewed beside the project, not through it

## Decision

- **The preview is added to the device's first two outputs, after the project.** No meter, plug-in,
  recording or export can contain it.
- The start of the file is decoded into memory, with a limit counted in frames, so that a long file at a
  high rate cannot use up memory. It is not saved and not an undo step.
- Selecting a file does not play it.

## Alternatives

- **A hidden track into the master:** meters and master plug-ins would react to it, and it would be in what
  is recorded from the master.
- **Streaming from disk:** no limit and no wait for long files. More work, and it can still be done.
