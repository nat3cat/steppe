# ADR-0061: While you write automation, you hear your hand

## Decision

- A level, pan or plug-in parameter that is being written **plays the control, not the old curve**. The hold
  is a flag beside the value, so it needs no new plan.
- Touch holds until the control is let go: when the mouse button comes up, when the plug-in says so, or half a
  second after the last move of something that cannot say. Latch and write hold until the pass ends. Then the
  written curve plays.
- **After a touch or a pass the old curve is back**, at the value it has there, and between two touches it stays as
  it was.
- A plug-in's own knob is held from the moment it reports the grab, on the audio thread. The main thread
  would be too late, and the curve would take the knob back.
- **What is recorded is where the hand was**, without any modulation that was running.
- Mute and the master playrate are not held.

## Why

The renderer is ahead of the ear. New points lie behind it, so it went on playing the old curve against the
hand, and compiled a plan for every one of them.
