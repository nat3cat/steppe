# Playrate, stretch and warp

How the speed of the song, of a take and of a stretch inside a take is changed, and what keeps its pitch while
that happens. Why it works this way is in [ADR-0045](../decisions/0045-master-playrate.md). Clips under a
playrate are in [the launcher spec](launcher.md#under-a-master-playrate).

| Part | Where |
| --- | --- |
| the song's clock and its shared record, one per executor | `host/engine/src/playrate/playrate_dsp.h` (`PlayrateClock`), `playrate_timeline.cpp` |
| the two converters | `host/engine/src/playrate/playrate_dsp.cpp` (`TapeReader`, `StretchReader`) |
| sources of a plan read through converters | `host/engine/src/playrate/rate_sources.cpp` |
| moving the rate while playing, preparing a new trajectory | `host/engine/src/playrate/rate_runtime.cpp` |
| takes with a speed, a pitch or warp markers | `host/engine/src/project/media_cache.cpp`, `host/engine/src/playrate/stretch.cpp` |
| where they go on from another place of their audio | `host/engine/src/project/spliced_takes.cpp`, `host/engine/src/playrate/seams.cpp` |
| the background worker that prepares them | `host/engine/src/app/plan_media.cpp` |

There are two different things here, and they meet only at the source of an item:

- **The master playrate** (0.25 to 4) moves the song's clock. It is heard live and can move at any time.
- **A take's own speed, pitch and warp** are computed once, before the plan, into an ordinary buffer.

## The master playrate

**Only sources and clocks change.** The graph, its effects, its delays and live input run in device time.
Items, MIDI, automation, the metronome's beats and the transport that plug-ins see follow the song's clock.
Audio is converted at its source, before take effects and before live input joins it. Instruments keep their
pitch.

**At exactly 1 with no envelope the ordinary path runs**, with the same bytes as if the feature didn't exist.
Once a rate has been set, every later plan of that engine is a rate plan, at 1 too, because going back would
change what the device's coordinates mean.

**Asked for and heard are two values.** `transport.playrate.get` reports both. The heard one follows after
what has been rendered ahead, and it is what the interface shows as moving.

**A recording takes in the device's frames**, and notes where the song was at them, so it works at every rate and while
the rate moves. Its take gets [the speed that undoes it](recording.md#placing-a-take).

### The rate timeline

`PlayrateTimeline` holds, for a window of device frames, the song's position at every frame. The renderer and
the callback each advance their own; nodes only read. The promises:

- **Both give the same positions**, bit for bit, however they are cut into blocks. An offline render's does
  too. A seek starts on the whole sample that its time rounds to, which is where a render of that range
  starts.
- **It counts device frames without a break** through loops. Only the song's position wraps.
- **Latency is applied before the look-up**: a node reads the frame that is right for its
  [shift](engine.md#latency-compensation), and gets the song's position there.
- **All converters work on one 64-frame grid** in the source's own time. Two equal sources behind different
  latencies therefore stay equal.
- An event happens at the first device frame whose song position reaches it.

### The converters

| | `TapeReader` (pitch follows) | `StretchReader` (pitch kept) |
| --- | --- | --- |
| method | a windowed sinc of 256 taps, with a low-pass that depends on the rate | Signalsmith Stretch, patched for streaming ([THIRD_PARTY.md](../../THIRD_PARTY.md)) |
| history | none: it can start anywhere | it must be fed before it is heard |
| reads ahead | half its kernel | 2,880 source frames plus 3,392 device frames at 48 kHz |
| at exactly 1 | the source's own samples | not exact |

- Tables are built once for the process and only read after that.
- The stretcher's work for each 30 ms hop is spread over 10 ms, so no single block pays for all of it. That
  delay is part of what it reads ahead and isn't added to the song.
- Converters are allocated, configured and fed on the main thread. On the audio path they only seek, feed and
  read. A step that is too large or not finite is refused and leaves the reader where it was; a render then
  fails, because silence isn't an answer.
- **An item is silent outside its span**, also to the converter. What a trimmed item sounds like doesn't
  depend on the audio that was trimmed off.
- **Items that lie edge to edge go through one converter**, so an item that was split sounds as it did, and so does a
  recording that was cut into files. Those that are read ahead by different amounts or have other channels have one each,
  which reads on into the others. So have a print and the items beside it: the print reads on into them, and they into
  what it is a print of (`Node::beside`), or into the print once no take plays that any more.
- **Items of different audio do so only where neither fades and neither is played 6 dB louder than the other.** Gains come
  after the converter, so an item that is turned up would play what it hears of a loud one beside it louder than that is.
  Where the pitch is kept, one also has to end with its file and the next one to begin with its own. A stretcher hears so
  far ahead that a hit would otherwise be heard before its item, at the end of one that was cut off there. Each of those
  ends and begins alone.

`host/engine/tests/playback/test_playrate_dsp.cpp` proves the clock, the converters' alignment, and that spreading the
work changes no sample.

### As it was recorded

**At the rate that undoes a take's speed, its own audio is played**, sample for sample. A take
[recorded at half speed](recording.md#placing-a-take) plays twice as fast, and at one half it gives back what came in.
Resampled twice it would have lost the upper half of its frequencies, and stretched twice its attacks. `MediaCache`
prepares that audio beside the take's variant (`recordedSpeed`, `Clip::recorded`), and each device frame plays the
nearest frame of it, so all of it is at most half a frame from its place. Where two items meet, the last frame of the
one is held, or the first of the other, until the song has come to that place. If the file has another rate than the
project, that audio is resampled, and has [seams](#stretch) of its own where a loop goes round and where it meets another
item (`RecordedReading::seams`).

This holds in the arrangement, for a take without a warp or a pitch shift that keeps its pitch if the project does, and
while the rate rests there: not on its way, not with an envelope and not behind a sync master. Moving on from there makes
a plan, as leaving 1 with the pitch kept does, and so does coming to rest there.

### Moving it while playing

**A movement of the knob makes no plan.** The main thread puts the value and a frame into a queue for each of
the two timelines. Both must apply it on the same frame although neither may wait for the other, and either
may be ahead:

1. Before a timeline advances, it reserves the frames it is about to produce. Then it looks at which edits
   have been committed.
2. The main thread proposes a frame, commits, and only then is the frame settled: past everything reserved.
   The first of the three parties to look settles it, once, for all.

A stall of the main thread therefore moves the edit later and never makes one timeline miss it.

**What is heard is a glide.** Each value is a ramp over one and a half times the interval since the last one
(10 to 300 ms), followed by a low-pass of 150 ms. A mouse's steps become one movement without corners. The
state of this glide is part of the clock, so new plans go on with it. An envelope is played as drawn.

**Everything else about the rate makes a plan**: turning it on, keeping the pitch or not, an envelope, or an
edit of the project while it runs. Such a plan is prepared for a frame in the future. Its converters are fed
for that frame, both executors switch there, and the old and the new sound cross over in 10 ms. While that is
under way, further edits wait: `load()` reports success, and the edit compiles when the span has played. If
that compile then fails, the project keeps the edit, the engine goes on playing what it had, and
`engine.error` says so. What a plug-in asks for meanwhile, such as a new latency, waits as well and is done once, by
that compile or after it failed.

**An item that plays on keeps its converter** from plan to plan, with what that has heard. A converter that
keeps the pitch reads ahead, so where an edit moves the end of the item and the old one has read past the earlier
of the two ends, the new plan's own takes over, and the step between them fades in 3 ms.

**When a plan comes too late**, needs a stretch of the timeline that is no longer kept, or was still waiting
when a pause ended the [epoch](realtime.md#transport) it was made for, the main thread prepares an ordinary seek to
where the listener is. This is audible while the song plays, needs nothing from the user, and is the only answer
to every such case.

While the transport is stopped, a movement doesn't glide. Playing starts at the new rate.

### Offline

A render's range is a range of the song. Its length follows from the clock, and its tail is in device seconds.
Analysis taps, `item.apply-fx` and `item.render-fx` ignore the master playrate.

## Stretch

A take with a playrate, a pitch or `preserve_pitch` is played from a *variant* of its media: the whole file,
converted once at the plan's sample rate (`MediaCache`), in memory or [on the disk](disk-audio.md#held-or-streamed).

- Without keeping the pitch it is resampled, and also at a speed within 0.05 % of 1, which changes the pitch by less than
  a cent. Otherwise it is stretched by Signalsmith Stretch, with a fixed seed.
- A variant is shared by everything that asks for the same media, rate and settings, and lives as long as a
  plan or a cache holds it. Media is known by its content's hash, or by the file's identity, size and time if
  it has none. A file that changed gets new buffers; plans that play keep theirs.
- Preparing is deterministic, so offline and real time read the same buffer.
- **Where what plays goes on from another place of the audio, it has no seam that the audio itself doesn't have there**:
  where a loop goes round, between two periods of a clip, and between items of the same audio and speed that meet. So an
  item sounds the same before and after a split, wherever that is: an item starts on the frame that its time rounds to,
  and its audio with it (`firstFrame`). Where one of the two fades there, each ends as it would alone.
  - *Resampled*, a frame hears 32 frames of the file to either side, and more if it plays faster. Near such a place
    these are the ones that are played there, across as many short passes as it takes. The frames that differ from the
    variant's own are computed from the file and held beside it, and are read instead of them.
  - *Stretched*, all that go round play one buffer that is a loop, whichever pass they are in, if a pass lasts a whole
    number of frames. An item that loops plays it even if it ends before the first turn, so lengthening it changes
    nothing of what was there. If a pass doesn't last whole frames, one stretcher goes round for as long as the longest
    of them, for one that loops again however short it is. It goes through the passes before an item begins as well, which
    the later part of a split has behind it. If they were more than 2^28 frames, as only a damaged project says, the item
    begins in the first. A clip that repeats has [a buffer of one
    period](launcher.md#what-a-track-plays). An item that doesn't loop is silent from the end of its audio on, though the
    stretcher may go on there (`PreparedSource::end`).
  - At the speed and sample rate of the file, the file's own frames are played, but for one that it may lack at
    its end (below).
  - A print of one item in a row sounds as the item did there: the ones beside it aren't rendered, but still have their say
    (`OfflineSettings::leftOut`). And they sound as before, because the file says what it is a print of
    (`MediaSource::prints`): what lies there for them is the audio that was printed, cut where the print is cut, and with
    the phase that it was stretched in. At another sample rate it lies on the frames that it would have fallen on there,
    not on those of the print. That ends when the print gets another speed, a pitch or a warp.
- **A resampled file that comes to its end, or begins, where an item of another file lies directly against it hears that
  one there**, and not the silence around the file. Otherwise its last frame, which may lie half way behind the last one
  of the file, would be low or silent: a recording that is cut into files plays on without a gap at any rate. This needs
  the same track, the same frame of the song, and no fade on either side. If its own last frame lies between two of the
  song's, the last 512 frames come gradually closer to that, by at most about half a frame of the file.
  - With a gap behind it, however short, a file ends as if it were alone, without a tail or a frame that is
    held. An item that ends before its file does hears the rest of the file.
  - The other file is read at its own rate and speed, between its frames on a cubic curve. If it is stretched or warped,
    the first one's last frame (or its first) is held instead, and also if it is played more than 6 dB more quietly: gains
    come later, and a quiet file that is turned up would play the start of a loud one far too loud.
  - Of a print, what it is a print of is heard.
- **A stretched file that meets another one there goes on over the join without a click**, under the same conditions
  (`joinStretched`). A stretcher hears 60 ms to either side, and from each file alone only silence there: a held note
  would break off in one phase and begin in another. So one short stretch reads both files around the join, each at its own
  speed and pitch, and goes on from the audio of one side in the phase that it has. The other side's audio is turned to
  that phase over up to .3 s, each frequency by its own angle, and so none is lower on the way.
  - It changes at most the last .42 s before the join and the first .2 s after it, and nothing of an item that isn't
    stretched. These frames are held beside the variant, which stays as it is, and are made again only if one of the
    files, its speed or its pitch is another. A cut elsewhere in the item leaves them as they are. If the other item goes, or
    something is launched or laid over the join, the item sounds as it does alone.
  - Where a hit begins with the second file (its first 10 ms are ten times as loud as the 20 ms before it) each keeps its
    own sound. Alone the hit is sharper, and it covers what breaks off. So does each if one is played more than 6 dB
    louder than the other.
  - Files that were [recorded together](#stretched-together) turn as one. Where the microphones of one recording meet
    those of the next, on whatever tracks, one stretch reads them all side by side, and each frequency turns by one angle
    for all of them: they stay in phase with each other over the join as they are elsewhere. The files of both recordings
    that don't meet there have their say as well, so nothing changes for the others if one of them is muted, deleted,
    printed or frozen. A microphone that breaks off there, or begins, turns with the others and has no say. (What is
    stretched apart there, as loops that don't last equally long are, turns each by itself. Then it does matter to the
    others which of them meet.)
  - A loop whose last pass ends with the file, or whose first begins with it, is joined there as well, and so is a take
    that is warped with markers: the short stretch reads through its map. A warp that doesn't keep the pitch isn't turned.
    It hears the other file where it would hear silence, as a resampled file does (`joinTape`), and what meets it hears
    that.
  - A file has two ends, and each has a part of it: six tenths for the join it ends with, four for the one it begins with.
    Where that is too short for the frames above, .08 s of the one that goes on is enough and the other turns faster
    (`kShapes`). Its partials are told apart less well then, but that is far closer to the uncut recording than the click.
    Below about a fifth of a second, or a quarter behind an item that isn't stretched, there is no room for that either,
    and each ends as it does alone. How long the file or a pass of the loop is counts, not how much of it the item plays.
- **An item that is longer than its file by less than a frame isn't silent at its end where something follows
  directly.** A beat at 130 bpm that is printed to a file, and repeated along the grid, lasts a frame more in some places
  than the file does, as its ends are rounded. A silent frame there would be a click.
  - What is resampled ends with its file, and the frames before the seam come closer to that.
  - What plays its file's own frames keeps them all. The one that is missing lies half way from the last one to the first
    of what follows, on a cubic curve (`Meeting::fills`).
  - The same is true of a clip that repeats, whether its period, its loop or both are longer than its file.
  - What is a frame longer or more is silent there, and so is one with a gap or a fade behind it.
- A loop's pass lasts whole frames of the song, rounded. A seam knows by how much and hears the file at its true place:
  the last 512 frames before it come gradually closer to that, and all of a pass that is shorter than about 1100.
- `host/engine/tests/playback/test_random_rows.cpp` renders random rows of items and launched clips, plays them, splits,
  prints and commits them, and compares. `SUPPLE_RANDOM_ROWS=<first>:<count>` tries others, and what differs is made as
  simple as it still does.
- A take that would last more than 2^34 frames is refused with `media.budget` by the edit, or with
  `engine.media_too_long` when it is prepared.

## Warp

Stretch markers map times in the source to times in the item, in straight pieces. A valid map is rendered into a
buffer, which takes that are [stretched together](#stretched-together) share: through the stretcher if the take keeps
its pitch, else as a tape that runs faster and slower (`renderTape`, 128 taps, exact where it runs at 1). A tape's pitch
is then its speed's alone. One that is transposed as well plays at its scalar speed, and the plan warns.

- The buffer covers its items, rounded up, so that no last frame is missing between two items that meet.
- A map that changes nothing, without a pitch shift, copies the samples exactly.
- **In an item that loops the map is that of one pass**, which begins at the first marker and is repeated. A pass lasts
  as long as the map says the whole audio does, so a hit is heard at the same place in every pass. The audio goes
  through one stretcher from end to end, and no seam is heard that the loop itself doesn't have. Everything that asks
  where in its source a take is, asks `model::AudioWarpMap` with `model::loopSeconds`.
- **A clip has a buffer of one period** ([launcher](launcher.md#what-a-track-plays)). If it repeats, the last 10 ms fade
  into what leads up to its start, so that the end meets the beginning (`playrate/clip_pass.h`).
- Fades, gain, take effects, the console and the master playrate come after it.

## Stretched together

What a stretcher does to the phase depends on all that it hears. Two microphones that each go through their own no
longer fit, and their sum is hollow. Takes that belong together therefore share one: their channels go through side by
side, in a fixed order, and those that are equal or inverted at the input are so at the output. At most 128 channels;
of more files, the rest go through another. Takes belong together in three ways:

- **A warp bundle** (`warp_peers`), as `audio.quantize` makes them. Its items span the same time through one map, and are
  edited together. Peers that loop have audio of the same length. When an edit copies a whole bundle and leaves the
  copies alike, as a split does, they are a bundle too. A new tempo parts those that are placed in beats from those
  that are placed in time. Each take also keeps the files that it was warped with, and where they are read
  (`warped_with`).
- **One recording.** Files that were recorded together say so in their media source (`recording`). Their takes are
  stretched together wherever they play at one speed and pitch and, if they have markers, through a map of one shape. A
  take that gets another speed goes its own way. Steppe names what it [recorded](recording.md#placing-a-take) and what an
  [import](session-model.md#media) finds alike. `audio.recording.join` and `audio.recording.detach` say it of other
  files. A file without a name is a recording of its own, so the parts of a warped take that was cut are one still.
- **One scene.** Its clips that are warped alike, over one period and loop, are stretched together. They have no
  `warp_peers`: nothing keeps two clips equal. The rest of their recordings has its say as well. Laid on the timeline
  together, their items are a bundle.

`model::StretchedTogether` tells what a take is stretched with. For those of one recording:

- **Every file of the recording has its say, whether a take plays it or not**, as long as its media source is in the
  project, which no edit takes out. So printing, deleting or muting one microphone, or playing it at another speed,
  doesn't change how the others sound, and they still fit the print. The same is true of the files in `warped_with`,
  until `audio.quantize`, `audio.warp.detach` or `audio.warp.reset` makes the take new.
- **It doesn't matter where their items begin and end**, so trimming, splitting or comping one of them keeps the phase.
  Audio that is stretched to a new tempo stays together too: those that sound at once get one map, made for all the
  beats that they play (`model::followTempo`). Whatever renders or compares a part of the project (a stem, a freeze, a
  print) takes in all of them.
- Without markers the files are stretched whole, or [as a loop](#stretch) for the takes that go round. With markers the buffer begins at the first of them, or with the
  earliest item before it, and each take begins at its own frame of it. It ends with the last item. One of more than
  2^24 samples goes on to the end of the files, so that a long recording is stretched once for every later trim.
- A take that is slipped keeps its place against the others up to 100 ms, which puts two microphones in phase. One that
  is slipped further has a buffer of its own, in which the other files are read as it is.
- Of a file that no take plays only the ends are kept, which the others hear [where recordings meet](#stretch)
  (`Bundle::Input::near`).
- A file that can't be read is left out, and the others play. The plan warns of one that no take plays, since the others
  sound different without it.
- A project from before 2.32 doesn't know which files these are, and sounds as it did. There each take with markers was
  stretched from where its item begins, or with its bundle. The files of those that would sound different by now have
  the recording `unknown`, which keeps it so until `audio.recording.join` or `audio.recording.detach` says what they are.

`host/engine/tests/recording/test_recorded_together.cpp` plays two microphones, one of which heard the inverse, and hears
silence. `test_linked_files.cpp` beside it imports them, and cuts a file that is alone.

## Preparing in the background

`PlanMedia` prepares sources away from the main thread, with its own cache. `PreparedSources` is a complete,
immutable set, keyed by take, with the prints of frozen tracks.

- **The running plan goes on playing until the whole set is ready.** Nothing is published that has a part
  missing or plays unwarped for the moment.
- There is one pending request. A newer one replaces it and cancels work that is no longer wanted. When a set
  arrives, the project may have moved on, so the key of its sources (`sourcePreparationKey`) is compared again
  before it is used. The key ignores what doesn't change samples, such as effects, or a gain or a mute that nothing beside
  the item hears, and where a file with a hash is: an edit after a save into another folder waits for nothing.
- **An engine starts before its set is there.** What is in the cache arrives within the quarter of a second that a start
  waits (`EngineOptions::mediaWaitMs`). If something is still to be decoded or stretched then, the first plan awaits it:
  live input is heard, faders move, and a play begins once the set has come, its time standing still as when [the disk is
  late](disk-audio.md#when-the-disk-is-late). A start also looks again for files that were missing.
- Rendering waits for it. A cancelled render stops between takes and between chunks of a warp; one decode runs to its
  end.

`host/engine/tests/disk/test_plan_media.cpp` starts an engine before its media and compares what is heard then.

`engine.status` shows `preparing_audio` and, after a failure, `preparation_error`.
