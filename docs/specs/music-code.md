# Music code

A **score** is a short Lua program that writes a performance: notes with their own sound, MIDI, or a
drawing on a mixer lane. This page holds what other parts may rely on. How to write a score is in the
[guides](../../skill/guides/music-code.md), its functions and limits in the
[language reference](../../skill/guides/music-code-reference.md), and the arguments and results of each command in the
[command reference](../../skill/generated/engine/music.md).

Why it is built this way: [music code on the timeline](../decisions/0121-music-code.md).
Neighbouring specs: [arrays and recordings](music-buffers.md), [components and exported modules](music-components.md),
[scores and racks](music-racks.md).

## Words

One word for each thing, in the interface, errors and code alike.

| Word | Meaning |
|---|---|
| score | the program with its settings, as written |
| recipe | what a take or drawing keeps of the score that made it |
| take | one written performance on an item, audio or MIDI |
| drawing | an automation item that a score wrote |
| voice | a signal in a score, played by its notes. `instrument(name, signal)` names it |
| instrument | a named voice installed as a plug-in, or saved in an `.instrument` file |
| strike | one note as it sounds: an event of the score, or a test key |
| turn | an amount added to a knob for one strike |
| word | a name an instrument gives to a set of turns |
| recording | the audio item a score reads (`input`). The editor calls it Material |
| part | the MIDI item a score reads |
| lane | an envelope a score draws on, or one controller of a MIDI performance |

## What holds everywhere

1. **Playing never runs a program.** Playback, opening, undo, redo, branch replay, recovery and renders use
   the stored take or drawing. Only an explicit music command evaluates Lua.
2. **A score sounds the same every time.** On one build, the same source, settings, seed, recording, part and song
   context give the same samples, notes and points, whichever budget or number of threads was used. Platforms
   differ only as their math libraries do.
3. **A write is one undo step or nothing.** A command that fails, is cancelled or finds the song changed leaves
   the song, its files and the earlier takes as they were. Earlier takes always stay on the item.
4. **A score reaches nothing.** It has no files, clock, commands or other items; it sees only the context, one
   recording and one part, all chosen by the caller.
