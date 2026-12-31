# The engine: from a session to sound

How a version of the project becomes a *plan* that audio threads can run, what a plan promises, and how it is
edited while it plays. The other specs of `host/engine` build on this one: [who runs a plan](realtime.md),
[what moves its parameters](automation.md), [the launcher](launcher.md), [the playrate](playrate.md),
[plug-ins](session-plugins.md), [rendering](render.md), [racks](rack.md).

| Part | Where |
| --- | --- |
| the plan, by subject | `host/engine/src/playback/plan.h`, `plan_signal.h`, `plan_clips.h`, `plan_automation.h`, `plan_mix.h` |
| compiling a session | `host/engine/src/playback/plan_compile.cpp`, `plan_notes.cpp`, `plan_modulation.cpp`, `host/engine/src/launcher/clip_player.cpp` |
| latencies, buffers, starting plug-ins | `host/engine/src/playback/plan_prepare.cpp`, `buffer_pool.cpp` |
| running one block of a node | `host/engine/src/playback/plan_process.cpp`, `plan_stage.cpp`, `plan_events.cpp`, `plan_takes.cpp` |
| faders, pans and console stages | `host/engine/src/playback/strip.h`, `pan.h` |
| what goes on in the next plan, and carrying its state there | `host/engine/src/playback/plan_match.cpp`, `plan.cpp`, `route_change.cpp` |
| edits without a new plan | `host/engine/src/playback/mix_runtime.cpp` |
| plug-in instances | `host/engine/src/plugins/instance_pool.cpp` |

## What a plan is

A plan is compiled on the main thread from one version of the session, for one sample rate and one largest
block. It owns or leases everything it plays, and its graph never changes afterwards. An executor changes only
the running state in it, and only of the nodes it runs.

- **The audio path finds everything ready**: buffers, cursors, room for events and for the voices that can
  overlap. A block that needs more than was reserved drops and counts, and never allocates.
- **The same session gives the same plan.** `dumpPlan` (`host/engine/tests/playback/plan_dump.h`) writes out every
  field. A field that is added doesn't compile there until someone says whether it belongs to the plan or to
  its running state. Tests compile each plan twice and compare.
- **A plan must be playable, so a compile either succeeds or changes nothing.** What can't be played as asked,
  but can be left out, is a warning: a missing plug-in passes its input through, with the latency it is known
  to have.

## The graph

Each strip and each rack is a node. A node runs when its sources have run.

| strip | order of its stages |
| --- | --- |
| channel | inputs and live input → items → effects → mono, polarity → pan, fader, mute → console encode |
| buss | sum → console decode → effects → mono, polarity → pan, fader, mute → console encode |
| master | sum → console decode → effects → mono, polarity → gain, balance → its own items |

Taps are taken before the effects, before the fader and after everything. The first is what the first insert hears, so
it has the items, monitored input and what plays into the strip, but on an instrument's track no sound.

**The invariants of a mix**, checked by an assertion when a plan is compiled in Debug builds and by the fuzz
test of strips:

- Into a buss or a master goes only encoded signal, and it is only summed, mapped to channels and delayed on
  its way ([ADR-0019](../decisions/0019-console9-strips.md), the curves in
  [`libs/console`](../../libs/console/README.md)). A send that can't share its source's encoded output has an
  encoder of its own. Mono and polarity never sit between an encode and a decode.
- A send from a rack is linear. It is added after the decode of the strip it goes to.
- A node adds its inputs in a fixed order (by source, then by edge) after all of them exist. Nothing is ever
  accumulated from two threads.
- A fader, a pan or a mute that changes ramps over 10 ms. One that doesn't is a constant for the block. Both
  paths give the same samples.

