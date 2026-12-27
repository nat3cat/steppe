# Recording and media files

How a performance gets from the audio callback into the project, what lies on the disk meanwhile, how it comes back
after a crash, and how the project keeps its audio files. Why it works this way is in
[ADR-0014](../decisions/0014-recording-and-live-nodes.md). What a musician sees is in
[the manual](../guides/manual.md#recording).

| Part | Where |
| --- | --- |
| what each armed track records, and under which name | `host/engine/src/app/record_targets.cpp` |
| the rings and the writer thread | `host/engine/src/recording/recorder.cpp` |
| sidecars, journals, placing a MIDI take | `host/engine/src/recording/recording_files.cpp` |
| where in the song each frame was heard | `host/engine/src/recording/song_map.cpp` |
| starting and stopping in the engine | `host/engine/src/recording/realtime_recording.cpp` |
| takes into items | `host/engine/src/app/take_placement.cpp`, `app_recording.cpp`, `host/engine/src/recording/record_commands.cpp` |
| hashes, once the takes are in | `host/engine/src/app/recording_hashes.cpp` |
| recovery | `host/engine/src/app/recording_check.cpp`, `app_recovery.cpp` |
| files that commands make, copies, hashes | `host/engine/src/project/new_media.cpp`, `media_files.cpp`, `media_import.cpp` |
| the WAV file that grows | `libs/audio-file/src/wav_stream.cpp` |

## The promise

- **The callback copies and goes on.** It never opens, writes or waits for a file. What didn't fit is counted.
- **A take lies where it was played.** Stopping, recovery after a crash and replaying the step on another branch
  place it with the same rules, from the same numbers.
- **A program crash costs about 20 ms, a power cut about 5 s.**
- **A failing track fails alone.** It keeps every whole frame that reached the file, says so at once, and the others
  go on.
- **No recording is deleted that no saved file holds**, and nothing that was there before is overwritten.

## What a track records

`recordTargets` turns the armed tracks into files, before the first one is created. A track that would record
nothing is left out.

| the track | records | its clock |
| --- | --- | --- |
| hears device channels | them, as float; with input effects, what those give | the device's round trip |
| hears a rack's Out | the track's input after its input effects, before its items, inserts and fader | the track's input in the plan |
| is a master | its output before its own items, two channels | the master's items in the plan |
| hears a MIDI device | channel messages, filtered and moved to another channel as its route says | the device's round trip |
| is in a MIDI record mode and has MIDI sends | what the sends deliver, after filter, mute and compensation | the track's input in the plan |

The last two can go into one take. A rendered signal needs no correction for the device, so each target carries the
distance between the two clocks (`outputShift`, `shift`), and all files of a recording start at the same position. Its
first frames are dropped, or silence is put before it. A master being recorded doesn't play its own earlier items where
it records: in the punch range, with a fade of 5 ms before and after it, or anywhere with punch off
(`setRecordingMasters`). Neither does another track what its take [will be heard instead of](#recording-over-an-item).

`host/engine/tests/recording/test_realtime_recording.cpp` proves that a rack's or a master's take equals its offline render.

**Names.** `<Track>-<n>` in the media folder's `rec/`, with at most 100 bytes of the track's name. A name is taken
when anything has it, a dangling link too, with any of the extensions below, and two names that differ only in case
are one. Each file is still created exclusively.

## From the callback to the disk

Each audio track has a ring of ten seconds, each MIDI track one of 4096 messages, and all share a ring of 4096 *runs*.
A run starts where the timeline doesn't go on from the last frame: at a loop wrap or a seek. It carries the loop whose
wrap began it, so that a loop can move while recording.

Every 20 ms the writer thread empties the rings, writes audio, and then appends to the journals. The order matters: a
journal never claims frames the system doesn't have. Every 5 s, and at stop, it syncs audio and header first, then
the journal. Creating the files is the writer's work too, and `open()` waits for it.

**A recording stays with its track.** A merge or a switch of the branch may give the track another id while it records, and
its id to another track. Monitoring, the items that are silent under the take and the take itself follow the track
(`TransportControl::nameRecorded`). If the branch at the end doesn't have the track, the file stays, with a warning that
names the branch: `project.recover` places it there, or here on a track that it is given. A plan that is made while it
runs calls the recorded tracks as the recording does. So one that ends without a take has the plan made anew, or the
next recording would begin under the names of the last.

**A recording that captured nothing leaves nothing:** no file, no take and no step. It is what ends during a count-in, or
while it [waits for another machine](sync.md#following). Its files are open all that time, so that nothing holds up the
start. Each change to what would be recorded, a track armed, a route, a latency, the loop, the punch or another branch,
opens it anew (`renewWait`).

**A recording waits for the tempo that was set.** While audio is prepared for a new tempo the song goes on in the old
one, and a take that counts in its seconds would lie at the wrong beats. `transport.record` is noted then
(`waiting_for_audio` in the transport's state), nothing is opened, and the recording begins by itself once the song plays
in the new tempo (`TransportControl::beginAsked`): where it stands, after the count-in, with the followed machine, or
punched in if it plays by then. A machine that starts meanwhile, or `transport.play`, begins the song without it. What
would end the recording gives it up. If the new tempo can't be played, that is `record.tempo`. A tempo that changes in
the count-in of a recording has it counted in anew (`host/engine/tests/app/test_tempo_places.cpp`).

- **Frames that didn't fit** become silence of the same length, so what follows stays in place. They are counted
  in `overflow_frames`.
- **If the ring of runs is full,** recording stops taking input, keeps what it has, and reports
  `recording.loop_runs_full` at once.
- **At a [playrate](playrate.md#the-master-playrate), or behind [another machine](sync.md#following),** the song doesn't
  move one frame per frame. The callback says where the song is, where it goes and, if its speed changes on the way, where
  it is in between (`SongSpan`). A block that begins there goes on with the run, whatever its length. From the first block
  at another speed on the recorder notes *anchors*, the song's position at a captured frame: ten times a second, also
  once the song is back at its own speed, and wherever a playrate turns. Of them the take keeps those without which the
  lines between the others would miss one by more than 0.25 ms, or by 0.01 ms at a playrate, which is known exactly.

**Punching in and out by hand.** `transport.record` while the song plays opens the recording and leaves the transport
alone: no count-in, and Stop returns to where playback began. The first frames that come in were played to what was heard
a round trip before, so the take begins there. `transport.record.stop` ends it without a pause. The commit loads a plan
as any edit does while playing.

## Files

| file | holds | schema |
| --- | --- | --- |
| `<name>.wav` | float samples; header rewritten every 5 s | WAV, or RF64 above 4 GiB |
| `<name>.rec.json` | track with the branch and version that call it so, start, where it began in the song, rate, runs, loop, anchors, punch, trusted frames | `supple.recording/1.3` |
| `<name>.audio.jsonl` | the audio take's journal | `supple.audio-recording/1.2` |
| `<name>.midi.jsonl` | the MIDI take's journal, and all of it there is until the project is saved | `supple.midi-recording/1.2` |

Older versions of all four are read. Without a punch in them it counts as off. Where the runs don't name their loops, one
that begins where the header's loop does is a pass of it, and any other is a run of its own.

**The WAV reserves room to grow.** Its header has an unused 28-byte chunk where RF64 keeps its 64-bit sizes. Past the
limit of a RIFF header the file becomes RF64 in place, with the sizes written before the marker. A crash between the two
leaves a form that `repairWavStream` recognizes. Repair sets both sizes to the whole frames that are there.

**A journal is JSON Lines:** a header with everything known at the start, then one line per event, run, anchor or
progress (`captured`, and for audio `frames`), and per change of the punch. Clocks count captured frames, not song
positions, so nothing has to be corrected later. Readers stop at the first line that is torn or that the writer can't
have written: a message that isn't a channel message, or a clock beyond 2^48 frames. That bound keeps the sums of
placement inside 64 bits.

## Placing a take

What was heard at a position arrives one round trip later (output, plug-in and input latency, fixed when recording
starts). A take starts that much before the position its first frame came in at, and each later run too. Its item
still begins where the recording did (`begins`): what came in ahead of that lies in the file before the item.

- **Loop:** each range that was looped becomes an item, with every run over it as a take, the newest whole one heard. So
  a loop that moves while recording leaves an item for each place, and the pass on which it moved belongs to both. What a
  run played outside of them, past a loop that was moved or switched off or after a seek, is an item of its own. Only the
  way into the loop that the recording started with stays in the file.
- **Of two loops that overlap the later one has the common part.** Two items over one another would both sound.
- A `record.commit` whose runs don't name their loops is placed as takes of the first loop alone, as when it was made.
  Later steps count on the ids it gave.
- **A take recorded while following** goes through its anchors, so that it lies on the project's tempo where it lay on
  the master's. MIDI events move there. Audio stays as it is if that puts all of a run within 1 ms, else it gets one
  speed if that is within 2 ms, else that speed and stretch markers. It keeps its pitch, as what was heard did
  ([stretch](playrate.md#stretch)).
- **A take recorded at a playrate** goes through its anchors as well, whose song is the project's own (`at_playrate`).
  Audio gets the speed that undoes the playrate, and stretch markers if that changed. So the file holds what came in, and
  the take lies on its beats at every playrate. If the playrate kept the pitch, the take does too. Otherwise it is a
  tape (`tape`, `preserve_pitch` off): sung at half speed, it is an octave higher at 1. At one half it is
  [what came in](playrate.md#as-it-was-recorded), sample for sample.
- **Audio files of several tracks that began at one moment** and went through the song alike were recorded together. They
  get a name in common, `recording`, in `record.commit` and in their media sources, so that they are
  [stretched together](playrate.md#stretched-together) and stay in phase. One that a crash cut off sooner is among them
  and gets the speed of the longest.
- **Punch** cuts the items, never the file. The range at the *stop* counts. The writer notes each change in the journal,
  so that recovery uses it too, and not whatever the transport says later.
- **MIDI** notes are paired from their ons and offs. A note held at the end of a run ends there, and so does a pedal, a
  bend or a wheel that is away from its rest. Notes sent from other tracks keep their route and voice, so equal pitches
  from two sources stay two notes. A parameter whose number and value came in one packet, a bend range or an MPE zone,
  has its value a tick later, since a sequence sorts what lies at one tick by the controllers' numbers
  (`spreadParameters`, for imported files too).
- **What the player holds as a MIDI take begins is in it.** The callback keeps it at all times (`HeldMidi`). A note that
  sounds at the first position begins there, and so does one that was struck up to 100 ms before it and is over by then.
  Notes that ended earlier were tried out. A pedal, a bend or a wheel away from its rest is set there too, as is a
  controller without a rest, a volume or a cutoff, if it moved since the recording was asked for. A pass of a loop, or
  an item that starts with the punch, begins with what the pass had left before. A take in which no note sounds and no
  controller moves makes no item of all that.
- **`midi_overdub`** merges into the MIDI items under the pass, as one new take of each for all passes over it, and what
  lies before, between and past them becomes items of its own. A note goes where it began. A pedal, a bend or a wheel
  that is held from one of them into the next is in both: each begins with it and lets go of it at its end, and where they
  meet nothing comes up. Controllers with no note beside them make an item only if a later note of the pass was played with
  them, if they let go of what the part before left down, a pedal or a bend, or while a pedal keeps notes from before
  sounding. In an item that loops, each repeat plays into the same loop. A piece of a
  [comp](session-model.md#comps) gets the take together with the other pieces. An item that is locked
  (`record.stack_skipped`) or whose take [follows the harmony](launcher.md#following-the-harmony) (`record.follow_kept`)
  stays as it is, with the notes beside it, and so does one whose loop would repeat more events than [a track may
  hold](engine.md#notes) (`record.loop_kept`).

  **Its passes are heard while they are recorded.** Once the song repeats, in a loop or after a seek, the engine plays
  the head with what was played so far placed by this same rule (`TransportControl::heardSession`). The notes go into
  the take that plays, not into a copy whose plug-ins would have to be started. A note joins once it has ended, a
  controller at once: all of them as a new run begins, and at most every 250 ms within one. No version of the project
  holds this. The project changes once, when the recording ends, and an edit meanwhile plays together with the passes.

## Recording over an item

With `stack_takes` on, which is the default, a pass that starts inside an item becomes a take of that item, whichever
loop it belongs to. `record.set` turns it off, for as long as the engine runs; the interface keeps its preference and
sets it at start. The choice is stored in each `record.commit`, so undo, redo and merging repeat what was done, whatever
the setting is then.

**The target** is the item under the first frame heard, the lowest id if several overlap. These get an item of their
own instead, with a `record.stack_skipped` warning that names the obstacle: a pass that starts before the item, and one
over an item that is locked, looped, or holds the other kind of material.

**The item stays as long as it was.** The take reads the file at the offset that puts each frame where it was played, so
it is silent before the pass begins. What runs past the item's end stays in the file, hidden (`record.take_beyond_item`).
If the item is a piece of a [comp](session-model.md#comps), every piece gets the take, so the pieces keep the
same takes.

**The take is heard where it was recorded and nowhere else.** A pass over a whole item becomes its active take.
Otherwise the commit runs `take.comp` for each stretch, newer passes over older ones, inside the same undo step. The
seams it makes are crossfaded, 10 ms for a lone item. The seams it doesn't touch stay.

**What will be replaced is silent while it is recorded over**, as on tape (`setReplacedItems`): in the punch range, with
5 ms of fade outside of it, or anywhere with punch off. `TransportControl::replacedItems` asks the rule above, with a pass
that goes on from where the recording is, and asks again when a run begins, the loop, the punch or `stack_takes` changes,
or the project does. So an item that gets no take goes on playing, and so does what `midi_overdub` adds to. Its notes
are cut where splitting the item would cut them, and its pedals come up for the silent part. A recording that begins or
ends while the song plays silences the item, or lets it be heard again, behind what
[was rendered ahead](realtime.md#rendering-ahead), as any edit is heard, and without a click (`Node::itemSteps`).

**Edit groups** don't widen a recording. If only some tracks of a group are recorded, their takes are one ahead of the
others', and comping the group with the new take is refused until the others have it. The commit says so
(`record.stack_group`).

**A frozen track takes no recording**, since a new item would break its print. Arming it is refused, and freezing an
armed track too. If it happens anyway, or if the track is gone, that take is left out with a warning
(`record.frozen_skipped`, `record.track_removed`) and stays on the disk for `project.recover`. The other tracks'
takes are placed.

A MIDI take is only in memory if its journal couldn't be created (`record.journal`). The writer tries again at the end.
If that fails too and the track can't take the notes, they are lost, and the warning says that no file holds them.

`host/engine/tests/recording/test_take_stack.cpp` holds these cases.

## Committing

`transport.stop` commits all takes of a recording as one undo step, `record.commit`. It is in the history with
everything placement needs, so another branch can repeat it as long as the files are there. If any part of it is
refused, all of it is rolled back: the project is as it was, and the recording is still on the disk.

- **The hash comes later.** The step is made at once with an empty hash. A worker reads the closed file, and the hash
  goes into every version that names the file, under whatever id, without making a new one. A save meanwhile writes the
  empty hash, and the worker starts again when that project is opened. If the take is undone or the project replaced,
  the result is dropped. The hash is no change of the sound: an edit that is being rendered from the recording
  meanwhile holds (`render/made_from.h`), and so do hits that were set by hand.
- **An engine that stops** for any reason (a device lost, a restart, the end of the program) hands its takes over, and
  they are committed the same way. It doesn't save the project.
- **Journals go once a save or autosave holds the take.** Only a journal this recording created is ever deleted,
  recognized by the file's identity and not by its path. Saving into another folder deletes the copy it made there and
  leaves the old folder's.
- **A project can't be saved into another folder while it records** (`project.recording`). A save that was already
  copying in the background waits for the recording and has it
  ([session model](session-model.md#media)).

**Errors reach the user when they happen.** The writer keeps each track's first error and wakes the main thread, which
emits `record.error`. Warnings of a commit are in the command's reply and also go out as `record.warning`, once each,
since a device can stop a recording that no command waits for.

## Recovery

`project.recoverable` lists what no take of the project names: WAV files with a sidecar or journal, and MIDI
journals with at least one event. `project.recover` puts them back as one undo step, never as takes of an existing
item. Autosaves and the folders of unsaved projects are the [session model's](session-model.md#autosaves-and-unsaved-projects).

- Placement uses the last complete line of progress, not the length of the file. Frames past it stay in the file.
- The journal is believed before the sidecar, and one that doesn't read isn't passed over. It is empty when the first
  write of audio failed. Then the sidecar counts, if the recording got to its end and noted its frames there.
- A take whose sidecar or journal doesn't read is skipped with a warning; the others come back.
- **The track is found by the version that the file names.** A program that ended without saving gave out version
  numbers that the project doesn't know of. As a project is opened, those that a recording left there names are taken,
  so that no other version gets them (`EditHistory::notesFound`), and the track is the one that the branch had in the
  saved project. A recording of a branch that is gone and was not merged needs `track`.
- **Recovery reads only regular files inside the project's folder.** A link out of it, a pipe or a device is refused
  without being opened. An autosave may come from anywhere, and what it names must not make the program write there.

## Media files

A source names its file relative to the media folder when it is inside, and holds the SHA-256 of its bytes. Adding
the same bytes again uses the same source. Facts about a file (rate, channels, frames) come from its header and are never
got by decoding it.

**Making files.** Commands that write audio (freeze, consolidate, export to a track, captures) use `NewMedia`. A
worker writes, syncs and hashes the file under a temporary name, the main thread only renames it, and the edit runs. A
job that fails, is cancelled, or comes too late leaves nothing.

**Copies** go to a temporary name first, are synced, and are published without replacing: a file of the same name with
other bytes makes the new one `-2`. The project file is written after the media it names is safe. Only then are
originals removed. If the project can't be confirmed on the disk (`project.sync`), both copies stay.

**The first save moves an unsaved project's media** out of its scratch folder. Windows can't delete a file that is open,
so whoever reads there must let go. The hash worker, the plan's decoder and the file audition are the engine's; a reader
outside it registers with `EngineApp::addScratchReader`. A job that is decoding can't be asked. Its file stays,
with a warning.

On Windows the directory itself can't be synced without rights we don't ask for, so a power cut can lose a rename
there that Linux and macOS would keep.
