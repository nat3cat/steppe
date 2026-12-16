# ADR-0122. A personal library of music programs

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0121](0121-music-code.md).

## Why

A useful instrument can be a dozen lines inside a score. A musician should
be able to keep its sound, hear how it was played and borrow just the
instrument for another piece. A collaborator should be able to do the same
with a text editor. Opening an old project must give the original performance
even after its author has revised the instrument or lost the library.

## Decision

Keep one ordinary UTF-8 Lua file per named program in a per-user folder.
The first comment can hold the versioned settings. A line containing
`-- @example` separates reusable definitions from a playable demonstration.
The split is textual. Opening or inserting copies text into the draft.
Reading, listing and saving files never evaluates a program. A take gets a
complete copy of the source and the settings used. Recordings remain a
deliberate choice in the receiving project.

Use names for browsing and a digest of the complete file for revision
checks. Serialize writers across hosts, require the expected revision to
replace different content and preserve the old file before publishing.
Keep the library independent of project history and the directory of
compiled instrument scripts. The [music code specification](../specs/music-code.md#the-source-library)
defines the wire format and limits.

## Consequences

- A single file works as a unit of exchange. Descriptions and comments are
  visible to anyone receiving the file. A file with no header uses defaults.
- No module resolution or live imports occur. When a musician revises a
  function, earlier scores stay as they were. An author who wants the new
  version must choose where to use it.
- Duplicating source can cost space, and the person combining snippets must
  resolve name clashes. Keep the 64 KiB source bound on the combined score.
- Old files in the history folder take space. External text editors can
  ignore the library lock. A final reread narrows the time in which one can
  race the rename. This is a local library, with no distributed lock or
  conflict resolution between cloud replicas.
