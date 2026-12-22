# ADR-0027: Controllers move things through commands

## Decision

- A learned controller moves its target with the same command the mouse uses, on the main thread: one undo
  step for a movement, linked groups follow, and automation records it.
- **What is bound to a sound belongs to the project**: bindings of plug-in parameters, strips and sends are
  saved, copied with their object, and visible to agents. **What is bound to an action belongs to the
  user** (`controls.json`).
- Every device is heard; a binding may name one, by part of its name.
- Absolute knobs can wait until they reach the value (soft takeover). Three encoder conventions are read.
- "Last touched" follows the parameter or send the user moved last, not what an agent moved.

## Alternatives

Applying values in the audio callback (faster, but the project would no longer know its own state), bindings
in the interface's file (no undo, lost with a preset), or a setting that makes a device a controller (port
names change with the USB socket).
