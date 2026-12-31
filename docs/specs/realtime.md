# Real-time execution

Which thread runs which part of a plan, how the transport and new plans reach those threads, and what the
callback adds to the mix. Why it works this way is in [ADR-0012](../decisions/0012-anticipative-processing.md)
(rendering ahead), [ADR-0024](../decisions/0024-live-multiprocessing.md) (live helpers),
[ADR-0107](../decisions/0107-executors.md) (executors) and
[ADR-0162](../decisions/0162-engine-behind-its-header.md) (how the engine is divided). The plan itself is in
[the engine spec](engine.md). The process's threads as a whole are in
[ARCHITECTURE.md](../../ARCHITECTURE.md#threads).

| Part | Where |
| --- | --- |
| the engine: its state by owner, start and stop, load, transport | `host/engine/src/playback/engine_impl.h`, `host/engine/src/realtime/realtime_start.cpp`, `realtime_load.cpp`, `realtime_transport.cpp` |
| the device's cycle | `host/engine/src/realtime/realtime_callback.cpp` |
| the renderer's loop | `host/engine/src/realtime/realtime_renderer.cpp` |
| the song's loop changed while it plays | `host/engine/src/realtime/realtime_loop.cpp` |
| adopting a plan, leaving an epoch, starting and stopping | `host/engine/src/realtime/realtime_adoption.cpp` |
| names for executors and their sets | `host/engine/src/playback/executors.h` |
| the two pools of helpers | `host/engine/src/playback/workers.cpp`, `host/engine/src/realtime/live_workers.cpp` |
| cuts, metronome, auditions, meters | `host/engine/src/realtime/device_smoothing.h`, `host/engine/src/playback/metronome.cpp`, `host/engine/src/devices/audition_output.cpp`, `host/engine/src/playback/meters.cpp` |
| process-wide controls: memory lock, idle latency, huge pages | `host/engine/src/app/runtime_protection.cpp` |

## The promise

**The device hears what an offline render of the same plan gives, bit for bit**, whatever the block size, the
number of threads, the executor, and whether a plug-in runs in a bridge. It holds from a play start or a seek,
through [changes of the loop](#a-loop-changed-while-the-song-plays), until something enters that a render
doesn't have: live input, a missed deadline, an edit, or a plug-in whose output depends on its block size. It is
not promised for a render that asks its plug-ins for [their quality for files](render.md#the-pass).
`host/engine/tests/realtime/test_realtime_mix.cpp` proves it, and `engine-plan-soak.tests` goes on proving it
while seeded edits run, on [random songs](../../tests/fuzz/README.md#random-songs) too.

**The audio path never waits and never touches what it doesn't own.** Its entry points are `SUPPLE_RT` and the
tests run them under RealtimeSanitizer. Two system calls are sanctioned: waking a sleeping thread, and the
bounded wait for a bridged plug-in on a live track. Offline renders run the same functions and may also wait for
[the disk](../decisions/0163-audio-from-the-disk.md).

## Executors

An executor is a thread, or a set of threads, that runs nodes of a plan. There are three:

| `Executor` | runs | on | when |
| --- | --- | --- | --- |
| `Callback` | every node | the device's thread and the live helpers | rendering ahead is off |
| `Renderer` | the *rendered* nodes, up to 200 ms ahead | its own thread and the background pool | rendering ahead is on |
| `Live` | the *live* nodes | the device's thread and the live helpers | rendering ahead is on |

**A node is live** when it hears a monitored input or an armed audio input, and so is everything after it: the
busses it feeds, its sends, the master. MIDI, auxiliary and modulation links pull their *source* into the live
part as well, because only main signals cross between the two. Everything else is rendered ahead. While the
transport runs, a node that is no longer live stays with the callback until it stops.

**What crosses.** If nothing is live, the renderer's master goes to the callback through one ring that carries
every output channel. Otherwise each edge from a rendered node to a live one has a ring of its own, and the
live part sums them where the node would have been.

**One thread at a time owns a node and its plug-ins.** A plug-in's instance and a rack's modules carry a tag
of their owner. An executor claims those that are free as it adopts a plan and releases those the new plan
doesn't have. It never waits for one: a stage whose plug-in another executor still holds passes its input
through, and a rack plays silence, until the next block's attempt. Only where the song starts does the renderer wait
for the live region's next cycle to let go of what an edit has just given it: it would be 200 ms ahead by then.

### State has one owner

Every member of `Engine::Impl` sits in the group of the thread that may touch it:

- `start_`: written before the device runs, only read after that;
- `control_`: the main thread's;
- `exec_[…]` and `callback_`: the thread of that executor;
- `shared_`: exchanges between threads, one struct per protocol, which names who writes and who reads.

A subject with an exchange of its own (the launch queue, the audition, the metronome, what plug-ins send out)
is a class that holds both of its sides. In Debug builds the accessors stop the program when another thread
comes by (`SUPPLE_ENGINE_OWNER_CHECKS`).

**An engine runs once.** `start()` can't be called a second time; a restart makes a new engine. Everything
that outlives it is passed in: the instance pool, the media cache, the backend.

## Transport

The main thread publishes *one snapshot*: the epoch, the position asked for, the loop, whether to play and the
count-in. It is read as a whole or not at all. The callback reads it once, at the start of a cycle; if a write
is under way it goes on with the last one. A request is never lost, only replaced by a later one.

**An epoch is a stretch of uninterrupted running.** A seek and a pause each begin another. Positions that
threads exchange are `{epoch, stream frame}`: frames counted from the epoch's start, which the loop doesn't
fold. Whatever carries an older epoch is stale and is dropped.

**Leaving an epoch** (`leaveEpoch`) is the same work in every executor:

1. establish where the epoch's hearing ended. The callback knows; the renderer waits for it, with a limit;
2. take back the launches nobody heard ([the launcher](launcher.md#heard-or-not));
3. locate the nodes at the new position and reset the plug-ins, once;
4. publish that the epoch has been entered.

The renderer and the in-callback executor do it in this order. The live part publishes at once and finds its place
later (`placeLive`): where the epoch starts is the renderer's to say, and the renderer waits for the callback to have
left the old one. But what the cut ends in the live part ends as it leaves, so a plan that comes before it has its place
is a plan like any other. At its place the nodes are located once more, and what has sounded since then rings on.

**A plan of another tempo comes with an epoch** where the song goes on at the beat it had reached
([time](session-model.md#time)), because that is another sample. So the plan, the position and the loop arrive as one:
the plan carries the seek it belongs to (`Plan::seekSequence`), and no executor takes it under an older transport. Nor
does any of the epoch play with the plan before it: the renderer hands over the plan and then publishes the epoch, and
the callback reads them the other way round. Under a playrate, every seek comes with a plan of its own in the same way.
What was launched moves with it ([the anchor](launcher.md#what-a-track-plays)), and where only that moves, the song is
relocated to where it is (`Engine::loadOnBeats`). Where the song stays at its seconds, the plan is taken over like any
other. The first executor to do so notes the song's sample (`LaunchRetime::take`), and all of them, the main thread
too, move what is launched by the beats that the song is further on there.

A relocated plan is in the state in which an offline render from that position begins: cursors placed, voices
and delays empty, plug-ins reset, racks restarted. Only the strips and racks someone is heard through
[play on](#cuts-and-monitoring). A wrap at the loop's end is not a relocation. It ends held notes and moves the
cursors, and nothing else, in each node [where the node gets there](engine.md#latency-compensation). After both, each
stream of notes begins [in the middle](midi.md#starting-in-the-middle).

**Starting** waits until the renderer has a whole render block of the new epoch, and at least the callback's
own cycle and the device's period, or until a ring is full. Meanwhile the callback plays silence and time
stands still, so a start never begins with a gap. If the renderer falls behind later, the callback plays
silence, counts an anticipation miss for every cycle, and waits until as much is ready again, for a limited
time: on a full ring, waiting longer would be a deadlock. If [the disk](disk-audio.md#when-the-disk-is-late) is
what it waits for, the miss is counted there.

**Stopping the engine.** The backend promises one last callback of zero frames. In it, on the audio thread,
the engine stops its live plug-ins; the renderer stops its own as it ends. After both have been joined,
`stop()` stops whatever still runs, so that no plug-in is left processing without an owner. The pool keeps
the plug-ins and rack modules, and the next engine begins in silence: it resets them with its first plan.

### A loop changed while the song plays

**It isn't heard.** The song goes on in the same epoch, with its tails, held notes and live input, and wraps as
if the loop had been there from the start. `host/engine/tests/realtime/test_realtime_loop.cpp` compares the two
bit for bit. This needs one thing: no executor may have got past an end of the old or the new loop yet, since
only there do they differ.

1. The main thread looks for an end between the position heard and the farthest one an executor can have read by
   the time it takes the change: the horizon, a render block and the callback's own, and as much more as a take's
   effects read ahead (`Plan::loopReach`). Without one it publishes the loop in the epoch that runs.
2. The renderer takes it between two blocks and tells the callback the frame. Up to there both loops play alike.
3. An executor that has got past an end all the same refuses the change and goes on under the old loop. So does
   one that would have to remember more than 64 different loops, for tracks that still play an earlier one
   (`LoopFold`).

**With an end in that window, or a refusal, the change begins an epoch**, which a listener can hear as a cut. The
song goes on where it was heard, so a new end just ahead still wraps exactly there, and no change is lost.

A launch that waits for a boundary past either end is placed again, as if the new loop had been there when it was
made. The song's count, a recording's runs and what clock and timecode outputs send follow from the wraps alone.

Two cases always begin an epoch: a playrate, or a master whose speed is followed, because their timelines are
prepared with the loop; and a [capture](launcher.md#capturing-a-performance) of launches, which has one loop.

## The device's cycle

1. Take the transport's snapshot. A count-in that still runs holds the transport for its part of the cycle.
2. Adopt a new plan, if there is one. Leave the epoch if the snapshot has another. Start or stop.
3. Take what was rendered ahead and run the live nodes, over the device's inputs, which the recorder gets too.
4. Write every opened output. Smooth a cut. Add the clicks.
5. Add the audition, then timecode.
6. Replace any NaN or infinity by zero, and count it. Publish meters and the position.

A callback longer than the plan's block is silence, counted and not an error of a plug-in. A device period
longer than that is split before it gets here. `engine.status.deadline` reports how close cycles come to their
limit, as a share of their own length.

**Outputs.** Every master with a hardware output plays into its channels; two masters on one channel add up.
All masters reach the device together ([latency compensation](engine.md#latency-compensation)). A master on a
channel the device doesn't have is skipped, with a warning.

### What goes on, and what begins afresh

A plan, a start or a cut (a stop, a seek) can come between any two frames. What becomes of a node there is decided
in one place, `becomes()` in `playback/continuity.h`, for every executor alike ([why](../decisions/0164-one-continuity-decision.md)):

| | goes on with all it holds | rings on | begins afresh |
| --- | --- | --- | --- |
| a new plan | what the executor ran, what it is handed, and what is new | | what another executor ran and doesn't hand over |
| a start | live nodes | | the others |
| a cut | | what someone has been heard through | the others |

*Rings on* means that the song's part ends and what sounds plays on. *Afresh* means that the node holds nothing any more, as
where an offline render begins, and that its plug-ins are reset. `cross()` carries that out for the executor's nodes. A
plug-in can also come to a node that goes on: whoever claims one that another executor left behind resets it
(`Instance::forgetsLeft`), and so does a chain that it comes to while it may hold another one's notes (`beginsToHear`).
**An edge between two nodes follows from its ends:** it goes on where both do. What comes
from a source that alone goes on has been playing and is heard at its end for the first time, so the step into it is taken off
(`beginEdge`). What comes from a source that alone begins afresh fades out from what it brought last (`breakEdge`).
What waits in its delay is what the source has played, and goes on or ends with that.
Where two boundaries fall on one frame they are crossed one after the other. A cut comes before the plans
that follow it, also where the callback has yet to learn where the song goes on.

### Cuts and monitoring

**Cuts don't click.** Where program audio stops or jumps (a stop, a seek, a gap), each output channel fades
from its last sample to silence in 3 ms, and what comes next fades in, from where it arrives: that is as many
frames after the start as the way there has latency. A loop's wrap and a new plan are not cuts. The input
someone plays is never shaped, because they would hear it. So on a channel that carries monitored input as
well, playback fades where it joins the input: every edge into a strip that input reaches, and that strip's
own items and clips. (A frozen track plays its print whatever comes in, so what it feeds fades as well.) A plan that no
longer plays that input waits for what ends there, those 3 ms and, while the song stands still, the latency of the way
to the output. If it starts meanwhile, what is still on its way fades there and then, and so it does in a strip that
input goes on reaching (`breakEdge`). Where the song jumps with that plan (under a playrate, or in another tempo), the
jump waits too, and the song stands until then. What has begun to fade in when a plan changes where that happens goes
on where it began (`CutTail::move`), because a plug-in in between still holds what has not risen yet. It also goes on
at the pace it had when the new plan makes the way there longer or shorter (`CutTail::late`). Another cut that comes
before it is over doesn't end it for what is still on its way (`CutTail::rest`). What a cut ends takes with it whatever
a new plan was still smoothing on that edge.

**What someone is heard through plays on.** A cut doesn't reset a strip or a rack that monitored input reaches
(`Node::heard`), because a reset would take the player's notes and the tails of their effects with it. There
the song's notes end with note-offs, the pedals, the bend and the pressure it moved go back to where the player
has them (`PlayerControls`), and effects and delays ring on, with what the song had put into them. What the song
still had on its way there in a delayed send doesn't arrive. Faders, pans, wet levels and bypasses glide to where
their envelopes have them at the new position. Such a strip therefore doesn't equal the render from the new
position until its tails have ended (`host/engine/tests/realtime/test_realtime_played.cpp` and
`test_realtime_played_racks.cpp`). Four rules more:

- **What keeps time with the song in such a rack begins again with it:** its clocks and sequencers, but not what
  was played into them ([a module's state](rack.md#a-modules-state)).
- **What nobody is heard through begins again only where the song goes on.** The renderer needs a while to get there. Such
  a strip in the callback stands still until then (`Plan::placing`), and what a frozen one plays that only notes go
  through reaches no other, or it would be heard twice.
- **What somebody is heard through only from the cut on begins afresh** (`Node::holds`): a track that is armed as the
  song jumps holds nothing yet but the song, and that has faded at the output. What rings on into such a strip through a new send
  fades in there.
- **What is recorded equals the render.** While a master or a rack's Out is being recorded, every strip and rack
  starts afresh and nothing fades. If a strip rang on before such a recording, it is reset once as the song starts.

A stop while the transport already stands resets the strips and racks as well, so that a tail or a note that
hangs can always be ended (the window's `transport.silence` does both stops). The step this leaves is taken off
over 3 ms, and nothing waits for it (`RestartTail`). Tests that compare a device's
output across a cut turn all of this off (`EngineOptions::smoothTransport`).

**Monitoring** goes on through a stop, a pause, a seek and a start. While the renderer still places the new
position, the live part runs its nodes as on a stopped transport. Input is delayed only by the plug-ins on its
own way out and never waits for the latency of other tracks. Input effects run whenever the channel is armed.

## Rendering ahead

The renderer keeps a *horizon* full: 200 ms by default, and at least two render blocks and one device period
plus a block. The horizon may grow while running, when the device's period does. The rings can't: they get
room for the largest one at the start.

Between blocks the renderer sleeps. It wakes for space in the ring, a new plan, a transport change, a plug-in
that asks to be processed, or a deadline. The long timeouts (half the horizon while playing, 1 s otherwise)
are insurance: a wake that was missed must cost time, never a hang. While the transport is stopped it runs a
block whenever one is due, so that tails and the plug-ins' displays go on.

**An edit is heard behind what was already rendered**, up to the horizon. What can reach a plan sooner is in
[Editing a running plan](engine.md#editing-a-running-plan).

**Going live in the middle of a song.** When a track is armed, its nodes move from the renderer to the
callback. The renderer renders up to the frame of the handoff, and offers the nodes' state there with the plan
(`Handover`): voices, held notes, delays and effect tails. The callback accepts it as a whole if it adopts the plan
exactly on that frame, in the same epoch, playing. In every other case the nodes begin afresh: a held note is cut, and nothing
hangs.

## Helpers

**A node is the unit of work**, and a node starts when its sources are done. A node adds its inputs in a fixed
order after all of them exist, so the number of threads can't change a sample. No more helpers are woken than
the graph has independent chains.

| | background pool | live pool |
| --- | --- | --- |
| helps | the renderer, and offline renders | the callback |
| without work | sleeps | spins while a job is open, sleeps between callbacks |
| size | the allowed CPUs less three | follows the measured load, `LiveDemand` |
| a late node | delays the renderer | makes the cycle late; it is waited for, never dropped |

The rules of the live pool, on which the plan's life depends:

- A helper raises `active` *before* it checks that the job is open and that it is among those asked for. Only
  after that may it read the job. The callback closes the job and then waits until `active` is zero. Both
  sides are sequentially consistent.
- Until then the callback doesn't publish outputs, adopt a plan or report a generation, so nothing that a
  helper can see is freed.
- Helpers take only the parallel beginning of a graph (`TaskGraph::serialFrom`). The callback runs the serial
  end alone, while they leave.
- While a bridged plug-in keeps a callback waiting, idle helpers sleep, because the bridge needs those CPUs.

A user's limit (`audio_threads`) counts the calling thread and applies to each pool from the next start; 1
means no helpers.

### Priorities and placement

The device's backend decides the callback's scheduling, and the engine never changes it. The rest follows from
that:

| thread | on Linux | elsewhere |
| --- | --- | --- |
| live helpers | the callback's policy and priority, or no helpers | the platform's class for audio, in the device's workgroup on macOS |
| renderer, background helpers, bridges | FIFO 10 when the callback is real-time, else normal | the class below that |
| offline renders, writers, everything else | normal | normal |

It is all or nothing: if one thread is refused, all of its class stay normal, and the start says why. The
background class also stays normal if it would leave fewer than two CPUs to the rest of the system, or if the
account limits real-time CPU time.

On hybrid CPUs, live threads are kept on the fast cores as a set, unless someone has already restricted them
or the user turned it off. If a mask can't be verified it is taken back; if it can't be taken back, the start
says so and the callback runs alone. A thread that belongs to the backend gets its own mask back at the end.

`engine.status` reports what each class actually got (`scheduling`, `cpu_placement`), and every thread has a
name that says what it does: `audio-render`, `audio-bg-1`, `audio-live-1`.

### The floating-point environment

`detail::processNode` runs every node with denormals flushed to zero and then restores the thread's own
setting. It is the only way a node runs, so a node computes alike on the device's thread, a helper, the
renderer and in an offline render. The bridge does the same around each `process()`. Work outside nodes, such
as the metronome or a render's dither, keeps the thread's setting. Samples aren't promised to be equal between
platforms, only between the executors on each.

## Taking over a plan

The newest plan is passed by one pointer (`latestPlan_`); one that nobody took is replaced. Every executor adopts through the same
function, in this order:

1. find what of the nodes it will run [is in the old plan](engine.md#from-one-plan-to-the-next), decide what of the
   audio they play reads on, and carry their running state over: ramps, held notes, delays, converters, launches;
2. claim the plug-ins and modules it needs, release the others;
3. switch to the plan, whose nodes cross into it ([what goes on](#what-goes-on-and-what-begins-afresh));
4. report launches that the new plan ended;
5. publish the plan's generation.

The main thread frees a plan, and whatever only that plan used, when every executor has published a later
generation. It reads the generation once for both: an adoption after that read waits for the next `service()`.
What goes over from plan to plan is in [the engine spec](engine.md#from-one-plan-to-the-next).

A plug-in that refuses to start is passed over, with its latency kept, and is tried again with the next plan.

## What the callback adds

**Meters** measure a strip after its fader and pan and before the console encodes; a master is measured at its
output. An entry counts as *heard* when the device has played the end of its block, less the output latency,
so a meter moves with the sound and not with the renderer. Entries of an older epoch are dropped. The rings
are lossy: a full one drops and counts. Offline renders don't meter.

**An audition** (a file from the browser, a preview of a note or of generated music) plays where the project is
heard: on the main master's outputs, as that master does, or on 1 and 2 when it has none that the device has
(`SideChannels`), with the transport running or stopped. It is not in the plan: no plug-in, meter, recording or render meets it.
A new voice or a stop fades the old one in 5 ms. The voice is owned by the main thread. The callback publishes
the oldest one it may still read, and older ones are freed.

- A preview is made in memory, up to ten minutes at 48 kHz. A looping one repeats without a fade, so only audio
  already at the device's rate loops exactly.
- **A file** plays from the disk through the process's [disk reader](disk-audio.md), whatever its length and
  format, from its start or any place in it. Its first two seconds are in memory before it sounds, and three
  seconds are asked for ahead of it. If they come too late it fades out in 5 ms, holds its place and fades in
  there: nothing is skipped, and the project goes on meanwhile. A file that can't be read further, or that was
  cut off before the end it claims, ends in the same way, with the event `audition.error`. One that has ended is
  closed, so it can be replaced or deleted.

**The metronome** and the count-in play on the same outputs as an audition, after the smoothing, so a cut
doesn't shape a click. They click on the song's beats as they are heard, as late as [latency
compensation](engine.md#latency-compensation) makes the song, so what is played to them is recorded on the beat.

**A count-in** is part of the play request. Playing already begins with it, although the position holds: the
transport says `playing` in every executor, `play` during the count changes nothing, and a pause ends it. The
renderer goes on ahead of the count, so an edit made meanwhile is heard after it, from where the renderer was.

## Waiting for the audio thread

Transport commands answer with the state they caused, so they wait for it, up to a second: until the renderer
has entered the request's epoch and the callback plays or stands still as asked. With everything in the callback
they wait for two cycles of a device that has its own thread. If the device hasn't acted by then they are refused
with `engine.transport`. The request stands and takes effect when the device runs again; it is not to be repeated.

Tests drive a dummy device by hand. `Engine::awaitPlan` waits until a published plan has reached the callback,
`Engine::awaitRendered` until the renderer is full or holds. Neither may be called on an audio thread. Their
limits are raised in tests (`setAwaitSeconds`, `setTransportWaitSeconds`), so a busy machine doesn't decide a
verdict.

## What the main thread does

`EngineApp::tick()` does what the audio threads and the plug-ins leave to the main thread. **Nothing polls.** The loop
of the window, the socket server or the MCP server waits for three things: one signal that every producer shares
(`serviceWaitable()`), the plug-ins' own descriptors (`serviceFds()`), and the nearest deadline
(`nextServiceDeadline()`).

- **A producer publishes first and signals then. A tick clears the signal first and looks then.** So nothing published
  is missed. A block in which nothing changed signals nothing.
- A tick serves the device and the plug-ins, takes what they and the controllers sent, reports failures, captures
  changed plug-in states, saves automatically, and last delivers what jobs, commands and scripts wait for.
- Work that edits the project waits while a transaction is open.
- **What the main thread waits for has a signal or a deadline**, also where it is only a time that passes: a Stop that a
  recording holds, a touch that ends, a round of the loop that a written pass counts. Without either a window would still
  see it, because it ticks for its frames, and a server would not.
- A client drops its wait on a descriptor before the plug-in that owns it can go. `serviceFdReady()` checks that it
  is still there.
- Deadlines run on a steady clock, times in the history on the wall clock. `setFixedClock()` sets both for a test.
- Meters at rest signal nothing. A view that draws them asks for one signal when they pass −60 dB again
  (`armMeterActivity`).

**A device that goes away, or changes its rate, is started again**: at once, then after 250 ms and in steps that double
up to 4 s, for 30 s. The position and the loop come back, and playback stays stopped. The events are `engine.restarting`
and, if it fails, `engine.error`.

**Without an engine the song still has a position** (`TransportControl`): it can be asked for and moved, and the next
engine starts there. An engine that is stopped while it plays leaves the position as Stop does.

**Another project keeps the device.** Its engine starts on the same device with the same options, at the beginning and
without a loop. If it cannot, the project is open, the engine is stopped, and the command says why.

## What the process asks of the system

All of this belongs to the process, ends with the engine and needs no rights. A refusal is a warning; the
engine runs without it.

- **Huge pages are turned off (Linux)** while the engine runs, except for memory that a plug-in marked for
  them. A mode that the process already had is left alone. Bridges do the same.
- **Memory for the audio path is written when it is prepared**, so its first touch is never the callback's.
  Threads of ours touch their stack before their first job.
- **Memory can be locked** (`lock_memory`, off by default): what is mapped and what will be, as it is touched.
  It covers plug-ins in this process and not the bridges. Unlocking removes every lock in the process,
  plug-ins' own included, which is why it happens only if locking succeeded.
- **Deep idle can be prevented** (`prevent_deep_idle`, off by default, Linux): a request for a wake-up latency
  of 20 µs, held as long as its file is open. It is also held without the option while a live track runs a
  bridged plug-in, because each cycle then sleeps and wakes several times.

`engine.status.audio_page_faults` counts the faults of the audio threads on Linux, and of the process
elsewhere.
