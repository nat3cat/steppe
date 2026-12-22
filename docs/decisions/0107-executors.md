# ADR-0107: One set of rules for every thread that plays

The contract is [realtime](../specs/realtime.md).

## Decision

- **Three executors play a plan**: the callback alone, or the renderer and the live part of the callback
  together ([ADR-0012](0012-anticipative-processing.md)). They share one routine for taking a new plan, one
  for leaving a position (a seek, a pause, a changed loop) and one for starting and stopping.
- **Who runs is a type**, not a number, so that a wrong one does not compile.
- **State belongs to one owner**: main thread, callback, renderer, or a named exchange between them. Debug
  builds stop when another thread touches it.
- **A transport change is published whole**: position, loop, playing and count-in together.

## Why

Three copies of the same steps had drifted apart. One of them reset every plug-in twice on a pause.

## Alternatives

- **Three classes with virtual functions:** they share most of their state.
- **Comments:** they were there, and did not keep the copies alike.
