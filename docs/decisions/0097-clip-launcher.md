# ADR-0097: A clip launcher beside the arrangement

The contracts are [launcher](../specs/launcher.md) and [session model](../specs/session-model.md).

## Decision

- **A clip is not an item without a position.** Some sixty places read an item's position. Clips are their
  own kind, in scenes, and share takes with items, so editors and take commands work on both.
- **A track plays either the arrangement or one clip.** What is playing belongs to the transport and is not
  saved.
- **Clips are compiled in advance.** A launch only names a position, on the project's grid, that everything
  playing the track can still reach. If one part would miss it, the launch is moved as a whole. A scene
  therefore starts together.
- **The place within a clip follows from the song's position**, so a seek or a loop keeps clips on the grid
  and a performance can be repeated exactly. MIDI clips count in beats, audio clips in time.
- Switching crossfades over 5 ms. Notes that were held end.
- **A performance can be captured and laid into the arrangement.** The result plays as it was heard. If it
  was stretched while playing, that is not exact, and the user is told.
- **Scenes and sections convert into each other**, in whole bars. What has no equivalent is refused, not
  approximated.
- The start of every clip is kept in memory, so a launch does not wait for the disk
  ([ADR-0163](0163-audio-from-the-disk.md)).
- Exports play the arrangement unless asked for a performance.

## Why

Material can be tried in any order before it has a place in the song. Without the way back into the
arrangement, that would be a second program.

## Alternatives

- **Compiling a plan for each launch:** too slow and not at an exact sample.
- **Each executor deciding for itself whether a launch is late:** a channel and the rack it feeds could
  play different clips.
