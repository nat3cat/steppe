# Automation, modulation and VCAs

What moves a parameter while the song plays: an envelope, a hand that writes one, a rack's signal, a VCA
group. Why it works this way is in [ADR-0061](../decisions/0061-automation-write-holds.md) (writing) and
[ADR-0096](../decisions/0096-modulation.md) (modulation). The objects are in
[the session model](session-model.md); how edits reach a running plan is in
[the engine spec](engine.md#editing-a-running-plan).

| Part | Where |
| --- | --- |
| envelopes in a plan: curves, lanes, their evaluation | `host/engine/src/plan_automation.h`, `plan_stage.cpp` |
| a pass that writes: which mode records what | `host/engine/src/app/automation_writer.cpp` |
| values and holds published to a running plan | `host/engine/src/mix_runtime.cpp`, `plan_mix.h` |
| modulation routes compiled, bound and delivered | `host/engine/src/plan_compile.cpp`, `plan_modulation.cpp`, `plan_stage.cpp` |

A value is built in this order, and every reader of it agrees on the order:

1. the base: the control's own value, or its envelope's, or the hand's while a pass writes it;
2. plus the modulation routes into it, clamped to the parameter's range;
3. for a level, plus the VCAs that control the strip, clamped at the console's ceiling.

Offline renders and both real-time executors give the same samples at every block size. That holds because
everything here depends on the position in the song and never on where a block begins.

## Envelopes

Points are converted to samples when the plan is compiled: beats go through the tempo map. Each reader keeps
its own cursor, because a strip, its sends and a rack may run in different executors and at different
[shifts](engine.md#latency-compensation).

- **Mixer values** (level, pan, width and the other pan controls, mute, a send's level and pan) are evaluated
  for every sample and applied where the static value is, before a console encodes. Compensation counts as
  switched by its envelope from 0.5 up, and only while that envelope is active and has points.
- **Plug-in parameters** get an event at every envelope point, and at every multiple of 32 samples
  (`kAutomationStep`) inside a segment that moves, when the value differs from the last one sent. The grid is
  the song's, not the block's. Stock plug-ins take normalized values, others plain ones.
- **A step on the first sample of a run takes the last value at that sample**, like a step anywhere else.
- **An automation item cuts a segment, it does not reshape it.** Outside the item the original curve plays,
  over its original length.

A take can have envelopes for level, pan and mute. `pitch` can only come from a file, is never played, and
nothing warns.

An FX that an envelope or a route controls does not take patch edits on the running plan: they compile, or the
next event would undo them.

## Writing with a hand

A pass runs from play to pause or stop. Moves of a control whose envelope is in a writing mode go into that
envelope and make one undo step for each gesture. Times are kept in seconds and converted to the envelope's
own unit when they are stored, so a pass across a tempo change lands where it was heard. An erase removes the
points after the previous move up to and including the present one.

**While a control is written you hear the control, not the curve.** This is a hold. It is a flag that the plan
reads beside the value, so neither starting one nor adding points under it compiles anything.

| mode | the hold ends |
| --- | --- |
| touch | 500 ms after the last move; for a plug-in's own knob, when the plug-in reports its release |
| latch, write | when the pass ends |

- Held are level, pan, width, the dual positions, compensation, a send's level and pan, a VCA's level and
  plug-in parameters. Mute and the master playrate are not.
- **Letting go compiles**, and the written curve plays from there. The value glides over the usual smoothing
  time.
- **Undo, redo or another branch in the middle of a pass starts the pass again** at that point. What was
  written belongs to the version left behind, and gets no tail when the transport stops.
- A hold never outlives the pass that made it, and never exists while stopped.

A plug-in's own knob needs more, because the renderer is ahead of the main thread:

- The executor holds the lane itself from the block after the plug-in reports the grab. Touch ends with the
  release; latch ends at a start, a seek or a stop. A new plan carries an open grab.
- The main thread's hold follows. If it is released and taken again before the plan was told, the plan still
  sees a release (a counter, not only the flag), so no stale latch survives.
- A held lane sends nothing. Once free it sends its value at once and then keeps to the grid.

What is recorded is where the hand was. If a route moves the parameter, its present offset is taken off what
the plug-in reports. A lane also ignores a plug-in that repeats a value it was just sent, by parameter and for
the block after it as well: such an echo is not an edit. An edit without a gesture, made while the lane sends,
is lost for that reason; the lane would have overwritten it within 32 samples.

Proven by "write holds: …" in `host/engine/tests/test_modulation_engine.cpp` and by
`host/engine/tests/test_automation_write.cpp`.

## Modulation

A route takes a rack's Mod Out to a parameter, times a depth. It adds to the base and never writes the base,
the model or an envelope.

### A route is an edge

Whether enabled or not, a route is an edge of the plan from the rack to whoever applies the target: the track
for its FX, its takes' FX and its own mixer values; for a send, the strip or rack that applies the send's
level. From that follow:

- **Order and executor.** The rack runs first, and both ends always run in the same executor. A route can
  therefore pull a track into the live region, which the plan says (`modulation.live`).
- **Loops are refused** when they are made (`modulation.cycle`).
- **It arrives on time.** The signal is delayed so that the value computed for a sample of the song meets that
  sample at the target, in the same solve as a sidechain. Mixer targets read one grid step (32 samples) ahead,
  because they interpolate towards it. So a route into the fader of a track without latency adds up to 32
  samples, plus the rack's own latency. When that path is the longest one it adds them to the whole project's
  output latency.
- **Switching a route off costs the same**, and changes only its contribution. Depth and `enabled` are
  published without a compile; source, target and envelope lane are not.

### What the target gets

- **Mixer targets** (level, pan, width, a send's level) move linearly between grid points. Level adds dB, pan
  and width percent. A level of −∞ stays there. A modulated send always gets its own encoder.
- **A CLAP parameter that supports modulation** gets one modulation event for each grid point where the sum of
  its routes changed: signal × depth × range. Its base is untouched.
- **Any other automatable, continuous parameter** gets modulation through its envelope: the lane sends base
  plus sum, clamped, at its usual points. Without an active envelope such a route does nothing.
- An event that finds the block full waits for the next grid point and sends the value due there. Waits are
  counted (`modulation_deferred` in `engine.status`) and warned about.

### What was sent is remembered

A plug-in may keep an offset across a reset, so the plan remembers what it sent for each parameter.

- **The first block of a run sends every modulated parameter**, on the grid or not. A run begins where an
  offline render would begin: at a play start, a seek, a pause or a change of the loop. Racks restart there
  and delays are empty, so what follows is what a render from there gives. A loop's wrap is no such place:
  racks and delays run on over it.
- **A new plan goes on.** The memory moves with the plug-in. A parameter that lost its last route is sent one
  0. A route added while playing first sends on the grid.
- The memory is void when the plug-in was activated, reset or given a patch or state
  (`host::Instance::modulationEpoch`). It does not follow an FX to another track: if the same edit removed a
  route, that parameter keeps its last offset until the plug-in's next reset.

### FX of a take

A take's chain runs ahead of its track, so the edge lines up with the chain. Two consequences:

- **The chain starts one grid step before the item or clip**, whether it is modulated or not. The first sample
  heard then already has the right value at every block size. A plug-in that smooths its parameters still
  depends on the block size there, since the chain's start does.
- **On a channel with a modulated clip chain, launches need 32 samples more notice.** A press that close to
  the boundary takes the next one.

A route into a take that does not play (not the active one, or on a muted item) stays an edge for order but
carries nothing, and `modulation.list` says `inert: "take"`. Activating another take can therefore change the
plan's latency.

### When a route does nothing

The plan compiles, warns with `modulation.target` and plays without the route when the parameter is gone,
read-only or a bypass, when nothing can carry it, or when the plug-in is missing. A route into a frozen track
is silent without a warning, since the print contains it.

A plug-in that changes its latency because of a modulated parameter would make the plan rebuild for ever. The
routes into that FX are switched off (`modulation.latency`) until one of them is edited, the FX is replaced or
the project is opened again.

While the other executor still owns a rack's modules, its Mod Outs hold their last value and send nothing.

`host/engine/tests/test_modulation_engine.cpp` compares real time with offline renders for all of this: both
executors, several block sizes, through the bridge, from a seek and across loops.

## VCA groups

A VCA adds its level, in dB, to every strip it controls. It is control data only: no node, no latency, and the
members' faders and envelopes never move.

- The sum is applied at the member's fader, before the console encodes. Any part at −∞ makes the sum silent.
  The sum is clamped at the console's ceiling, a gain of 4; the unclamped sum can be queried.
- **A post-fader send first takes the clamped level and then its own.** Turning the send down therefore cannot
  bring back what the ceiling took. Pre-fader sends ignore the VCA, like the fader.
- A VCA's mute adds to the member's. Its solo soloes its members. One function decides who is silenced by a
  solo, `model::soloSilencedTracks`, for the sound and for every display.
- A stem of a member keeps its VCAs. A stem through the master drops solos first, so that a solo elsewhere
  cannot silence it.
- A plan with more than a million copied curve points for VCAs and sends is refused.
