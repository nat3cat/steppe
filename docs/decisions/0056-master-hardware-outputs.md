# ADR-0056: Masters choose their outputs, record what they play, and hold the print

## Decision

- **A master's device outputs are a field of the master** (`hw_output`): a pair, one, or none. The main
  master plays to 1/2 unless told otherwise. Masters that share an output add up.
- All masters with outputs play in step ([ADR-0051](0051-read-ahead-latency-compensation.md)). A mix can
  render several masters, a file each.
- **A master can be armed.** Its take is its output, sample for sample what a render writes, taken as it is
  played, so a seek or a dropout is never in it.
- **The take is an item on the master, played after its fader.** It is a finished mix: decoding, effects and
  fader have been applied and must not be applied twice. While the master records, its items are silent.
  `lane_mute` compares the print with the live mix.

## Alternatives

- **Routes to outputs:** every master needs exactly one answer, and a route can be missing.
- **Items at the master's input:** decoded and processed again.
- **Recording on the render thread:** it is ahead of what is heard; audio thrown away by a seek would be in
  the take.
- **A track type for prints:** more to learn for an item on the master it came from.
