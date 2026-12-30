# Plug-ins in a session

What the engine does with the plug-ins of a project: where they run, what happens when one fails, and how what
a plug-in does by itself reaches the project. How a plug-in is loaded and called is in
[plug-in hosting](plugin-hosting.md), how its place in a chain sounds in [engine](engine.md#the-graph).

| part | where |
|---|---|
| the instances | `host/engine/include/supple/engine/instance_pool.h` |
| a plug-in's block, with everything around it | `host/engine/src/playback/plan_stage.cpp` |
| what plug-ins report from the audio path | `host/engine/src/plugins/plugin_output_queue.h`, then `host/engine/src/app/plugin_edits.cpp` |
| overrides for one run | `host/engine/include/supple/engine/load_overrides.h` |
| patches and presets | `host/engine/src/plugins/fx_preset_commands.cpp`, `host/engine/src/plugins/fx_value_commands.cpp` |

`InstancePool` makes an instance the first time a plan needs it and keeps it while the fx names the same
plug-in and isolation. Renders and probes have pools of their own, so they never disturb what plays.

## Where a plug-in runs

An fx says `in_process`, `shared_bridge` (one for all that say so), `dedicated`, or `inherit`. Inherited, our
own plug-ins run in process and others as the app's preference says. This is settled when the instance is
made, so changing the preference reloads nothing. In a render or a probe an inherited one runs in process.
Where it runs doesn't change the output.

A bridged plug-in is [waited for](plugin-hosting.md#waiting-for-it) where it plays. The renderer and offline
renders wait as long as the background deadlines allow. The callback waits until its cycle's deadline: its
start plus the longer of its period and `EngineOptions::liveBridgeDeadlineMs`. No latency is added.

`engine.status` counts cycles with a late call in `bridge_late`, and says in `bridge_timing` whether a cycle
that ran too long waited for a late bridge, for a slow one, or spent its time elsewhere.

## Loading one differently for this run

`plugin.override` protects a run from a plug-in, by format and id, whatever the project says. A person or an
agent sets it, never Steppe by itself, usually because of a [crash report](diagnostics.md#safe-loading). It is
forgotten at the end of the run and never saved: a project saved meanwhile is byte for byte the one saved
without it.

- **`disable`** goes the way of a plug-in that is not installed: an effect passes audio on, an instrument is
  silent, the project keeps the fx, and a render equals one without the plug-in. What would load it answers
  `plugin.disabled`.
- **`bridge`** gives every instance a bridge of its own, before anything the fx says. It is refused for our own
  plug-ins, whose faults are ours to fix, and when there is no bridge: falling back to this process is wrong
  for a safety measure.
- Every pool gets a copy of the overrides when it is made, on the main thread, so no worker reads the app's.
  Every probe follows them too. A probe is then a process, so fx of one plug-in share one.
- Changing an override replaces the running instances. Their settings go along, and held notes end.

**Trying one before adding it.** `plugin.describe` makes a temporary instance and throws it away. It follows
the overrides, and touches no running instance and no saved state. `plugin.scan` with `wait: false` scans in a
job, one bridge for each module, ours too, since a worker may not load plug-in code. A second request returns
the scan that is running.

## When it isn't called

- **Bypassed and faded out.** It is still called while events or a flush wait, so note-offs and parameters
  reach it.
- **Asleep.** With `auto_bypass_on_silence`, a CLAP plug-in rests while its input and key are exactly zero, once
  its answer to a block allows it: `SLEEP` at once, `CONTINUE_IF_NOT_QUIET` when its output was below -120 dBFS for a
  second, `TAIL` when its tail is over. For the last two its latency has to have run and no key may be down or held by
  a pedal, and one that puts out notes only is never taken for quiet. An event, a waiting parameter, the first
  sample that isn't zero, the start or stop of the song, a jump in it, the turn of its loop, another tempo or meter, or
  its own `request_process` wakes it.
  An oscillator of its own stands still while it rests, so when it does is the same in every executor and at every
  block size. It falls asleep only at multiples of 1024 frames of the song, once it has neither heard nor played
  anything for as long, and wakes at the very frame at which something comes. Its calls end there and behind the last
  frame at which it hears something (`processOrRest` in `host/engine/src/playback/plan_stage.cpp`). That is as exact
  as its own answer: one that depends on how long its calls are can still differ by a multiple. On a take it starts over
  with the frame at which the item or the clip begins in what it hears, wherever that is in a block (`ItemRun` in
  `host/engine/src/playback/plan_takes.cpp`), so its oscillators are the same there as well.
  What it plays meanwhile is silence, mixed like its sound (`host/engine/tests/plugins/test_resting_plugins.cpp`). The
  [stock plug-ins](stock-plugins.md#what-all-of-them-promise) answer `SLEEP`; VST3 has no such answer.
- **Restarting.** One plan leaves it out and the next has it back, or the callback lets go of it for a moment
  ([engine](engine.md#latency-compensation)).

A stopped transport is no reason: plug-ins run on, at a position that stands still
([ADR-0014](../decisions/0014-recording-and-live-nodes.md)).

## When it fails

**What a plug-in hears is always finite.** Samples that aren't numbers are zeroed before each stage, in the
main pair, the key and the pins, and so are sums too large for a float after resampling and mixing. That is
counted once for a run of such blocks and never blamed on the plug-in.

| what happened | the audio | afterwards |
|---|---|---|
| late, or its bridge busy | dry, delayed as before; an instrument is silent | the wet level ramps up once it answers |
| its process reports an error, or its output isn't finite | the same | the instance is quarantined |
| its bridge died, or it can't be activated again | the same | the instance has failed |

- What it held on the chain's MIDI bus ends each time, and the controllers it moved are reset
  ([ADR-0081](../decisions/0081-waiting-for-bridged-plugins.md)).
- **A quarantine is for one instance.** Others in the same bridge play on. The executor that owns it stops it
  right after the block, without a new plan, and the main thread deactivates it.
- **Only a person brings it back**: `fx.restart`, another plug-in, or another isolation. Edits, undo and new
  plans leave it alone and keep its latency. Queries answer with the failure instead of calling it.
- `fx.failed` says why, once for each failure, with the `incident` of its
  [report](diagnostics.md#plug-in-bridges) if a bridge crashed. `engine.status` lists all of them in
  `failed_errors`. The last state the project knows stays in the project.
- **An offline render fails instead**, with the plug-in's error ([render](render.md#the-pass)).

`host/engine/tests/realtime/test_realtime_plugins.cpp` and `host/engine/tests/realtime/test_realtime_bridge.cpp` prove these.

## Edits made in its own editor

A plug-in reports parameter changes and gestures from its audio call. The executors put them into a queue each,
and `PluginEdits::service()` turns them into edits.

- **A gesture is one step to undo.** Values update it, its end commits it. A value without a gesture is a step
  of its own. The step is named as `fx.param.set` in the log, but nothing is sent back to the plug-in, which
  already has the value.
- **What was rendered ahead waits until it is heard**, so that recorded automation lands where the hand was.
  The main thread asks to be woken at that frame (`Engine::armOutputWake`), then looks once more, so the frame
  can't pass unseen.
- **An edit of something else takes nothing from the hand.** What was turned or let go under the plan before it is
  heard all the same, and counts. If the edit gave the parameter itself another value, that is the later one: it
  stays, and only the lane gets what was played up to there.
- **A merge that renumbers an effect takes it out of nobody's hand**: the gesture goes on under the new number, and so
  does what was turned but is not heard yet.
- **Reports from before a jump are dropped**, and so are those that an edit has overtaken. A VST3 doesn't announce
  that such a turn changed its state, so its state is read instead, and the turn arrives as a step for the state.
- **Read-only parameters never enter the project**: meters and displays are not edits. Neither do values for
  single notes.
- **Lost reports are made up for by looking.** The queues are bounded. When one overflows, open gestures of the
  fx concerned end and its current values are read; missing points of automation are not invented.
- **Without an engine a plug-in still takes over what was set.** Many do so only while they process. One
  whose editor is open, or that asks to process, is given a few milliseconds of silence on the main thread
  (`Instance::settleEdits()`), ten times a second at most, and once more before its editor closes, before a
  save, and before an edit of its settings, which is later than what the plug-in still had to say. An editor also
  opens when no audio device ever ran.
- A plain plug-in's state is one block of bytes. Two parameters dragged together, as on an XY pad, share it, so
  the step for the first has the second's value of that moment.

How this becomes automation is in [automation](automation.md).

## State it changes by itself

A plug-in that marks its state as changed gets a step "Plug-in state". Some never say so (samplers with files
loaded in their editor), so what a plug-in holds is compared too, each time someone turns away from its editor
or closes it. A difference is the same step, and undo and redo reach the plug-in whose editor is open, with or
without an audio device. Neither is a step

- while automation that has played since, a modulation or a rack's cable moves the effect: that is nobody's edit,
- when the plug-in answers something else each time it is asked.

**A save is no edit.** It asks every running plug-in as well, so nothing of this is missing in the file, and an autosave
has it too. What it finds goes into the file alone (`PluginEdits::unsaid()`, `model::withHeld()`): there is no step, and
what was undone can still be redone. Only what someone changed in an editor that is open now becomes its step first. With
something to redo that waits until they turn away, and the file has it already. A plug-in that can't answer keeps what
the save before found, and the save names it in `warnings` (`fx.state`).

It is asked too when its instance goes or gets another state: the effect is removed, frozen or on a take that is no
longer active, runs somewhere else, or is given a preset. The pool keeps what the project doesn't have, together with
the state the project had for it. Undo, redo, the active take and a new instance bring back the kept one with that
state (`host/engine/tests/plugins/test_kept_settings.cpp`). An edit that gives the effect a state, as a preset does,
means that state, and what was kept with it goes. What only undo can ask for is bounded at 256 MiB, and the oldest
goes first. `fx.restart` is the way back to what the project has.

**When it changes its parameters** (a rescan), a new plan looks them up again. One that is gone or read-only
gets no more automation, with a warning; the envelope stays. If only values changed, a plan is needed only for
an fx with envelopes, because a plan holds no values of its own
([ADR-0060](../decisions/0060-live-edits.md)). A plug-in can also ask that automation of a parameter
stops: it does until the next rescan or load.

**A parameter is back at its own value once nothing automates it**: its envelope or the cable into it was deleted,
switched off or undone. A plug-in itself keeps the last value it was sent, so the pool remembers the own one: where the
plug-in stood before the first envelope came, or what a hand moved it to since. The first plan without the envelope sends
it at its first frame. Giving it back is nobody's edit and makes no step, so redo is still there.

A state that is read meanwhile has the envelope's value in it, and only the plug-in could change that. So the project
keeps the own values beside it: `params` has them, and `displaced` says for which parameters the state is wrong. Whoever
loads the state, to play, to render or to set another parameter, sets these after it. Every place that keeps a state
takes both from the pool at once (`InstancePool::currentState()`). A chain, a template and a preset are files for
somewhere else, where nothing automates the plug-in: a second instance makes a state of the two for them
(`detail::settleState()`). Where it can't, a preset gets the values of the moment, and `fx.preset.save` warns.
`host/engine/tests/plugins/test_own_values.cpp` proves these.

## Patches and presets

A plug-in with [semantic parameters](semantic-params-extension.md) is saved as a patch that a person can read,
any other as its opaque state. A patch is always checked by the plug-in before the project takes it, on a
separate instance if the live one can't.

Presets of an fx are its factory patches, which are read-only, and the user's, one file each in a folder for
its id (`AppOptions::presetDir`), in the [sandbox's format](sandbox.md#presets). Loading one is one step to
undo, which moves [a lane with one point](automation.md#envelopes) too; saving takes what the running instance
has now and makes none. A file that can't be read is left out with a warning. Wet, bypass and routing are not
part of a preset.

A plug-in of another maker has [presets of its own](plugin-hosting.md#presets) besides, in thousands for some.
They are searched when someone first asks for them, as a job, and kept until a rescan of the plug-ins or
`fx.preset.list {refresh}`. Who asks while a search runs gets its result too, each with their own filter; it stops once
nobody wants it any more. One loads on a separate instance, and the state it has then goes into the project,
which does not need the preset any more. Nor does its history: the step records the state's hash, or the patch, and
[a merge](session-model.md#merging) takes that. Its name may repeat, so `fx.preset.load` also takes the id from the list.
An edit is one step and can't wait for a job: `fx.preset.load` before any search searches in place.
