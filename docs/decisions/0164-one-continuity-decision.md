# ADR-0164: Whether a sound goes on is decided once

The contract is [realtime](../specs/realtime.md#what-goes-on-and-what-begins-afresh) and
[engine](../specs/engine.md#from-one-plan-to-the-next).

## Decision

While the song plays, a plan, a seek, a stop, a start or an armed track can come between any two frames, and
several of them at the same one. At each such boundary, each thing that sounds either goes on or begins
afresh. That is decided in one place, from facts that no step on the way there changes:

- **What becomes of a node** is one pure function of a few facts (`playback/continuity.h`): it goes on, it
  rings on (someone is heard through it, and only the song's part ends), or it begins afresh. All executors ask
  it, for a plan, a cut and a start alike. Boundaries on one frame are crossed one after the other.
  An executor crosses a cut as it learns of it, even if it has yet to find out where the song goes on. There its nodes
  are located once more.
- **What of the new plan is what of the old** is one match of nodes, edges, plug-ins, takes and what they
  read. It is made once for an adoption. It also says whether what goes on does so in the same way, or with a
  step to be taken off.
- **What crosses from the renderer to the callback** is an offer, `Handover`: the state as of one frame of one
  epoch. The callback accepts it whole, on exactly that frame, or takes nothing from it.

The rest carries that out. Carrying, locating and smoothing read the decision and make none of their own. What a
node, an edge or a stage keeps while it runs is moved as one piece, so that new state goes along by itself.

A plug-in exists once for all executors and can come to a node that goes on, so what becomes of it is asked where it
arrives. Whoever claims one that was left behind resets it, and leaves alone one that was offered and is taken on
that frame. In another chain of the same executor it keeps its tail, and is reset only if it may hold that chain's notes.

What the listener has heard of a launch is another question, and stays with the launch queue. That a node's
state went over says nothing about it.

## Why

Each of these steps had its own idea of what goes on: by instance, by effect, by item, by whether a delay had
been carried, by whether the callback had its place yet. Each was right alone. Two boundaries at one frame made
them disagree, and a sound was heard twice, clicked, or left a note hanging. Every such pair had been mended by
itself.

## Alternatives

- **Both plans play on for a few milliseconds and are faded.** A plug-in, a feedback loop and a bridge exist
  once and cannot have two histories. It costs twice the time in the callback just when that is short. And it
  neither lets go of a pedal nor says whether a launch happened.
- **Running state outside the plan, by id.** Nothing would have to be carried. But sizes and orders come from the
  plan, both executors need their own at a handover, and the block would look everything up through one more step.
- **The callback owes the cut until it knows its place.** Then every plan that comes before has to know what the cut is
  going to end, and what has ended at the device already ends a second time in the strip.
- **More special cases.** There were dozens, and the pairs of boundaries grow with the square.
