# ADR-0078: Unsaved work comes back after a crash

## Decision

- **An untitled project autosaves** like a saved one, into a folder of its own beside its recordings.
- **A lock the system releases tells a crash from a running program.** Process ids are reused, and a marker
  file cannot tell a second running copy from a crash.
- **Nothing with content is deleted unasked**, and nothing is loaded unasked. The user is shown what was
  found, with its size, and recovers or deletes it.
- Recovery takes the newest autosave that can be read. What could not be read is kept beside the project.
- **Newer is decided by number.** Each autosave has one, and a saved file records the last it includes.
  File times go wrong when a clock is set back.
- Recovery opens only regular files that resolve inside the folder it is recovering.

## Alternatives

- **Deleting old sessions after some time:** deletes recordings unasked.
- **Loading the recovered session by itself:** it may not be the one the user wants.
