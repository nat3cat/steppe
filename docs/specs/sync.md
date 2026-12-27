# Sync: clock, timecode and chasing

How Steppe follows another machine and how others follow it, over MIDI clock, MIDI Time Code (MTC) and timecode as
sound (LTC). Why it works this way is in [ADR-0070](../decisions/0070-timecode-and-sync.md). What a musician sees is in
[the manual](../guides/manual.md#other-machines).

| Part | Where |
| --- | --- |
| receivers, generators, the tracker | `libs/sync` |
| their share of each device callback | `host/engine/src/sync/sync_runtime.cpp` |
| settings, and what the transport does about the master | `host/engine/src/app/sync_follower.cpp` |
| what each MIDI output sends | `host/engine/src/sync/midi_clock_outputs.cpp` |
| the chase in the plan | [playrate](playrate.md) |

`libs/sync` belongs to the application alone: it links libltc, which is LGPL. No plug-in, module or MIT library may link
it.

## The promise

- **What we send leaves together with the audio it describes.**
- **The project isn't changed by following.** The speed moves, the tempo map and the saved playrate don't. A take
  recorded meanwhile stays where it was played.
- **No machine that follows us is left running.** Stop goes out before the engine or the setting ends.
- **The library knows no clock.** Time is always the device's sample count, so the same input gives the same output, and
  the tests need no waiting. Its calls per block don't allocate and run under RealtimeSanitizer.

## Following

The callback gives the sync messages, or the LTC input, to a receiver. The receiver answers with *observations*: at this
device frame the master was at that position. The *tracker* compares them with what is heard at that moment
(what was processed, less the output latency) and says how fast to play. For MIDI clock both are in beats, for
timecode in seconds. So an edit of the tempo leaves the song at its beat under a clock and at its second under timecode.

**The main thread moves the transport,** since a seek needs it: start, stop, a jump of the master, and a relocation when
the tracker asks for one. It aims past the master's position by the time a seek takes to be heard. That time is
measured on each seek, averaged, and kept below half a second; `syncLocateSeconds` fixes it for tests.

| | MIDI clock | MTC, LTC |
| --- | --- | --- |
| tells | tempo, start, stop, position in sixteenths | position, always; speed; also backwards |
| starts playing | the first clock after Start or Continue | when it runs |
| speed | only with *follow tempo*, else the project's own | always the master's |
| a position of its own | gone to, stopped or running | a full MTC frame while stopped is gone to |
| backwards | – | we pause |

**When the signal stops,** the last speed is kept for the *freewheel* time, then the transport pauses. Losing the signal
isn't a stop: a clock master may count in before its first clock.

**A clock master's Start or Continue also moves a song that plays already,** by hand or since a Start whose Stop was lost
with the signal. Stop, a position and Continue often come together, when the master jumps or goes round its loop, and
what they leave counts. A recording, which can't go on once it has ended, waits 50 ms after a Stop for a Continue to
take it back. A song that is there already goes on without a cut: within 5 ms, or 50 ms with *follow tempo*, which the
tracker takes in by speed. A song position while the master runs is such a start too, if it is a sixteenth or
more away.

**What the master starts begins at once,** without the metronome's count-in, which would leave the song behind by its
length. One begun by hand ends there.

**A recording waits for the master** (`FollowedMaster`). `transport.record` while the master stands still opens the
recording and leaves the song standing; the start that begins the song begins the take. `waiting_for_sync` in the
transport's state says so. `transport.play` begins both by hand, `transport.stop`, `transport.pause` and
`transport.record.stop` give it up, and so does turning following off. When the master runs already, or its input isn't
there, the recording begins at once. What a waiting recording takes down is what is armed when it begins, and if the
master starts before a new tempo is heard, the recording joins the song when it is
([recording](recording.md#from-the-callback-to-the-disk)).

**While following, nothing is rendered ahead.** Every node is live, so that a relocation is heard at once. If the
speed can change, audio goes through the stretcher even at 1.0, because switching it in later would click. It then no
longer equals unsynced playback bit for bit. MIDI clock without *follow tempo* and LTC output alone leave the audio as
it is.

**Recording goes on.** The recording notes where the song is, and the take plays at the speed that puts it there again at
the project's own tempo ([recording](recording.md#placing-a-take)).

**Settings** (`sync.get`, `sync.set`) are the computer's. What can't be met, a port that isn't there or a channel the
device lacks, is a warning, and the setting is kept for when it can. The frame rate and the time of the first beat
belong to the project.

### The tracker

A second-order filter estimates the master's position and speed. The speed we play is the master's, plus the
distance divided by two seconds, plus a slow integral that removes what remains. The correction stays within 10 % so that
catching up isn't heard as a jump. More than 250 ms away, it asks for a relocation instead.

*Locked* means within 2 ms for half a second; beyond 10 ms it is lost again. All constants are in
`libs/sync/include/supple/sync/chase.h`. They fit together: the speed we ask for is heard up to half a second later, and
a faster controller would swing. `libs/sync/tests/test_chase.cpp` runs the loop with that delay in it.

With messages that jitter by a millisecond, the song stays within 0.7 ms of the master. From ten seconds behind it is
locked after 3.5 s.

### The receivers

- **Clock:** 24 per quarter note. After Start the first one is beat 0, after Continue the song position, wherever it
  lies between the clocks before it. Missed clocks are counted on for up to two seconds, so a short dropout doesn't move
  the song. The tempo comes from a loop that starts wide and narrows.
- **MTC:** eight messages, two frames long, make one position. It assembles forwards and backwards, and a missing piece
  makes the position unknown until the next complete one.
- **LTC:** decoded by libltc, at any level, speed and direction. Locked after four frames in a row.

**Rates that look alike.** Neither MTC nor LTC says whether 24 means 23.976, or 30 means 29.97. The project's rate decides
if it is one of the two, else the measured length of two seconds. Drop-frame is always 29.97.

## Leading

**The runtime remembers what it processed,** as spans of device frames with their song position, their speed and the loop
they go round in, as often as it takes. For what leaves now it reads the spans one latency back. A port that plays later
than the audio needs more delay, and one that plays earlier less; if that goes below zero,
[all audio waits](midi.md#to-a-device). LTC goes into the audio output, so the device delays both.

**MIDI clock**

- Start at the beginning. Elsewhere, Song Position of the *next* sixteenth, Continue, and the clocks from there, since
  Song Position can't name anything finer.
- A seek or loop wrap is Stop, Song Position, Continue. A step below 5 ms isn't one.
- *Clock while stopped* goes on at the tempo of the place we stand at, without a break in its phase.

**MTC** sends a full frame at a start or seek, then quarter frames from the next even frame.

**LTC** is a square wave whose every tenth of a frame ends where the song says, so it follows tempo and playrate. It
begins at a frame's start, with silence before.

**A message a port refuses isn't forgotten.** A Stop that didn't get out is owed, and nothing else goes to the port
before it. After a Start or Continue that didn't, the port starts again in the next period from where the song is then.
Stop may use the room [kept for releases](devices.md#midi-ports); the others may not.

**Nothing is sent back to the master.** If an output belongs to the device we follow, what it would send of the same kind is
left out, with a warning.

**Nothing is sent during a count-in or by an offline render.**

**Leaving.** When the engine stops or another setting takes over, the callback sends Stop at once on each port that runs
and then the releases of [routed notes](midi.md#to-a-device). The engine waits until that is heard, at most 250 ms.

## Timecode

| rate | frames per second | labels per second |
| --- | --- | --- |
| `23.976` | 24000/1001 | 24 |
| `24`, `25`, `30` | the same | the same |
| `29.97` | 30000/1001 | 30 |
| `29.97df` | 30000/1001 | 30, without `;00` and `;01` at the start of each minute that isn't a tenth |

**Seconds are real time.** An hour of 29.97 labels lasts 3603.6 s, an hour of drop-frame labels 3599.9964 s. Counts wrap
at 24 hours. A label that drop-frame skips is refused as text (`sync.timecode`) and counts as the next valid one
elsewhere.

`TimecodeMapping` says which label the song's first beat has. Positions become labels with a tolerance of a
millionth of a frame, since a song position that is exactly a frame's start may lie just before it in floating point.