5. **An installed script is never trusted.** It is accepted when its voice, written again, gives the same bytes.
   So what a signal writes into a script must never change
   ([identity](#identity)).

## From a program to a performance

`music::compile` turns source and a `Context` (tempo and meter map, harmony, sample rate, position, length, seed,
control values, recording, part) into an immutable `Program`. `music::render` turns a program into audio. Neither
touches the engine; `host/engine/src/music/music_request.cpp` builds the context from a snapshot of the song on the
model thread, and everything after that may run on a worker.

- **Time.** Positions are quarter beats from the start of the source, not of a trimmed item. The two ends of an
  interval are rounded to frames separately, so touching notes stay touching through a tempo ramp. MIDI has 960
  ticks a beat.
- **Two times.** Lua runs once and decides the notes. A signal is a graph node that native code runs for every
  frame of every strike. A Lua `control` is a number; a `knob` is a signal.
- **Strikes are independent.** Each has its own oscillator, filter, envelope and random state, starting fresh.
  Noise and drift are keyed by the seed, the strike and the node, so adding a partial to a voice leaves its noise
  alone. Two uses of one node in a strike are the same samples.
- **Sharing.** Equal deterministic operations of a voice run once. Tracing and editing use the
  [order before that sharing](#addresses).
- **Level.** Gain, pan, master and a 2 ms end taper are applied to the dry strike; `send` feeds one shared echo and
  room. Nothing is normalised. The end of the item cuts every tail.
- **MIDI** has no sound of its own. Previews use a reference voice that follows the damper; `mix` plays it
  through the channel's instruments.

### One text for score and script

The band-limited edge of `saw` and `square`, the ADSR, `resonate`, the state-variable and one-pole filters,
`drift`, `formant` and `harmonics` are each written once, as `libs/music/src/*.inc`. The renderer compiles that text
and the script generator prints it. Two differences are intended: the score knows the release frame and ramps in
frames where the script ramps in seconds, and random sources draw from different generators.

What these keep, beyond their formulas:

| Operation | Promise |
|---|---|
| `travel(rate)` | A sum in double precision, read before the step: `travel(1)` is `t`. It never wraps, and runs on through the release and at negative rates |
| `wrap(x)` | In [0, 1), also where the subtraction would round to 1 |
| `resonate(drive, hz, ring, strike)` | One mode; `strike` is read at the first frame only. Changing pitch or ring keeps the stored energy. Bounded by the larger of the strike and twice the peak drive |
| `formant(hz, centre, width)` | Equal pitches stay in phase whatever their bands do. At most 65 harmonics |
| `harmonics(hz, weights)` | The weights are copied at the call. Two calls on one pitch stay in phase |

New energy of `resonate`, `formant` and `harmonics` fades out between 45 % and 49 % of the sample rate. Nothing
else limits aliasing: a raw `wrap` ramp or fast modulation can alias.

## Lua

Lua 5.4 with a small library (`libs/music/src/standard.cpp`). The rules that keep it exact:

- **No order or address leaks.** `pairs` visits numbers, then strings by byte, then booleans, and refuses other
  keys. `tostring` never shows an address or follows the locale. `table.sort` is stable. `math.random` and `rand`
  share one stream that starts from the seed.
- **Native work costs instructions.** Library functions charge the instruction budget for the elements and text they
  touch, and scans of tables have a budget of their own, holes included, so no call is a way around the limits.
- **Strings end at 4096 bytes**, however they are made. The allocator refuses a longer one. It measures Lua's own
  string header at build time (`libs/music/src/lua_internals.cpp`), so a literal of exactly 4096 bytes still works.
- **No catching.** There is no `pcall`, loader, metatable or coroutine. A missing name says what to write
  instead.
- An option table and positional options never mix in one call, and a wrong value names its option.

Lua is compiled as C++, so an error unwinds as an exception and runs destructors. A binding may own memory when it
fails. It must not catch every exception: Lua's own errors pass through as exceptions too.

### Loops that build their voice

A voice written inside a note loop makes the same nodes for each note. Above 32,768 constructed nodes the compiler
reuses an earlier node made by the same call with the same numbers and inputs, and above 131,072 lowered nodes a
root with the same shape plays the voice of the first (`Builder` in `libs/music/src/compiler.h`). Below those numbers a program compiles exactly as if this did not exist: same
addresses, seeds and edits. Reuse is keyed by the bytecode position of the call, so two equal calls on one line stay
apart. Noise and drift, and anything built on them, are never reused, and neither is a named voice; a loop of
thousands of those still reaches the limit.

## Replies

The replies of the score commands are structs with a schema each (`supple/engine/music_results.h`), encoded the same
for a call and for a job. The editor reads nothing else. A reader ignores members that a newer engine adds, and refuses
one that is missing or of the wrong type. A member that does not apply is absent, not null or empty; null is a reading
that was not finite. `operationName(op)` gives the name the interface shows for a stage or a source; for an operation without
one it is empty, and the stage's label serves.

## Budgets

A command that answers at once has the call budget, a job (`job: true`) the job budget
(`kCallBudget` and `kJobBudget` in `libs/music/include/supple/music/music.h`):

| | call | job |
|---|---:|---:|
| Lua instructions | 2 million | 200 million |
| Lua memory | 8 MiB | 256 MiB |
| render work, in node samples | 800 million | 64 billion |
| buffer work | 600 million | 12 billion |
| live buffers | 128 MiB | 512 MiB |
| length | 12 million frames | 300 s, at least 12 and at most 57.6 million frames |

- A budget decides whether a score is accepted, never how it sounds.
- `music.check` always reports for a job: `renderable` and `refusal` say whether one could render the score, and
  `needs_job` that nothing smaller can. A refusal by the call budget says so in its hint. A score that a call could
  only finish by collecting garbage more than 100 times counts as one that needs a job.
- A strike's work is its frames, release included, times its weighted nodes. `formant` weighs 16, `harmonics`
  2 plus half its entries, a component [by its size](music-components.md#in-a-voice), everything else 1.
- A single strike, a recording, one buffer and `buffer.render` keep the call's 12 million frames in a job too.

### Memory shared by jobs

All jobs of the process share one pool of 2560 MiB. A score within the call budget never touches it. A job reserves
its larger Lua memory, buffers and render memory at the moment it passes the call's, once collecting garbage no longer
helps, and fails with `music.busy` instead of waiting. Played buffers keep their share until the last program that plays them goes. A write gives
its share back when its file is written. The pool counts reservations, not free memory.

### Rendering on several threads

A score with more than one note and enough work renders its notes on helper threads. The calling thread adds them
in the order of the score, then applies the effects, so the sum is bit for bit the one-thread sum. The first
failure in that order is the one reported.

- Helpers of all renders together stay at two fewer than the cores, and at eight. A render that gets fewer than two
  runs on its own thread instead of waiting.
- Finished notes that wait for their turn hold at most the size of the output, from 64 to 256 MiB. A note that is
  larger makes the score render on one thread.
- `cancelled` is called on the calling thread only, without a lock held, at least every 2 ms.

## Takes

A generated take is an ordinary audio or MIDI take with a recipe: source, language, controls, seed, length, the
recording and part it read, and a hash of what the program wrote
([session model](session-model.md#where-generated-material-came-from)). `music.detach` removes the recipe and nothing
else.

### Writing

1. The request is resolved on a snapshot, on the model thread.
2. A worker (or the caller) compiles, renders, and writes the audio beside the media folder's files, synced and
   hashed.
3. The model thread checks that nothing the result relied on has changed: project, branch, folders, tempo map, song
   context, sample rate, the take, its span and loop, the recording's interval, the part, the instrument. A fader
   move or another job on the branch does not matter. Otherwise `music.stale`.
4. The file gets its name, `music-<hash>.wav`, and the internal `music.commit` attaches the take.

A file with that name is the same audio, so it is used as it is, and no publication ever replaces one.
`music.commit` verifies the file again and is the only thing replay runs.

A new take gets its own copies of the previous take's effects, envelopes and modulation, with the state a running
plug-in has at that moment. The commit records the order of those objects and the plug-ins, and replay refuses to
pair them differently. A trim, offset or stretch marker is translated through the old tempo map to the new one.
A take with processing cannot switch between audio and MIDI.

### Revising

An `item` or drawing owns its start and length; the caller changes the source, controls, seed, recording or part.

- **Saved controls** stay while the source does. A patch keeps those the player had moved, also when it changes their
  default, and lists the ones that no longer fit in `controls_dropped`; `music.revise` refuses to lose one. A new
  source starts from its own defaults. Setting a control to the current default lets it follow the code again. With
  `recall`, `controls` is what a draft remembers, used as far as it fits.
- **A patch** replaces literal pieces of the original text, all addressed in that one version. Each must match
  exactly once.
- **Guards.** `expect_hash` is the recipe, `expect_midi_hash` what plays now, `expect_input_hash` and
  `expect_part_hash` what the score reads. A mismatch is `music.stale`, before the program runs.
- **Several scores.** `music.revise` changes up to 32 named scores in one undo step, or none of them. It checks first
  unless `dry_run` is false. It never updates the scores that read what it changed; `pending_answers` counts them. The
  new audio of one revision is at most 32 million frames, or one longest take.

### Keeping a player's edits

With `edits: "keep"` a new version takes over what the player changed on the piano roll
([why](../decisions/0125-keeping-a-performance.md)). Three performances are compared: what the program wrote then, what
plays now, and what the program writes today. The first is stored beside the second from the first edit on, since
running the old program again could give something else.

1. A changed note is one the player removed and one the player added, whole: both velocities, channel, start, length.
2. Notes of the old and new program are paired by key, channel and start; identical ones first, then moves of up to
   120 ticks. A pair must be the only candidate both ways, with no rival within twice the distance.
3. The partner of a removed note is left out. An added note keeps its place; a new note it already covers is
   absorbed.
4. A guess is a conflict (`music.edits.conflict`, with the line): a removal without a partner but with a new attack
   within 240 ticks, or a new note that runs into a played one. Loops are compared across their seam.
5. A controller lane is the player's as a whole once any of it was changed, an erased one included; otherwise it is
   the program's. Halves of a fine controller, bank and program, and parameter messages each count as one lane.
   `code_lanes` gives chosen lanes back to the program.

The played period and system-exclusive messages stay. The result is a separate take whose reference is the new
program's own output.

### Copies of what a score reads

A recipe keeps a **copy of the part** and the **hash and interval of the recording**, so a score can be written
again after its source changed or went. The item they came from is kept only as a hint:

- `status` compares the copy with what choosing that item again would read: `current`, `changed`, `missing`,
  `unavailable`, or `detached` after a paste into another history. It never opens a file or runs code.
- Leaving `input` or `part` out keeps the copy. Naming the item again reads it anew. `saved:tk_1` and `saved:ai_1`
  borrow another recipe's copy.
- The recording is the signal the take reads, before its speed, gain and effects, within the item's edges and at most
  once around a loop. One that was only just made has no hash yet. The score's own job finds it out then, and gives it to
  the project, which is no step.
- The part is what the item plays: trimmed, unrolled, with harmony applied, before track effects. Turns are left
  out and counted. A pedal pressed before the item is not known.

### Drawings

A score with `curve` draws on one mixer envelope that the caller names. The result is an ordinary automation item.

- The original envelope stays below it. Covering one that changes needs `cover: true`.
- A drawing whose points were edited by hand, or that is pooled, is not regenerated: `music.stale` or a `blocked`
  reason instead. A take has alternatives; an automation item has only its points.
- Publication and replay check the points against the lane's range and the envelope they were drawn over.

## Listening

`music.preview` never edits the song, its media or the transport.

- **Alone.** The whole score, one `event` with its own noise and length, or a test `key`. A key plays the voice as
  a fresh instrument would: its keyboard settings, no pan, effects or item end.
- **In the mix.** The result is applied to a private edit and rendered through the song, with the plug-ins' stored
  state. It is the edit a write would make.
- **On the device.** The newest audition wins; Stop also beats one still rendering. The version of the song is
  checked again before it starts.

### Trying a word

With `event` and `word` a strike plays with the turns of that word instead of its own, after the score was
scheduled, so Lua cannot tell. The reply can offer the edit that would write it (`word_edit`). It is offered only
when the edited source, compiled again, gives exactly that strike, and changes no other strike except through the
same written note. Otherwise it gives a reason.

## Inside a note

`music.trace` measures one dry strike, operation by operation. It has the strike's real pitch, touch, noise and
release. The readings are the raw signals; listening to one goes through the strike's level and pan.

### Addresses

A stage's address covers the source and the wiring before equal operations are shared, so two calls that sound the
same can be told apart. It survives turning a knob. After an edit that could make it mean something else it fails
with `music.trace.stale`.

- `tap` plays a stage that carries sound; a pitch or envelope is a reading only.
- `without` bypasses a filter, driven resonator or `tanh`, or mutes one input of a sum. Everything else runs on, so
  noise keeps its place, and a second use of the input stays.
- Both only ever lower the level, and say by how much.

### Changing one stage

`swap` tries another oscillator or filter, or new levels for single harmonics. The source stays the only truth:
the change is made in the text, compiled again, and accepted only when exactly that operation changed (both sides, if
stereo) and nothing else in the voices, notes, controls or mix did. Up to four calls on the line are tried. A call that
makes several operations is refused with `music.stage`. The reply has the patch and every note and instrument it
reaches. A harmonic keeps its phase, and only a list written in the call can be edited.

## Instruments

`music.instrument` takes one named voice out of a score. Only what the voice reads goes along: its signals, knobs
with their present settings, key maps, words and keyboard settings. What the score had already decided has become
numbers. A voice that plays a [buffer](music-buffers.md) cannot leave the score.

`voiceSource` writes the same voice as Lua again, one `local voice = instrument(...)` without notes. Every export and
every read is checked by a round trip: compile the text, write the script, compare the bytes.

### Identity

The plug-in id and script name are a digest of the script's exact text. So:

- Any byte a signal writes is fixed for good; tests pin the scripts of a few voices. A changed help text
  would orphan every installed instrument.
- A digest of the words, and of the components the voice runs, is part of the text, so two instruments that differ
  only in those stay apart. A voice without them has no such line.
- Different settings of one voice give different defaults, and so another id. The old definition stays.

The script library keeps `<name>.cpp`, the Lua as `voice.lua`, and for a sampler `material-<sha256>.wav`. Without a
matching `voice.lua` an instrument plays but cannot be edited. A script edited by hand is never overwritten.

### Recordings of a sampler

A project names a sampler's recording by content, `sample:<script digest>:<recording digest>`, and never by path.
The engine finds the file in this studio's library, or else in a script folder of the open project, when it applies the
patch, and hands both in-process and bridged players the same absolute path. The path of a recording in a library is
recognised by its folder and file name. A path from another studio is never opened. An ordinary file that the user picked for a parameter keeps its path.

- A link in place of the script's folder or the recording, a file that is too large and one with another digest are
  refused.
- The file is hashed off the audio thread, and again only when its identity, size or times change.
- An install writes it in the job, beside the script's folder; the edit only gives it its name.
- A captured patch has the reference back in place of the file name, so freezes, presets and templates carry it too.
- If a recording or patch cannot be loaded, that player leaves the pool: a freeze or copy must not keep what it played
  before. Restoring the file and running `music.bring` retries it, and so does a patch that names another recording.
- A live capture is refused when the player's recording is not the one the song names.
- Players that were missing start together after an install. Neither the project file nor its history changes.

### Reading and revising a playing instrument

`fx` reads the voice from a track or a rack, with the knobs as they are now. A knob under automation gives its stored
value. A patch with modulation routes inside the player is refused, since the voice cannot hold them. `fx_hash`
guards everything that follows.

`target: "fx"` puts a changed voice under the same effect id. Each envelope, route, learned controller, cable and
turn on that player must find its knob again with the same key, name and range, active or not; otherwise
`music.connected` names it. Chain, label, wet level and notes stay. The internal `music.instrument.commit` carries
the fingerprint of the sound it replaced: replay merges with mixer changes and conflicts with another change of the
sound, from whichever branch it comes.

### Instrument files

An `.instrument` file is canonical JSON (`supple.instrument/1.0`): the voice's Lua, its seed and, for a sampler, the
whole recording interval as float WAV. It is created once, never replaced, and read as one version. From a file only
the Lua is used: the voice is compiled in an empty song and extracted anew, and must have one voice, no notes, and a
recording exactly when it reads one. Paths, ids and scripts in a file mean nothing. 123 MiB at most: the longest
recording a voice can read, 12 million stereo frames, fits.

### Taking a project to another studio

`music.collect` writes the project's generated instruments into `<media>/instruments`, and `music.bring` installs
them in the studio that receives it. `project.collect` uses the same steps.

- Both cover the heads of all branches, with inactive takes, clips and frozen channels.
- Both check first. The plan's hash covers the uses, the files and the destination; publishing needs it back. A
  recording that would leave the studio needs `include_recordings`.
- Collecting stores each instrument as installed, not with the channel's settings, so its id stays the one the song
  asks for. The settings are in the song.
- Bringing never edits the song. Opening a project never installs anything.
- Files are only ever created. After a failure the ones written are correct and are used by the next try.

## The source library

Programs are plain UTF-8 `.lua` files in the user's music-code folder. Reading, listing and saving never runs one,
and a take holds its own copy, so changing or losing a file changes no song.

- A first line `-- @music {…}` may hold settings; fields this build does not know survive a save. A line with only
  `-- @example` ends the part that is meant to be reused.
- Replacing other contents needs `expect_hash` of the file. The old bytes go to `.history/<hash>.lua` first. Saves of
  several programs are serialised by a lock that a text editor does not take.
- Links are refused, for files and folders. Names may not differ in case alone.
- A recording or part is never saved, only that the program uses one.