**An item** plays through its take's effects and envelopes, then its fades. A looping take wraps its offset,
and MIDI notes held across a loop or the item's start are struck there and end where they should
(`model::SourceBeatMapping`, which the pictures of takes use too), and so are
[its controllers](midi.md#the-edges-of-an-item). Notes and controllers past the source's length aren't part of the
loop. Its effects start afresh each time the song comes to it, at the very frame at which the item begins in what
they hear, with the wet level and bypass that their envelopes have where the item starts.

**A stage** runs one plug-in with dry and wet, bypass, pins and oversampling.

- The wet level mixes the plug-in's output with its delayed input. Bypass fades from that mix to what each
  channel it writes to has without the plug-in, which crossed pins can make another signal. They are two fades,
  with an envelope or without (`StageLevels`), so an envelope that comes or goes is not heard by itself.
- Bypass keeps the latency. The plug-in goes on until it has faded out. One that is switched on again fades in once
  its latency is full of what is heard now.
- A mono plug-in hears `(L + R) / 2` and is copied to both sides. Of a wider one the first two channels are
  the pair, and a warning says how many of the others nothing connects.
- A *parallel* stage forms a group with the one before it. All of a group hear the same input, on every channel
  of the strip, the take or the input, their key pins too. On each channel that its output pins name a stage
  adds what it would have left there by itself, so its wet level and its bypass mean what they mean alone. A
  channel that no stage of the group writes passes once. All channels leave the group at the time of the slowest.
- Oversampling runs every channel the plug-in is given through the same filters: its input, its key and all its
  outputs. It has its own latency, padded so that the whole stage delays by whole samples.

## Latency compensation

What is known in advance is read *earlier*, instead of delaying everything else
([ADR-0051](../decisions/0051-read-ahead-latency-compensation.md)).

`solveLatencies` first goes forward and finds when each node's signal can arrive. Then it goes back from the
masters and gives each node its **shift** `S`: how far the node's own clock stands behind the engine's
position. For an edge from `u`, tapped `a` samples into its chain, to a point `b` samples into the chain
of `v`:

- `S(u)` is the smallest of `S(v) + b − a` over all its edges;
- the edge delays by what is left, `S(v) + b − S(u) − a`, which is never negative.

What follows from it:

- **Everything in a node uses the node's shift**: items, notes, envelopes, launches and the transport that a
  plug-in sees. Each stage adds the latency of those before it. A take's effects run ahead of their track by
  their own latency.
- **Live input isn't delayed** for the sake of other tracks. It meets only the latency of its own way.
- **All masters share one latency**, the largest, and reach the device together. Each starts at its own shift.
- **Arming or monitoring a track changes no shift**, only who runs it.
- The schedule doesn't depend on how far the renderer is ahead. A latency longer than that needs nothing
  special.
- **A pass of the loop begins in each node, and in each effect, where it gets there itself.** The transport is
  back at the loop's start while what stands behind it still plays the end of the pass before (`LoopFold`; under
  a playrate the song's clock). So every pass is heard to its last frame, however long a track waits for
  others, even in a loop shorter than that. Ahead or behind, a plug-in is told the place of what it hears, and its
  envelopes, the fader and the sends after it are read there. A block ends where one of them begins a pass
  (`untilPasses`), so none has to be told of two.
- Around the loop's end, a take that runs ahead reaches the end early. It ends its notes and takes those of
  the loop's start there, and its effects follow their envelopes from there, so all of it is heard on time in
  every pass. A take that is late by several passes runs as many passes ahead.
- **A take's effects catch up.** Where the song starts amid an item, or an edit moves the item, they hear at once
  what they would have heard by then, and what they play to it is dropped (`catchUp` in `plan_takes.cpp`). So the
  item sounds from the first frame, as it does without the latency. Where an edit changes one effect of a take that
  plays, each of the others goes on where it was if it can (`enterTakeChain`): it hears again only what one behind it
  needs once more, and keeps its state. The device's callback catches up with 2048 frames
  (`Plan::kCallbackCatchesUp`), all takes together, those first that would be silent longest (`shareCatchUp`). A take
  that finds no room there, or whose converter keeps the pitch, fades in when its sound arrives.

An effect set to `pdc: ignore` is left out of the solve and really is late. Input effects are outside it; the
recorder removes their latency from the file.

**When a latency changes while playing**, the plug-in is taken out of both executors by one plan, restarted
with its state kept, and put back by the next, which has the new schedule. One that someone is heard through
doesn't wait for plans, which the callback takes only once what is rendered ahead has played: the callback fades
it out, lets go of it and takes it again when it has restarted (`Engine::Impl::leaveLive`). It is off for some
milliseconds.

## Notes

`plan_notes.cpp` compiles the notes of items and clips into timed events and gives every sounding note a
*source*: the address of the note in the project. By it, an executor knows a held voice again in the next
plan.

- **A gain on MIDI is on the velocities**, by 10^(dB/20), from 1 to 127 (`model::noteStrength`). At −∞ no note is
  struck. A take with an instrument of its own has the gain on what that instrument plays, and only its sends
  hear softer notes.
- An event in one block is ordered by time; at the same sample, note-offs come before note-ons.
- A running id is given to each strike. Its note-off, expressions and
  [turns](../decisions/0133-playing-a-turn.md) carry that id.
- **An edit doesn't cut a note that is still there.** Voices are matched by source; among notes at the same
  address, first by equal content, then by length. A note whose length changed ends at the new end. One that
  is gone ends at once.
- **Only repetition is bounded.** The repeats of a track's looping items may add 4,000,000 events
  (`kMaxRepeatedMidiEvents`); an edit that asks for more is refused with `midi.budget`. What a source holds once
  and takes that are not heard don't count, so a recording is never refused for its length.
- **Turns** (offsets of a parameter within one note) are resolved to the instrument's parameter at compile.
  They are sent with the strike, last through its release and are added to the knob, so automation stays
  audible. Live keys and MIDI sends carry none. One that finds no matching parameter is a warning and stays in
  the project. A strike and its turns fit into one block's events together or not at all.

## Editing a running plan

`Engine::load` gets a new version of the session. It either changes the running plan or makes a new one
([ADR-0060](../decisions/0060-live-edits.md)).

| kind of edit | what happens | heard |
| --- | --- | --- |
| names, colours, markers, notes, layout | nothing | – |
| levels, pans, mute, solo, wet, bypass, VCAs, depth of a modulation, a rack's knobs | a new bank of values (`MixSlots`) | in the next block of each executor, as a ramp |
| an effect's patch | given to the plug-in | in its next block |
| the scalar playrate | [a queue for each timeline](playrate.md#moving-it-while-playing) | as a glide |
| everything else | a new plan | behind what has been rendered ahead |

**The test is conservative.** `classify` takes the old object, copies the fields it knows onto it, and
compares the whole with the new one. A field or a kind of object that is added to the model later compiles
until someone adds it there. An edit of two kinds compiles, so that both halves are heard together. Only what
nobody hears may accompany any other.

An edit that would be right but not *equal* also compiles:

- a value that the callback and the renderer both read, since they would apply it at different moments;
- the patch of a plug-in that is automated or modulated, or that answers with a new latency, ports or
  parameters;
- keys and chords, when something [follows](launcher.md#following-the-harmony) them.

**A bank is read whole or not at all.** There are four. The main thread writes one that nobody reads and
publishes its number and version as one word. An executor pins it, looks at the word again, and copies it only
if it is still the same; otherwise it keeps the values it has until the next block.

What is heard is what a compiled plan would have played from the same block. `test_mix_edits.cpp` and
`test_patch_edits.cpp` compare them.

## From one plan to the next

A new plan is compiled beside the running one, which goes on playing.

**Taken from the old one while compiling:** plug-in instances, audio held or read from the disk, and the memory of plans that
nobody runs any more. Recycled buffers are cleared, so their history can't be heard. An instance stays as long
as the effect's plug-in and isolation are the same.

**What of the new plan is what of the old** is found once in each [adoption](realtime.md#taking-over-a-plan), before
anything is carried (`matchPlans`), and every step reads it from the part itself (`Node::was`, `Edge::was`,
`Stage::was`): a track by its id, a plug-in by its instance, an audio signal by its source, its route and its tap, a MIDI
send by its ends as well. It also says how each goes on: as it was, or with a step to take off, and whether a plug-in
still holds what is on its way through it or has started again. Every plan is indexed by these keys as it is compiled
(`indexForCarry`), so the match goes through both once, however many tracks, takes, plug-ins and routes there are.

**Taken over by the executor:** what a strip, a send, an effect and a take's chain came to while they ran goes over
as one piece each (`NodeRunning`, `EdgeRunning` or `SendRunning`, `StageRunning`, `TakeRunning`), so state that is
added there goes along by itself. That and what has to be adapted are

- ramps of faders, wet levels, bypasses and console stages, and what a knob or an envelope sent last;
- held notes and voices, by source;
- histories of delays. What waits in a compensation delay whose length changed arrives when the new length says.
  A plug-in's own delays start empty then;
- converters of the playrate, and what the launcher plays;
- the controllers its song held there, so that those the edit has changed [follow it](midi.md#starting-in-the-middle).

So an edit elsewhere in the project is not heard at all. A new instrument is told
[what its track holds there](midi.md#joining).

**A sound that takes another way makes no click.** Tracks, sends, keys, racks, effects and a master's outputs
come and go while they play. Each edge, each place in a chain and each master keeps the last sample it had. What
the new plan lacks fades out from there, over 3 ms, where it was mixed in; what it adds or makes different has the
step to its first sample taken off, over the same time (`carryInEdges`, `carryChainSteps`, `carryOutputs`,
`carryRackOuts`). Inside a rack a plug-in that starts again has that at its own outputs, and so has a lane of an Align
module that waits longer or shorter from then on. Nothing of the old plan runs on for it. A signal that is as it was stays so to the bit: a silent track, or an effect that
changes nothing, comes and goes unheard. A start, a seek and an offline render have none of this.

**A level that someone sets glides there in 10 ms**, also while an envelope or a modulation plays on the same strip or
send: by its control, by the points of its envelope, by a VCA, or by the depth of what modulates it (`LevelMark`). The
key of an effect takes 3 ms. What the song has drawn is followed to the sample, and an edit elsewhere on the curve
isn't heard.

**An effect with latency moves the song.** Everything is heard later by it from then on, or earlier. A track whose
items are read ahead repeats that much of the song, or skips it. What goes through a delay that is longer now, and
the new effect itself, if it isn't a take's, is silent until that has filled; a shorter one skips what it no longer
holds. The seams fade as above.

**Whether audio reads on is decided once** (`decideReads` in `playback/reads_on.h`), before anything is taken over: for
each item, each one with effects of its own and each of these effects, the launched clip, also that of the track that a
rack's Notes module follows, a frozen track's print, and the converters behind them. It is asked at the playhead: an
item that loops and one that doesn't have the same audio until the file ends. What takes over converters, effects and
launches goes by that. All that is left to do there is to find the clip of each launch that is still on its way, and to
drop one whose clip is gone.

**Audio items change without a click.** Where an item, a take or a launched clip that sounds at the playhead is
gone, new or another in the new plan, the step this leaves in the track is taken off over 3 ms, before the effects
(`smoothItemChanges`). One that goes on with the same frame of the same audio at the same level is not touched,
whatever became of it: split, comped, or undone. Notes that lose their item get their note-offs.

**An instance is pruned** when no session and no plan needs it any more. An effect whose plug-in was exchanged
ends its old instance when the project changes, also while the engine is stopped. What a plug-in hasn't
reported [is kept](session-plugins.md#state-it-changes-by-itself). An effect of an inactive take that can't say
what it holds stays loaded.

**A seeded soak test** (`engine-plan-soak.tests`) edits while a paced device plays in both executors. After
each settled edit it compares a window with a fresh render, bit for bit, and it checks that plans, instances
and modules are given back. Its switches are in [the fuzz README](../../tests/fuzz/README.md).

## Time

The plan carries the project's tempo map, from beats to samples. Positions are whole samples; beats are
derived from them at each block and never added up. Conversions stop at the limits of their types instead of
overflowing. A block that would cross the loop's end is split there.

At a sample rate other than the project's, the engine compiles for the device's: positions are kept in
seconds, media is resampled and plug-ins run at that rate. Renders use the project's.
