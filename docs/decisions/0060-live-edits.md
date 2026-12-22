# ADR-0060: Which edits reach a running plan without a new one

## Decision

- **Five kinds of edit skip the compile**: names, colours and other things nobody hears; levels, pans, wet,
  bypass, mute and solo; a plug-in's patch; the scalar playrate; and context that nothing follows.
  Everything else makes a new plan.
- **The test is conservative.** Two versions are compared whole, with only the fields of one kind copied
  over. A field added to the model later therefore compiles until someone decides otherwise. An edit of two
  kinds compiles, so both parts change together.
- **Audio threads read complete sets.** The main thread publishes a whole bank of values; a thread takes one
  or keeps the last, and never waits or mixes two.
- **An edit that the callback and the renderer both play compiles**, since they would apply it at different
  moments: moving a solo from a monitored track to another would silence both for 200 ms. Levels are
  exempt, because they blend.
- A patch goes to the plug-in directly, unless an envelope controls that plug-in or it answers with
  something a plan has to know, such as a new latency.
- What is heard is what a compiled plan would play from the same block; tests compare them.

## Why

A fader sends an edit for each movement of the mouse. Compiling each one cost up to 12 ms, growing with the
session, and the fader fell behind the hand.

## Alternatives

- **A shortcut for each command:** they grew to four, each with its own comparison.
- **Retrying until a consistent read:** enough edits would hold up the audio thread.
- **Switching both threads at the renderer's position:** possible, and more complicated than compiling the
  few edits concerned.
