# The clip launcher

How clips and scenes play beside the arrangement, how a clip follows the harmony of the song, and how a
performance becomes part of the arrangement. Why it works this way is in
[ADR-0097](../decisions/0097-clip-launcher.md) (the launcher) and
[ADR-0098](../decisions/0098-clip-context.md) (following). Rendering a performance is in
[the render spec](render.md#a-performance).

| Part | Where |
| --- | --- |
| scenes and clips as objects, what must hold | `host/engine/model/src/launcher.cpp` |
| clips to items and back, sections | `host/engine/src/launcher/clip_conversion.cpp`, `scene_section_commands.cpp`, `scene_capture_command.cpp`, `section_items.cpp` |
| contexts, and what a note sounds as | `host/engine/model/src/follow.cpp`, `host/engine/src/launcher/clip_context.cpp` |
| clips compiled into a channel, their phase, switching in a block | `host/engine/src/launcher/clip_player*.cpp`, `clip_launch.h`, `host/engine/src/playback/plan_clips.h` |
| where a launch switches | `host/engine/src/launcher/launch_place.cpp` |
| the slots both threads share, verdicts, taking back | `host/engine/src/launcher/launch_queue.cpp` |
| the main thread's side: queueing, placing again, the log | `host/engine/src/launcher/launch_control.cpp`, `launch_log.cpp` |
| capturing a performance, keeping it, laying it out | `host/engine/src/launcher/launch_capture.cpp`, `host/engine/src/app/launch_captures.cpp`, `host/engine/src/launcher/launch_commit.cpp` |
| following in a plan | `host/engine/src/launcher/clip_follow.cpp`, `follow_tables.cpp` |

## Scenes and clips

A scene is a column of the launcher and a clip is what one channel plays in it. A clip holds ordinary takes and is not
an item, so code for the timeline never sees one: clips don't count for the project's length, a render's bounds or a
freeze.

- **A clip is MIDI or audio for good.** Its kind gives the unit of its length, loop and envelopes: beats for MIDI,
  seconds of played time for audio. A take of the other kind is refused (`clip.mixed`), so no edit of a take changes
  what a number means. An audio clip plays at its own speed. A change of the first tempo that stretches audio
  ([time](session-model.md#time)) stretches the clips that were whole beats long at it, so they still are; a clip of
  another length is not made of beats and stays as it is.
- **`length` is the period.** `loop` is a window of the content that repeats inside it. With `mode: once` the clip plays
  one period.
- A track has at most one clip in a scene. Scenes are numbered from 0 without gaps. A project holds 1,024 scenes and
  16,384 clips.
- An audio clip can have the fades of an item. They shape every pass.
- A clip of a frozen track can be edited but not launched. Removing a track or a scene removes its clips, with
  `clip.removed`.

`clip.import` makes clips of files as `item.import` makes items: in the background, one undo step, the files down the
scenes from the one it names. All of its cells have to be free, and it adds no scenes (`import.scenes`).

Commands that edit content (`midi.*`, `take.*`, `audio.quantize`, `audio.warp.reset`, `item.export`) take a clip in
place of an item. Those that edit the timeline refuse one with `item.kind` and name the clip's command.
`audio.quantize` counts its grid from the clip's start at the song's first tempo and metre, and takes only the hits that
the clip plays.

### Between clips and items

Material that moves between the launcher and the timeline is copied, with its FX, envelopes and routes. The tempo map at
the item's place converts the units, point by point, and there and back at one place changes nothing.

- **Only what both can say converts.** An envelope with automation items is refused (`clip.unsupported`) where its
  points would move.
- A clip that repeats is one looped item where that plays the same: it has no fades, its period is its whole content,
  and none of its notes lasts past the period, where the clip would cut it. Otherwise it is one item for each pass. A
  pass that is cut inside its fade-out plays on to its end.
- An item's loop repeats the whole content. A clip whose loop is a part of it becomes an item for each time that part
  plays, and fades that last longer than one of them go into the volume envelopes of the takes. The commands name the
  further ones in `items`. More than 16,384 for one clip are refused (`clip.passes`).
- A clip's name goes to the item's take, since an item has no name of its own.

### Sections

`scene.insert` lays a scene into the timeline over whole bars, as items for its clips and a region with the scene's
name. `arrangement.build` does that for a list of scenes. `scene.capture` makes a scene from the items of a region.

- **Nothing is guessed.** A track that already has an item in the span is refused, and so is a region that one clip for
  each track cannot play alike: several audio items on a track that are not pieces of one, or an audio item that fades
  across the region's edge or in after its start. The error names every such track.
- A captured clip plays what its track plays in the region: an item is cut at the edges, one that starts later is silent
  until then, and several MIDI items are merged as `item.consolidate` merges them. The arrangement is not changed.
- Each is one undo step. Everything is checked before anything changes, and an error points at the entry of the list.
- `write_context` also writes the keys and chords that the scene's clips were written in, so that a song built from
  scenes has a lead sheet. It leaves out a section where the song already has points, or where two clips disagree, and
  says which.

## What a track plays

**A track follows the arrangement or plays one clip.** Its *launch state* is one of: arrangement, a clip with
an anchor, held (a one-shot clip past its end) or stopped. It belongs to the transport, not to the project,
and is never saved.

**A launch never compiles.** Every clip of a track is compiled into the track's channel as a *player*, next to
the arrangement. A launch only names a player and a frame. A frozen track has no players; it plays its print.

**The place in a clip follows from the song's position alone**, so that a seek, a loop or a replay of the same
launches gives the same samples:

- A MIDI clip is at `(song beat − anchor beat) mod length`, an audio clip at
  `(song sample − anchor sample) mod length`. Audio counts in samples so that a tempo ramp does not move it.
  Inside the period, a loop over the whole content plays as an item's loop does, wherever its take starts, and lets
  a note ring over the content's end.
- **What a MIDI clip's period or its loop window cuts, it cuts as an item's edges do** (`model/clip_window.h`): each
  pass strikes the notes that began before it, and ends those that last beyond it.
- The anchor is the song position of the switch. Before it a clip is silent, until a wrap or a seek takes the
  song there. From then on it plays by its phase wherever the song is.
- **A new tempo doesn't move the place in a clip.** The anchor stays on its beat, as
  [the song does](session-model.md#time). Where the song is left at its seconds (a take is recorded, timecode is
  followed, or the project's timebase is time), the anchor moves by as many beats as the song is then further on.
  The clip lies beside the song's bars from there on, and what is launched while it plays joins it
  (`LaunchControl::besideBars`), so that they stay together. A stop or a seek puts everything back on the bars it was
  launched on. An audio clip that isn't stretched with the tempo goes on from where it is: its anchor moves by as many
  samples as the song.
- A one-shot sounds only within its length after the anchor. After a wrap it stays silent until it is launched
  again.
- A MIDI event plays once per pass, in the block that holds the sample its beat rounds to, and never before
  the anchor's sample. A note at the very start of a clip therefore sounds at the anchor even where the
  boundary was rounded up to it.
- A clip that plays a part of its take has [that part's controllers](midi.md#the-edges-of-an-item), as the item
  it makes does: a program or a pedal from before the part is set as it is launched, and one whose way back lies
  behind the part goes back where the part ends (`clipControls`).

**Switching.** What was left ends its held notes on the switch's sample, and the pedals, wheels and bends it left on go
[back to rest](midi.md#starting-in-the-middle). Audio crossfades over 5 ms of song
samples, so under a master playrate it is heard as 5 ms divided by the rate. A MIDI clip with an instrument of its
own fades out in the same way, and begins at full weight: nothing sounded there before, and a fade would dull the
first attack. Going back to the arrangement starts [in the middle of it](midi.md#starting-in-the-middle): with the
notes that began earlier and haven't ended, and with its controllers. Audio fades in there if an item has begun
before: one that begins on the switch or after it starts as it is. A clip's own fade takes the place of the
switch's fade: a clip with a fade-in starts at full weight under it, and a clip left just before its fade-out plays
on to the end of its pass under that. Where a clip is resampled, or a playrate that moves the pitch reads it, the last
frames of a period [hear the next one](playrate.md#stretch). Left so close to a period's end that its crossfade would
reach them, it plays on to that end and fades out over the first 5 ms of the next period. A clip that plays once and is
left in its last 5 ms plays them (`outgoing`, `playsOutBefore`). What goes out isn't cut off by another stop. Another
switch before it is over does end it, and so does a wrap of the loop, but not with a step: what the track's items and
clips add up to goes on from its last value and is off it within 3 ms (`glideItems`). A one-shot that a wrap silences
ends in the same way. Of several launches on one sample only the last is heard.

**A plan that lacks the clip a track plays** (it was removed, its track frozen, or its audio no longer fits), or the
track with it, puts the track back on the arrangement as it is adopted. One that an undo brings back plays that. Audio still fades out, from a copy of the player that
the new plan carries (`Node::retiring`). The plug-ins of a clip with take FX leave with the old plan, so there only
the step is [taken off](engine.md#from-one-plan-to-the-next). This counts as a launch of the arrangement and is
logged as one.

**A clip whose take has FX or a moving envelope plays through a chain of its own** (`TakeChain::clipChain`),
as an item's take does. The channel's `launchLead` is the greatest latency among those chains. Every chain
reads its clip that far ahead and is delayed back by what it doesn't need, so a clip is heard on its switch
and not later. A chain is reset when its clip starts, and runs on through the clip's passes and through a
relaunch of the same clip, at which only what it reads goes over from one place to the other, in 3 ms. Envelopes on it
count from the start of each pass.

**A clip that repeats goes round without a seam**, [resampled](playrate.md#stretch) or stretched. If it is stretched
without markers and its period is its whole content, once or more often, in whole frames, it plays the loop that its items
play as well. For any other that is stretched the [buffer](playrate.md#warp) is one period of the clip, with the loop
inside it, stretched as one with what comes before and after. An item is stretched from its own start and never repeats a
phase, so it does not equal such a clip bit for bit, and `launch.commit` says so (`launch.commit.stretched`). A clip that
plays once equals its item.

**A rack's Notes module follows the track it listens to**, clip by clip: it switches with the same launch, on
the frame of its own node, and is silent under an audio clip. One that comes to the track by an edit plays at once what
is played there, with the notes that are held. Where an edit takes away what the track plays, both go back to the
arrangement and strike what is held there.

**The start of every clip is in memory**, whatever its length, so a launch never waits for
[the disk](disk-audio.md#asking-in-time).

## Where a launch switches

`LaunchPlacer` picks one frame for all the tracks of a launch, so a scene starts together:

1. Each track has a **floor**, the first frame that everything playing it can still reach. For a rendered
   track that is the renderer's position plus a block; for a live one, the callback's plus a device block. A
   clip with a lead, or one that has to [warm up](#under-a-master-playrate), moves its floor later by that
   much.
2. The launch goes to the first quantize boundary at or after the latest floor. Boundaries count from the song's
   bars, or from those of the clips that [a tempo has left beside them](#what-a-track-plays). Without quantize
   the launch goes to the floor itself: about the render-ahead on a rendered track. A boundary past the end of
   the loop becomes the first one inside the loop.
3. The target is `{epoch, stream frame}`, the same coordinate in which plans are handed over
   ([Transport](realtime.md#transport)). Each node switches at the target plus its own
   [shift](engine.md#latency-compensation).

While the transport is stopped a launch is not quantized. It starts the song, and applies on the first sample.
`play()` places what was launched while stopped before the transport runs, because the next service would find
the boundary after that sample.

A launch during a [count-in](realtime.md#what-the-callback-adds) is one made while playing. The count runs on,
and the clip takes the first boundary that can still be reached: with quantize at a bar, the song's second bar.

**A launch never depends on whether the callback has already moved.** A seek, or a play from where it stopped,
begins an epoch whose first frame is known before any of it is heard, so a launch made at once is placed from
there, also under a playrate (from the plan the seek prepared). Only a change of the loop that
[needs an epoch](realtime.md#a-loop-changed-while-the-song-plays) leaves the place open: it resumes where the
callback leaves off. There `launch.*` waits for the callback's next cycle, as `transport.play` does.

`launch.later` therefore means that the device doesn't run. The caller may try again at once. `Engine::launch()`
doesn't wait: it answers `launch.later` for such a change.

## The slots

The main thread and the executors share 256 slots (`LaunchQueue`), one launch of one track each. A launch
replaces whatever still waits on its track. Slots are the engine's, not the plan's, so a waiting launch
survives any number of plan swaps.

**One decision for all targets.** A track's channel and the racks that listen to it may run in different
executors. Were each to decide for itself whether a launch is late, they could play different clips. So:

1. The main thread publishes the slot as *pending*, then reads how far each executor may already have read
   (its *horizon*). An executor stores its horizon before it reads the slots. Both sides are sequentially
   consistent, so at least one of them sees the other. A horizon names its epoch, and an end is never read
   for another epoch than its own.
2. If every horizon is at or before the target, the slot becomes *committed*: every executor will read it in
   time. Otherwise, or when an executor meets a frame of an undecided slot, it is *missed*. **The tracks of a
   scene are decided by one word** (`LaunchQueue::decide`), so that they start together even if the main thread
   is held up between two of its slots: whoever comes first closes it, the main thread with *taken* or an
   executor with *refused*. An executor that finds a slot still pending after its launch was taken commits it
   itself.
3. The first target to switch turns *committed* into *applied*. The others follow, each on its own frame; an
   executor that relocated before its frame switches at its next block.
4. A committed slot whose epoch ends before anything switched is *voided*.

`service()` places missed and voided launches again, from the current position, those that were launched
together at one frame. Nothing of such a launch has switched. It also drops, with a warning, a launch whose
track or clip the newest plan can't play, so that an edit never leaves one behind to fire later. Every state
carries a generation, so an executor's compare-and-swap fails when the main thread has rewritten the slot.
When it fails because the slot was committed at that moment, the executor takes the launch at its frame:
whoever decides first, both act on it. `launch()` places a launch that was missed while it published it again
at once, and answers the frame it is heard at. After three such misses the next service has to find the frame,
so the answer names none (`placing`), and `launch.state` has it afterwards.

`Engine::launchRefusal` answers what a launch would be refused for, from the same checks `launch()` makes, for
an interface that wants to grey a clip out. It doesn't report what depends on the moment (`engine.stopped`,
`launch.later`, `launch.queue`).

## Heard or not

The renderer applies a launch in frames the listener hasn't reached. A chain's lead and a warm-up reach a node
early in both executors. When a pause or a seek ends the epoch in between, that work must be undone, or the
two executors would go on from different states and the log would name launches that nobody heard.

- **Heard means handed to the device callback.** The output latency after that doesn't count.
- **The callback judges, once.** As it leaves an epoch it writes a verdict into each applied slot, and then
  where the epoch's hearing ended (`heardEnd`, kept for 64 epochs). Nothing is judged twice, and no executor
  judges from its own position. A switch is heard when its frame lies before that end.
- **Each executor takes back its own.** A node keeps a record of what each launch changed (`LaunchUndo`, 16 of
  them). On leaving the epoch the executor undoes the unheard ones, newest first. An early half undoes only
  what an early half set, since a launch that was heard may have switched after it.
  A node that the renderer handed to the callback in an epoch that is over by the time the callback takes it is
  undone there.
- **The renderer waits for the verdict** before it takes back. It never renders past a launch it hasn't
  switched: it holds, and the callback's next cycle, which publishes the end, wakes it.
- **What was taken back is placed again**, in its own slot, unless a newer launch replaced it: the track's
  newest launch always wins. A slot is free for another launch only when every executor is done with it and
  its switch is known to have been heard.
- **It comes back on the boundary it was queued for** when that still lies ahead. Before a seek is published,
  the main thread works out each such launch's frame in the new epoch, one for all the tracks of a scene that
  nobody has heard, and the renderer holds before that frame until the launch is placed. The hold ends too
  when the callback has played everything that was rendered; the launch then lands where the usual rule puts
  it, and that is counted.

The conditions that should never happen, or that lose information, are counted in `LaunchFaults` and
`LaunchControl::placedLater`. Each one marks a running capture as not certain.

`host/engine/tests/launcher/test_launch_unheard.cpp`, `test_launch_unheard_rate.cpp` and `test_launch_sequence*.cpp`
hold both executors against each other and against the offline replay over seeded sequences of launches,
seeks, pauses and edits.

## The log

Every switch comes back to the main thread through a ring for each executor and joins the log, by epoch and
frame. On a shared frame, a return to the arrangement comes first, since a launch there followed the plan's
adoption. An entry has its frame on the running stream and also its *song frame*, on a count of the song that
never folds at the loop. Under a playrate only the song frame measures musical time.

**Replaying a whole log offline equals what was played, bit for bit.** Everything that changes what a track
plays must therefore be logged: also a return caused by a plan, and a track that changes between live and
rendered while stopped. (Such a track starts again on the arrangement: the renderer can't take a player from a
node the callback still runs. It is there from the first frame, where a replay that starts from what the track
did before fades to it.)

A ring holds 1,024 entries. A full one drops the entry and counts it. After a lost return the main thread logs
the return where it guesses it; after a lost launch the log is incomplete for the rest of the engine's life,
which `launch.state` reports as `unlogged`.

## Under a master playrate

Clips read the song through the same [rate timeline](playrate.md#the-rate-timeline) as items.

**Placement.** The boundary is a song position; the target stays a stream frame. The placer runs a copy of the
timeline forward until the song reaches the boundary. While a change of the playrate waits for its frame, the
way there runs over the plan that plays and then over those prepared to take over from it. Any of them may still
be read by an executor, so a launch keeps the longest lead among them. A change of rate voids the launches that lie
after it, since they were placed on the old trajectory. Launches are always placed on whole song samples, which is why a
render of the same song frame switches on the same stream frame.

**Audio on a plan that doesn't keep the pitch** reads through a tape converter, which has no history: a launch
prepares nothing. It reads on from one period into the next, as it does over the items that a commit lays for them.

**Audio on a plan that keeps the pitch** needs a stretch converter that has been fed before it is heard.

- A node has three readers: one plays, one fades out, one warms up. A launch reaches the node `launchWarm`
  frames early (72 ms at 48 kHz), and the third reader is fed once every 64 frames until the switch. At the
  switch the readers rotate. What a converter is fed depends on the switch and the trajectory and never on
  when a block came, so the replay warms up alike.
- A play from stop, a seek and a new loop have no time for a warm-up. The main thread feeds a converter for
  each clip the track starts with there: the one launched for the start, the one that plays on, and the one a
  launch ends. That is done for the tracks the callback runs, before it hears of the start. The renderer feeds its
  own in its first block, which costs 53 feeds per track. A take chain reads its clip a lead ahead, so a
  launch there can also have up to 32 quanta to catch up.
- Two warm-ups of one track never overlap. A later launch is placed after the first one's switch.
- **When the rate itself changes while clips play**, both trajectories sound for a short crossfade, on the
  frame where the items cross over too. The main thread prepares a converter for each clip that will be
  playing then, too. The old timeline is
  kept until the last reader has left it.
- An executor takes a prepared converter only if the clip, its anchor, its loop pass and the starting quantum all
  match, and otherwise feeds its own. Both give the same samples; only the cost differs.
- Nothing is freed by an executor. Converters it is done with are swapped into the outgoing plan.

**MIDI** puts each event on the first frame whose song position reaches it, and ends what is held where the
song starts a new pass of the loop.

## Following the harmony

A clip or take can follow the song's key or its chords. It keeps its notes as they were written, and its **context**: the
keys and chords they were written in. What a note sounds as is computed from both when it is played, so turning
`follow` off gives the written notes back. The mapping itself is in [harmony](harmony.md).

**A note's place is where it starts, twice**: a beat in its own context and a beat in the song. From the one it takes the
key it was written in, from the other the key it should sound in, and it keeps that pitch until its note-off. That holds
also for a note that began before the item's edge.

- `key` maps from key to key, and `chords` from chord to chord, by key where a chord is missing. Without a key on both
  sides the note sounds as written.
- Channel 10, controllers, bend and channel pressure are never mapped.
  [A key's pressure](midi.md#a-tracks-stream) goes to the key its note sounds.
- **The context belongs to the source, not to the place.** Moving, trimming, splitting, looping, slipping, copying or
  changing the playrate of an item leaves every note's context beat as it was (`context_phase` makes that so). A moved
  item therefore follows its new place, and a split one sounds as before.
- **A clip's context counts from its start, a take's in beats of its source.** `takeContextFromClip` and `contextOver`
  convert. A clip laid into the timeline therefore reads the same keys as when it is launched, at any playrate.
- `follow` needs a key that can be read: one at beat 0 in a clip, the first one in a take. An edit or a file that takes
  it away sets `follow` to `none` and says so.
- `model::soundingNotes` is the only place that walks an item's heard notes. The plan, `take.bake`, `midi.get`, exports
  and the ghosts in the piano roll use it, and so agree.

**Edits act on written notes.** `midi.get` answers them too, unless asked for `sounding`. Where a command cannot keep
what is heard, it refuses: merging MIDI items that follow differently is `item.follow_merge`. Recording over an item that
follows leaves it as it was ([recording](recording.md)).

`take.bake` writes what is heard into the notes and gives the take the song's context under the item. Turning `follow` on
again right after changes nothing. A loop whose passes sound different is written out. History keeps the written
pitches, so that a merge brings back what was heard and not what the other branch's keys would give; if the notes there
are others, it is a conflict.

A clip laid without following warns when its key or chords differ from the song's under it (`context.mismatch`).

### In the engine

- **An item is resolved when the plan is compiled.** Its notes simply have other keys in the plan, and nothing
  is added to the audio path.
- **A launched clip can start anywhere, so its answers are tables**, one row for each pair of a place in the
  clip and a place in the song. Rows are shared by content across a plan. A clip may need at most 1,024 pairs
  (`kFollowPairs`). One that needs more follows only the key, and past that plays as written. `launch.clip`,
  `launch.state` and the engine's status all say so (`launch.follow_budget`). The budget is per clip and
  counted before sharing, so what else is launched never changes how a clip sounds.
- **A held note keeps the pitch it started with.** Such a note is known by the key it was written with
  (`NoteOrigin::followed` and `written`), and its note-off is found by its source, not by its pitch. An edit
  to the harmony, or turning following on or off, while a note is held therefore neither cuts it nor leaves it
  hanging.
- An edit to keys or chords compiles only when something in the plan follows.

Everything after the plan (renders, freeze, racks, MIDI sends) gets the sounding pitches and knows nothing
about following. `host/engine/tests/launcher/test_clip_player_follow.cpp` holds items, clips and `take.bake` to the
same notes.

## Capturing a performance

While `launch.capture` is on, the engine keeps where the capture began, the loop it runs under, what each
track played at that moment and every launch after it.

- **It counts in song time**, so it can run through changes of the playrate.
- **It begins and ends where the listener is.** Ended with a quantize, it runs until that boundary has been
  heard. Asking for that at the same time as launching a scene puts both on the same frame.
- **A seek, a stop or a change of the loop ends it** where it was heard. One that hasn't heard a frame yet
  begins again where the transport goes.
- **It goes on through a new tempo**, as everything that is launched does. In the end it is one capture in the last
  of its tempos: what was heard before lies on the beats it was played on, or at its seconds where the tempo left the
  song at them. Where an audio clip isn't stretched and so goes on at another place in its content, another launch
  of it is listed (`joined`, `host/engine/src/launcher/capture_tempo.h`).
- What a track played as the capture began is its newest entry before the start. If a crossfade was running
  there, both sides of it are listed.
- `CaptureFacts` records what a replay couldn't repeat, such as an edit, live input or a dropout. They decide
  [`as_heard`](render.md#as-heard) and are fixed when the capture ends.

**A capture isn't lost by accident.** `LaunchCaptures` keeps the last one across an engine stop, a device that
restarts or fails, and until a newer one has heard a frame. Whatever would drop an uncommitted capture says
so. A capture counts as committed while the project's head descends from the version in which it was written,
so an undo makes it uncommitted again. That version is pinned, so squashing the history can't lose the answer.
A capture that holds only returns to the arrangement has no performance in it (`holdsLaunches`) and is never
reported as uncommitted.

**It belongs to the tracks and clips that played it**, also where a merge or another branch calls them something else.
A branch that lacks one of them refuses to lay it (`launch.commit`) and keeps the capture. A track that plays a launched
clip goes back to the arrangement when a merge or a switch of the branch gives either of them another id.

**It stays on its beats when the tempo changes after it,** as an item would that had been laid before. What is laid or
rendered then is what the same launches would have played in the new tempo (`performanceOf`).

## Committing it

`launch.commit` lays a capture into the arrangement in a straight line: a launch at running frame *f* lands at
the capture's start plus *f*, whatever the loop did.

- **On each track that left the arrangement**, the stretches in which it played a clip, held one or was
  stopped replace what was there. Items are split, trimmed or removed. The arrangement that a loop repeated
  isn't copied.
- **A clip becomes copies of its takes** at the phase in which it was heard: one looped item where the clip's
  period is its whole content, no note lasts past its end and it has no fades, and otherwise one item per period, or for
  each time that a loop over a part of the content plays.
  It is split where the loop wrapped. Items of a clip that is stretched as a loop loop as well, however short they are,
  and so does what is left of [a row of copies](playrate.md#stretch) in the arrangement, which then sounds as before;
  an item longer than its audio is cut to it there.
- **Crossfades become fades**: a piece fades in over 5 ms, and the piece before it runs 5 ms on and fades out. A clip
  that [fades out in its next period](#what-a-track-plays) gets a piece of that.
  What a take's own instrument plays isn't heard past the end of its item, so there the piece before fades out
  ahead of the switch, and the next begins without a fade. A clip's own fades take their place as they did while
  playing. An item has one fade at each edge. Where more was heard, because a switch falls into a fade of the clip or
  into one of an item of the arrangement, the others are multiplied into the volume envelope of its take
  (`layFades`). An envelope that is turned off or has automation items can't take them: `launch.commit.fade` then
  warns and names the item.
- **A scene launched whole becomes a section** with its name and colour, from its frame to the next launch on
  any of its tracks. Clips launched one by one make none.
- Errors point at `/performance/launches/N`, so that a client can show the place.

**What it writes plays as it was heard**: exactly away from the switches, and to rounding inside the
crossfades. These are the exceptions:

- Audio that was heard through a pitch-keeping playrate went through converters whose history no item shares.
  The commit warns with `launch.commit.stretched` and names the tracks, as it does for [a stretched clip whose loop no
  item has](#what-a-track-plays). Rendering the capture itself is exact.
- Under a playrate, audio within 128 song samples of the capture's two ends differs, because the converter
  there read past the end. So do the last or first frames of a resampled clip if the capture ends or begins where one
  period goes over into the next.
- Under a playrate, the converter hears a clip's next period under the end of its fade-out. If a stop follows, no item
  is there: a difference of less than -80 dB, and of up to -35 dB where the fade-out lasts 10 ms or less.
- For 5 ms, a switch or a wrap that ends what another switch left: the step that is taken off while playing is a fade
  of that length in the items.
- For 5 ms, a clip with take FX or a moving envelope that is launched again while it plays: its items cross over, and
  while playing [only what its chain reads does](#what-a-track-plays).
- A clip that repeats a part of its content, if it is resampled: in the last 13 ms before its loop starts over it makes
  up for the rounding of the loop to whole frames, which its items don't, so there it was heard up to four frames early
  or late. A pass shorter than 25 ms does that all along.
- A clip that plays its loop once, if it is resampled and left in the last 13 ms: its item goes on by the loop there,
  up to a frame early or late, and the clip knew that it would end.
- An item of the arrangement that is resampled and cut within 13 ms of another one of the same audio no longer hears
  that.
- A clip that plays once and is launched again just as it ends, if it is stretched or read by a playrate: its items meet
  there, and it had not known that it would go on.
- A clip whose speed the playrate undoes. Its item [plays the audio as it was
  recorded](playrate.md#as-it-was-recorded).
- A MIDI note already sounding when the capture began is struck again at its start.
- Controllers are written to the tick. A value follows its parameter number, and a bank for a later program the program
  before it, on the ticks after it, because a sequence keeps what falls on one tick in an order of its own.

**Controllers are written where the items alone would lack them.** An item
[brings along](midi.md#the-edges-of-an-item) what its take set before the place it starts at, and lets go of what its
take would have let go of later, but not of what its take leaves on. While playing, a launch, a stop, a return or a wrap
puts every pedal and bend back to rest. In the arrangement those are events of the
pieces themselves, at a piece's first tick or at its last. Where no notes play (a stopped track, an audio clip, a clip
with its own instrument) an item without notes named "Controllers" holds them. One pass of a looped item becomes an
item of its own where only that pass needs them, and a pooled piece that needs them gets a copy of its MIDI. Where
nothing changes nothing is written. A program that is already set, for example, isn't sent again.

`host/engine/tests/launcher/test_clip_launcher.cpp` covers the layout, `playback/test_random_rows.cpp` compares random
clips and arrangements with what is laid of them, `test_launch_commit_controls.cpp` the
controllers, `test_clip_player_rate_commit.cpp` and `test_clip_player_rate_fades.cpp` the equality with what was
played.
