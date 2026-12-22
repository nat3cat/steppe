# ADR-0054: Freezing replaces a channel's whole chain and keeps its timing

## Decision

- **A frozen channel plays a recording of its items and all its effects**, taken before the fader. The
  fader, pan, mute, sends and their automation stay live.
- **It keeps the latency its effects had**, so that nothing else in the mix moves. Freezing saves CPU and
  memory, not monitoring delay.
- What was printed is locked. The sources of a sidechain or modulation are not: the print goes on playing
  without them.
- **Undo, redo and branches use the same recording**, so the file is kept as long as any version may need it.
- Freezing is refused where the print could be wrong: with live input, with a master playrate, or with a tail
  that does not end.
- Unfreezing restores the plug-ins from their saved state.
- Busses and masters cannot be frozen, nor part of a chain.

## Alternatives

- **Rendering again on undo:** slow, and a random plug-in would give another take.
- **Dropping the latency:** other tracks would be compensated differently after freezing.
