# ADR-0054: Freezing replaces a channel's whole chain and keeps its timing

## Decision

- **A frozen channel plays a recording of its items and all its effects**, taken before the fader. The
  fader, pan, mute, sends and their automation stay live.
- **What goes into the effects is recorded beside it only where a send or a key takes it there** when the channel is
  frozen. One that is made later is silent and says so, until the channel is frozen again.
- **It keeps the latency its effects had**, so that nothing else in the mix moves. Freezing saves CPU and
  memory, not monitoring delay.
- What was printed is locked, the sends and keys into the channel with it. What they and a modulation come from is
  not: the print goes on playing as it was, without them too, and the freeze says whose sound it holds.
- **Undo, redo and branches use the same recording**, so the file is kept as long as any version may need it.
- Freezing is refused where the print could be wrong: with live input, here or on a track that feeds it, with a
  master playrate, or with a sound that does not end by itself.
- Unfreezing restores the plug-ins from their saved state.
- Busses and masters cannot be frozen, nor part of a chain.

## Alternatives

- **Rendering again on undo:** slow, and a random plug-in would give another take.
- **Dropping the latency:** other tracks would be compensated differently after freezing.
- **Refusing a channel with a sidechain or a MIDI send into it:** the most common reason for a second input is the
  kick that ducks a bass, and the way out was to remove it, which changes the sound.
- **Always recording what goes into the effects:** twice the file, for a send that few channels have.
- **Building the items again beside the recording for such a send:** the take effects would run, which freezing is there
  to stop.
- **Locking the sources too, or marking a print as old when they change:** the kick could no longer be worked on, or
  every edit of it would ask to print the bass again.
