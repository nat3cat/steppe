# Automation, modulation and VCAs

What moves a parameter while the song plays: an envelope, a hand that writes one, a rack's signal, a VCA
group. Why it works this way is in [ADR-0061](../decisions/0061-automation-write-holds.md) (writing) and
[ADR-0096](../decisions/0096-modulation.md) (modulation). How edits reach a running plan is in
[the engine spec](engine.md#editing-a-running-plan).

| Part | Where |
| --- | --- |
| automation items laid into their envelope, the budget | `host/engine/model/src/automation.cpp` |
| what copies, joins and removals do to routes | `host/engine/model/src/take_copy.cpp`, `host/engine/src/commands/command_validation.cpp` |
| envelopes in a plan: curves, lanes, their evaluation | `host/engine/src/playback/plan_automation.h`, `plan_stage.cpp` |
| a pass that writes: which mode records what | `host/engine/src/app/automation_writer.cpp` |
| values and holds published to a running plan | `host/engine/src/playback/mix_runtime.cpp`, `plan_mix.h` |
| modulation routes compiled, bound and delivered | `host/engine/src/playback/plan_compile.cpp`, `plan_modulation.cpp`, `plan_stage.cpp` |

A value is built in this order, and every reader of it agrees on the order:

1. the base: the control's own value, or its envelope's, or the hand's while a pass writes it;
2. plus the modulation routes into it, clamped to the parameter's range;
3. for a level, plus the VCAs that control the strip, clamped at the console's ceiling.

Offline renders and both real-time executors give the same samples at every block size. That holds because
everything here depends on the position in the song and never on where a block begins.

## Envelopes

An envelope belongs to the one parameter it moves. Commands keep at most one for each.

| On | Parameters | Positions |
| --- | --- | --- |
| a strip | level, pan, width, the dual pan's two sides, compensation, mute | song |
| a send | level, pan, mute | song |
| a VCA | level | song |
| a rack's knob | that knob | song |
| the main master | the master playrate, 0.25 to 4 ([playrate](playrate.md)) | song |
| an FX of a strip or of an item's take | any [parameter](session-model.md#plug-in-parameter-references), its wet level (`host.wet`), its bypass (`host.bypass`) | song |
| an item's take | level, pan, mute | beats from the item's start; they [stay on its sound](#going-along-with-items) |
| a clip's take, and its FX | level, pan, mute; any parameter | from the clip's start: beats in a MIDI clip, seconds in an audio clip |

A strip's pan mode decides which of its pan controls are heard. An envelope on one of the others keeps its points and is
named by a warning of the plan, by `env.add` and by the `track.set` that changed the mode (`automation.ignored`).

`host.wet` (0 to 100 percent) and `host.bypass` (on from 0.5) are what `fx.set` sets as `wet` and `bypass`: the host's
own controls around a plug-in, so they work for every plug-in and stay when it is replaced. An instrument that no
sound goes into has no wet level, and a plug-in that sends notes no bypass lane, because its notes have no other way to go; `env.add` refuses both.

Song positions are in the envelope's own timebase. Values are in the unit people read: dB, percent, a ratio, or the
parameter's own. Between two points the value moves in the parameter's normalized range
([ADR-0010](../decisions/0010-semantic-parameters.md)), so a filter sweep is even to the ear. Where an edit cuts a curve, the
value there becomes a point and the shapes on both sides stay.

**A curve plays instead of its control's own value**, as soon as it has two points or an automation item. An edit of
that value, by a patch or a preset too, is kept and warned about with the envelope's path (`automation.overrides`), or
goes into the curve where a writing mode records it. **An envelope with one point is a level, not a curve**
(`model::levelEnvelope`): its control goes on setting it, and an edit moves the point in the same undo step, at the
running plan too. A take's level and pan have no control beside their envelope, which multiplies with the take's gain.

`read` plays; `touch`, `latch` and `write` also [write](#writing-with-a-hand). A take and the FX of a clip cannot be
written: they repeat or move.

### Automation items

An automation item is a piece of curve that can be moved, repeated and shared. It lies in the song, so the envelopes of
takes and of clips' FX have none.

- **It replaces the envelope over its span.** Its points repeat every `source_length` while it loops; one that doesn't
  loop holds its last value. A later item cuts an earlier one, and the value steps at both edges.
- **One made without points sounds like what it covers**: `autoitem.add` takes the piece of the curve that plays there,
  its shapes in the parameter's own scale (`model::playedPiece`), or the control's own value where nothing is drawn.
- Each value becomes `baseline + amplitude × (value − baseline)`.
- Items of one `pool` share their points and source length: an edit of one changes them all.
- **Its positions are beats**, also on an envelope in seconds. The points are placed through the tempo map, and the
  curve between them then runs in the envelope's own domain.
- One envelope may expand to 1,000,000 points (`kMaxEnvelopePoints`): hours of a fader that never rests. More is
  refused with `automation.budget`.

### Going along with items

The lanes of a track, its sends, its racks and its plug-ins lie in the song, not in its items. `env.move` takes what
they play over a stretch somewhere else, as an item over it goes (`model::AutomationMove`):

- **Everything is read before anything is laid down**, so items that overlap and a move by less than its own length take
  each point once. Stretches that touch and go the same way are one.
- **Nothing else changes.** Where a stretch was, the curve goes straight from the value at its one edge to that at the
  other. Where it is laid, the lane steps into it and back out. A segment that an edge cuts keeps its course. A point at
  an edge that is on its neighbours' line anyway is left out, so an item that is moved back leaves no trace.
- **Around it a control without a curve keeps its own value**: a lane that starts with what is laid down gets a point
  for it. Where that value can't be read, as of a plug-in that isn't there, it is refused (`env.unknown_value`).
  A lane that automation items alone hold gets the points that it plays between them.
- The automation items that lie wholly inside go along, as far as they play. A lane with one point is a level and stays.
- **What an automation item hides of an earlier one stays hidden** when it goes: the earlier one then ends where it
  began.
- **Automation items make room where it is laid.** One inside goes, one that reaches in is cut at the edge, and one that
  reaches over both leaves a part on either side. What is left plays what it did: a loop keeps its whole passes, and a
  part of a pass becomes an item with points of its own. A segment that the item's end cuts is part of the whole
  segment there too.
- `keeps: time` holds the points to their seconds where the tempo differs, as an item in seconds is held. Stretches that
  touch are then moved each by itself.
- On another track the strip's own lanes go, and `automation.not_moved` counts those that have no control there. It also
  names the sends that stay because the track they play into is frozen.

`env.copy` and `env.paste` do it by way of a clipboard. The pieces hold what they play, so that a paste replays on a
branch where the original is gone.

The lanes of a take's plug-ins belong to its item. Every command that moves or copies a whole item takes them along
(`carryTakeLanes`), and a trim leaves them where they are.

**What is drawn on a take itself stays on its sound.** Whatever changes what the take plays when takes the points
along (`host/engine/src/items/take_curves.h`): a trimmed start, another offset or speed, stretch markers, quantized hits.
What the item then leaves out keeps its points too, before beat 0 or after the end, and it is there again when the item is
drawn out. So a split gives both pieces the whole curve, and they join again without a trace. Only such a lane can have
points before 0.

### In a plan

Points are converted to samples when the plan is compiled: beats go through the tempo map. All readers of an envelope
share the one compiled curve. Each keeps its own cursor and its own [shift](engine.md#latency-compensation), because a
strip, its sends and a rack may run in different executors and at different places. A cursor that is far from the
position, as after a locate, finds its place by bisection.

- **Mixer values** (level, pan, width and the other pan controls, mute, a send's level and pan) are evaluated
  for every sample and applied where the static value is, before a console encodes. Compensation counts as
  switched by its envelope from 0.5 up, and only while that envelope is active and has points.
- **An FX's wet level and bypass** mix its output with its delayed input for every sample, as late as the plug-in's
  output is. A step of either takes 10 ms, like a click on the button. With a drawn bypass the plug-in runs on while it
  isn't heard, so that its tail and its state are right when it comes back; it costs what it costs when it is heard.
- **Plug-in parameters** get an event at every envelope point, and at every multiple of 32 samples
  (`kAutomationStep`) inside a segment that moves, when the value differs from the last one sent. The grid is
  the song's, not the block's. Stock plug-ins take normalized values, others plain ones.
- **While the transport stands, every curve stands** at the playhead (`SongClock`). Blocks go on, and so does what
  modulation adds: its grid runs on through them, whatever their size.
- **A step on the first sample of a run takes the last value at that sample**, like a step anywhere else.
- **An automation item cuts a segment, it does not reshape it.** Outside the item the original curve plays,
  over its original length.

A take can have envelopes for level, pan and mute. `pitch` can only come from a file and doesn't play; the plan
warns.

An FX that an envelope or a route controls does not take patch edits on the running plan: they compile, or the
next event would undo them.

## Writing with a hand

A pass runs from play or record to pause or stop, or until the audio device goes away or is changed. Moves of a
control whose envelope is in a writing mode go into that envelope and make one undo step for each gesture. Times are
kept in seconds and converted to the envelope's own unit when they are stored, so a pass across a tempo change lands
where it was heard. If the tempo is edited in the middle of a pass, it goes on at the beat it had reached, with the
song.

**A pass changes only the stretch it wrote**: a touch the time it was held, latch and write mode up to the stop. Around
that stretch the old curve plays as it did:

- The stretch begins with a step from the curve's value to the control's and ends with a step back, each
  1/1000 beat wide. A segment that a stretch cuts keeps its course: `model::EnvCurve::piece` splits a curved one
  into points that play the same.
- Inside the stretch the old points go, and moves less than 100 ms apart are joined by straight lines. A longer
  gap is a rest: the value holds, and the next move is a step.
- The loop's end and a seek end the stretch as letting go does, and a new one begins where playback goes on. So
  a control held through a loop writes the loop, and what lies outside it stays. The main thread counts the rounds by
  where it sees the song, and looks twice in each (`AutomationWriter::nextRound`).
- Letting go belongs to the drag's undo step, or is a step of its own where nothing was dragged (a learned
  controller, a command).
- **An engine that stops by itself ends the pass where a stop would have.** What was written is in the project, in one
  step, once the engine is gone (`AutomationWriter::engineStopped`). If it can't be written, `engine.error` says so.
- A plug-in's knob that is still held as the song stops or jumps is written up to there (`PluginEdits::writeHeld`).
  An edit of something else leaves the hand on it.
- In latch and write the last value stays up to the stop, and the curve steps back there. A switch is what it was drawn
  as again, and a lane with one point has its old level.
- Write mode begins with the pass, at the value the control has itself, whether anybody moves it or not. A plug-in's
  parameter is first given that value back (`InstancePool::takeBack`). A recording is a pass too.
- **Nothing is written before the song moves.** While it is [counted in](realtime.md#what-the-callback-adds), a move is noted: write
  mode begins with the last value, latch and a touch that is still held write it from the start on, and a touch that has
  ended or a count-in that is stopped leaves nothing. A lane with one point follows its control, as while nothing plays.
- What a freeze has printed or locked is left as it is: a frozen track's effects, its racks' knobs and what other tracks
  send into it. Its own fader is written, since that acts behind the print. A lane that is refused for another reason
  (`automation.budget`) takes none of the others with it.
- A switch, a choice and a whole number are written as steps that hold (`square`): nothing between two values is ever
  played.

**While a control is written you hear the control, not the curve.** This is a hold. It is a flag that the plan
reads beside the value, so neither starting one nor adding points under it compiles anything.

| mode | the hold ends |
| --- | --- |
| touch | for a drag, when the mouse button comes up; for a plug-in's own knob, when the plug-in reports its release; else 500 ms after the last move |
| latch, write | when the pass ends |

- Held are level, pan, width, the dual positions, compensation, a send's level and pan, a VCA's level, racks'
  knobs, and plug-ins' parameters, wet levels and bypasses. Mute and the master playrate are not: a move of theirs
  compiles.
- **Letting go compiles**, and the written curve plays from there. The value glides over the usual smoothing
  time.
- **Undo, redo or another branch in the middle of a pass starts the pass again** at that point. What was
  written belongs to the version left behind, and gets no tail when the transport stops. A merge doesn't: the pass
  goes on in the envelopes that it began in, whatever they are called now.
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

Proven by "write holds: …" in `host/engine/tests/automation/test_modulation_engine.cpp` and by
`host/engine/tests/automation/test_automation_write.cpp`.

## Modulation

A route takes a rack's Mod Out to a parameter, times a depth. It adds to the base and never writes the base,
the model or an envelope. Routes into one parameter add up.

| Into | Depth is | Range |
| --- | --- | --- |
| a parameter of an FX in a strip's or a take's chain | a fraction of the parameter's range | ±1 |
| the level of a strip, an audio send or a rack send | dB | ±48 |
| the pan of a strip, the width of a channel or a buss | percent | ±200 |

An FX inside a rack is not a target: a cable does that. There can be one route from an input to a parameter, and 4096
in a project. The commands also ask the plug-in: a parameter that is stepped, read-only or a bypass is refused, and one
that can only be reached [through its envelope](#what-the-target-gets) needs that envelope to be on.

### A route is an edge

Whether enabled or not, a route is an edge of the plan from the rack to whoever applies the target: the track
for its FX, its takes' FX and its own mixer values; for a send, the strip or rack that applies the send's
level. From that follow:

- **Order and executor.** The rack runs first, and both ends always run in the same executor. A route can
  therefore pull a track into the live region, which the plan says (`modulation.live`).
- **Loops are refused** when they are made ([below](#loops)).
- **It arrives on time.** The signal is delayed so that the value computed for a sample of the song meets that
  sample at the target, in the same solve as a sidechain. Mixer targets read one grid step (32 samples) ahead,
  because they interpolate towards it. So a route into the fader of a track without latency adds up to 32
  samples, plus the rack's own latency. When that path is the longest one it adds them to the whole project's
  output latency. An edit that makes the signal wait longer or shorter keeps what is on its way, for the
  same samples of the song. Where that leaves some without a value they hold the one before.
- **Switching a route off costs the same**, and changes only its contribution. Depth and `enabled` are
  published without a compile; source, target and envelope lane are not.

### What the target gets

- **Mixer targets** (level, pan, width, a send's level) move linearly between grid points. Level adds dB, pan
  and width percent. A level of −∞ stays there. A modulated send always gets its own encoder. What moves a
  fader or pan moves the sends that take it.
- **A CLAP parameter that supports modulation** gets one modulation event for each grid point where the sum of
  its routes changed: signal × depth × range. Its base is untouched.
- **Any other automatable, continuous parameter** gets modulation through its envelope: the lane sends base
  plus sum, clamped, at its usual points. Without an active envelope such a route does nothing.
- An event that finds the block full waits for the next grid point and sends the value due there. Waits are
  counted (`modulation_deferred` in `engine.status`) and warned about.

### What was sent is remembered

A plug-in may keep an offset across a reset, so the plan remembers what it sent for each parameter.

- **The first block of a run sends every modulated parameter**, on the grid or not, and once more where the run's
  first value arrives behind the latency on its way. A Mod Out takes that value at the run's first frame, wherever
  the grid lies, and faders and sends begin with it. A run begins where an
  offline render would begin: at a play start, a seek or a pause ([an epoch](realtime.md#what-the-callback-adds)). Racks
  restart there and delays are empty, so what follows is what a render from there gives, except in a strip
  someone [is heard through](realtime.md#cuts-and-monitoring). A loop's wrap is no such place: racks and delays
  run on over it.
- **A new plan goes on.** The memory moves with the plug-in. A parameter that lost its last route is sent one
  0. A route added while playing first sends on the grid.
- The memory is void when the plug-in was activated, reset or given a patch or state
  (`host::Instance::modulationEpoch`). It does not follow an FX to another track: if the same edit removed a
  route, that parameter keeps its last offset until the plug-in's next reset.

### FX of a take

A take's chain runs ahead of its track, so the edge lines up with the chain. The chain starts with the item or the
clip, and in its first frame it is sent every modulated parameter, on the grid or not. So the first sample heard
already has the right value, and what a plug-in makes of it by smoothing is the same at every block size.

A route into a take that does not play (not the active one, or on a muted item) stays an edge for order but
carries nothing, and `modulation.list` says `inert: "take"`. Activating another take can therefore change the
plan's latency.

### When a route does nothing

The plan compiles, warns with `modulation.target` and plays without the route when the parameter is gone,
read-only or a bypass, when nothing can carry it, or when the plug-in is missing. A route into a frozen track
is silent without a warning, since the print contains it.

A plug-in that changes its latency because of a modulated parameter would make the plan rebuild for ever. One that
changes it more than twice without an edit loses the routes and the rack cables into it (`modulation.latency`) until
one of them is edited, the FX is replaced or the project is opened again.

While the other executor still owns a rack's modules, its Mod Outs hold their last value and send nothing.

`host/engine/tests/automation/test_modulation_engine.cpp` compares real time with offline renders for all of this: both
executors, several block sizes, through the bridge, from a seek and across loops.

### When an edit takes or copies a route

A route lives as long as its two ends. When an edit removes one, or makes it unfit (a modulated send becomes a MIDI
send), the route goes too, and `modulation.removed` says which and why.

**A copy keeps its routes**: the same sources, parameters and depths, on the copy's own FX. It hears them at its new
place in the song. That is so for every command that copies a take, a track or an FX. `fx.copy` brings the envelopes
and the key routes into the FX as well, unless `automation: false` asks for the plug-in alone. The exceptions:

- A route that cannot be copied is left out with `modulation.not_copied`; the rest of the copy goes ahead.
- A copy that would pass the limit is refused whole (`modulation.limit`). A recording is not: it leaves the routes out,
  because a take must never be lost.
- `fx.copy` leaves out, with `fx.not_copied`, a key that would loop or that an input chain has no place for, and the
  envelopes of a clip's FX, whose positions count from the clip's start.

| `reason` of a warning | what happened |
| --- | --- |
| `source_removed`, `target_removed` | the edit removed that end |
| `source_unfit`, `target_unfit` | the end is still there but no longer fits |
| `source` | the Mod Out does not exist where the copy went, as after a paste from an older version |
| `cycle` | the copy would feed the rack it listens to |
| `limit` | a recording passed the limit |

**A move keeps every route** or is refused. **A join needs equal routes**: `item.heal` refuses pieces whose routes
differ, and `take.comp` leaves them apart.

A route into a frozen track belongs to the print and cannot be edited. Its source lies outside, and can be removed.

**A bake prints the modulation it replaces.** `item.consolidate` and `item.mix-to-track` render first and commit later.
They remember a fingerprint of all that the render read, also on other tracks, and refuse to commit when any of it has
changed (`item.consolidate_stale`, `item.mix_stale`). A source that runs free starts its phase at the bake's start.

### Loops

A rack must not hear what it modulates. The check walks four kinds of edges: a parent send, a route, a Notes module that
hears the sends into its track, and a modulation route.

**An edit that would close a loop is refused at the argument that does it**, with a hint for that argument, and never
mended by dropping a route, since that would change the sound. `kCycleRows` in `host/engine/src/automation/cycle_refusals.cpp`
has a row for every such argument.

- When several arguments are at fault, the first one whose change would break the loop is named.
- A loop that would exist without the modulation is answered as `route.cycle`.
- **A new kind of edge needs its rows**, and a test fails until it has them. It cannot notice an edge of an old kind made
  in a new way: those rows must be added by hand.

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
