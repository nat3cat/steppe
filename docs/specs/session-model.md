# The session model

What a project is made of, how it changes and how it is kept: the objects and their ids, what must always
hold, versions with undo and branches, and the project file. Why it works this way is in
[ADR-0008](../decisions/0008-session-model-undo-branches.md) (versions) and
[ADR-0009](../decisions/0009-text-formats.md) (the file format).

| Part | Where |
| --- | --- |
| the object types, ids, the session and the one way to change it | `host/engine/model/include/supple/model/objects.h`, `ids.h`, `session.h` |
| every field: its name in the file, unit, range, default and meaning | `host/engine/model/src/schemas.cpp` and the other `*_schemas.cpp` |
| what must hold | `host/engine/model/src/session_check.cpp`, `numeric.cpp` |
| versions, undo, branches, merging, the history budget | `host/engine/model/src/versions*.cpp` |
| the file: writing, reading, migrating, repairing | `host/engine/model/src/project_json.cpp`, `project_file.cpp`, `migration.cpp`, `project_repair.cpp` |
| transactions of commands | `host/engine/src/app/edit_history.cpp`, `host/engine/src/commands/command_validation.cpp` |
| the open project's file, autosaves, unsaved projects, recovery | `host/engine/src/app/project_file.cpp`, `autosaves.cpp`, `scratch_session.cpp`, `left_sessions.cpp`, `autosave_recovery.cpp` |

This page does not list fields or commands. The schemas describe the first and
[the generated reference](../../skill/generated/engine/index.md) the second. Three kinds of objects have pages of
their own: [racks](rack.md), [envelopes, modulation and VCA levels](automation.md), and
[scenes and clips](launcher.md).

## Objects

| Id | Object | Belongs to |
| --- | --- | --- |
| `tr_` | track: a mixer strip | its parent strip; `tr_0` is the main master |
| `gr_` | track group, perhaps with a VCA | the project |
| `it_`, `tk_` | item, take | a track; an item or a clip |
| `md_`, `mi_` | audio file, MIDI sequence | the takes that name it |
| `fx_` | plug-in instance | one chain, or one plug-in module |
| `sd_` | route: a send, a key, a hardware or rack input | the project |
| `en_`, `ai_` | envelope, automation item | what it moves; its envelope |
| `rk_`, `mo_`, `cb_` | rack, module, cable | a channel; its rack |
| `mr_` | modulation route | the project |
| `sc_`, `cl_` | scene, clip | the project; a channel and a scene |
| `tp_`, `ts_`, `cx_` | tempo point, meter change, key or chord point | the project |
| `mk_`, `rg_` | marker, region | the project |

- **Every object is found by its id.** Collections are maps in id order. An order that matters (a strip's children,
  a chain, an item's takes) is a list of ids in the owner.
- **An id is never given out twice** along one line of versions, also not after an undo. `project.next_ids` holds the
  counters. Two branches can give the same id to different objects; [a merge](#merging) renumbers.
- **Each object carries the version that last changed it.** Merges compare by it.
- **A new collection cannot be forgotten.** `forEachCollection` names every member of `Session`, and the switches
  over `Kind` have no default, so leaving one out does not compile. A test writes one object of each kind to check
  the lists a compiler cannot see.

Notes, envelope points and stretch markers are not objects. They are lists inside their owner, and an edit replaces
the list.

## Time

**A position is in seconds or in beats**, as its timebase says. An item's timebase is its own, or its track's, or the
project's. With `beats` it starts and lasts in beats, with `time` in seconds, and with `beats_position` it starts on a
beat but lasts in seconds. A beat is a quarter note, whatever the meter.

**Audio in beats is stretched with the tempo**, if the command that changes it is told so (`audio: "stretch"` of
`tempo.set` and `transport.playrate.apply-to-tempo`; the interface says it). Every beat of the item then plays the audio
it did, at the same pitch if the take keeps it, and its fades are as many beats long: the takes get another `playrate`,
and stretch markers where the tempo changes inside the item, or inside another that plays a file of the same recording
at that time. A loop has none, nor has a take that is transposed by its speed, so they are stretched evenly, with a
warning. Without the argument audio keeps its speed, and `tempo.audio` names the items that no longer last as long as
their audio did (`model::followTempo`, `host/engine/tests/edits/test_tempo_follow.cpp`).

**The transport's places are in the project's timebase.** With `beats` the loop, the punch range, the position and the
one that stop returns to stay on their beats when the tempo changes, also while the song plays (`TransportControl`,
`host/engine/tests/app/test_tempo_places.cpp`). Their beats are taken where they are set, so a tempo that goes back and
forth moves nothing. While a take is recorded everything stays at its seconds, because that is what it counts in, and the
ranges move afterwards.

`supple::time::TimeMap` (`libs/timeline`) converts. A ramp changes the tempo linearly in beats, and both directions
have a closed form. Positions become samples only when a plan is made, by `round_half_even(seconds × rate)`. Before
that nothing is rounded, so a session at another sample rate is the same session.

**A grid counts from each bar's start** (`supple::time::BarGrid`), for snapping, for quantizing and for the lines drawn, so
every bar line is on it whatever the meter. A step that does not divide the bar leaves a short one at its end: quarters in
7/8 are at 0, 1, 2, 3 and 3.5. `midi.edit` and `audio.quantize` can count from beat 0 of the song instead (`grid_from`), as
a step recorded without the argument did.

Every edit checks that positions, ends and lengths stay finite and countable: as bars, and as samples at the project's
rate and the device's, with room for blocks, render-ahead and compensation (`model::validateNumeric`).

## Strips

A track is a mixer strip of one of three types. [ADR-0019](../decisions/0019-console9-strips.md) says why.

| Type | Fed by | Holds |
| --- | --- | --- |
| channel | its items, its input, its rack | items, chains, record settings; never children |
| buss | the strips below it and sends | a chain |
| master | the strips below it and sends | a chain; its own printed audio, after everything else |

- **The strips form a tree below the masters.** Every other strip has a buss or a master as its parent. Moving a strip
  below itself is refused.
- **The first two channels of a strip are the mix**: they go through the fader, the pan and the parent send. Channels
  3 to 128 are reached only by routes and plug-in pins ([ADR-0020](../decisions/0020-auxiliary-channels.md)).
- **Mono and polarity sit between the inserts and the fader**, on every strip. They may not sit between a console's
  encode and its decode, and mono has to come before the pan so that a mono strip can still be placed.
- **A track records from one input**: a hardware channel, a MIDI device or a rack's Out. Choosing one drops the other.
- **A rack send** goes from a rack's Out to a buss or a master. It has a level and a mute and nothing else, is never
  encoded, and follows the mute and solo of the rack's channel.
- Colours, hidden and folded strips are in the project because the user chose them. Merges ignore them.
- **A copy of a strip plays by itself what the original does** (`track.duplicate`): its chains, items, clips, racks and
  their Outs' sends, its key inputs, envelopes and modulation, and below a buss the whole tree. Strips copied together
  refer to each other's copies. The copy joins the same groups; a group whose tracks are all copied is copied itself.
  What others send into the strip, and what its racks modulate elsewhere, is not doubled. A rack's Out that is the one
  input of a track outside the copy stays with the original, and so does what goes into a frozen track, whose print
  takes nothing more; `track.not_copied` says so.

## Groups

A group does two separate things ([its levels](automation.md#vca-groups) are in the automation spec).

**It links edits.** A change made by hand to a linked attribute of one member goes to the others: levels by the same
number of dB, pans by the same number of points, switches by value. Overlapping groups act as one. The change is one
undo step. `bypass_groups` leaves the others alone. Automation that plays never spreads.

- A member at −∞ stays there, and raising a silent source moves only the source, since there is no difference in dB
  to pass on.
- Linked items are those whose start and end fall on the same samples, on the same lane. Nothing else is guessed: not
  the nearest item, not a transient. What is inside a take is never linked.
- A linked item that is locked refuses the edit for all.

**It can carry a VCA**, whose level the members take on without their own faders moving. VCAs can control others, but
not in a circle, and at most 32 can reach one track. Suspending a group stops the linked edits, not the VCA.

Items also have a `group` field. It is a token with no meaning to the model, and unrelated to these.

## Items and takes

An item is a place on a track. What sounds there is its active take. The other takes wait.

- **A take belongs to one item or one clip.** A MIDI source belongs to one take unless it is `pooled`; then an edit
  through any take reaches all of them. Audio files are shared freely, since nothing edits them.
- **An item can be locked.** Then everything that would change it, its takes or its notes is refused with
  `item.locked`. Copying it is allowed, and it keeps its beats and their audio when the tempo changes.
- **Overlapping items on a track are summed.** A crossfade is two items that overlap, each with its fade.
- Lanes are stored, but nothing plays or shows them.

**A take reads its source** from `start_offset`, at `playrate` source seconds for each second of the item. Stretch
markers, if there are any, map item seconds to source seconds instead: linearly between two markers, and at the
playrate outside them. In an item that loops they are those of [one pass](playrate.md#warp). Takes that share a warp
(`warp_peers`) change together. The master playrate acts after all this.

### Where generated material came from

A take can hold the program it was made by (`music`, [music code](music-code.md)) or the rack it was captured from
(`rack_capture`, [racks](rack.md)), never both. An automation item can hold a program too.

- **It is a record, not a source.** What plays is the take's audio or notes. Opening and playing a project never run
  the code and need no interpreter. A language this build doesn't know is kept.
- **`output_hash` is what the program made.** A source that was edited since no longer matches it, and that is allowed.
  For audio it is the hash of the file; for MIDI, of the source's compact JSON with `pooled` false and without
  `music_base`; for an automation item, of its `source_length` and points.
- **`music_base`** holds the notes as the program made them, beside a source that was edited by hand. A new performance
  can then [keep the edits](music-code.md#keeping-a-players-edits).
- **`input` names the recording the program read**, by the hash of its bytes and a range of frames. The take plays
  without it.
- **`part` is a copy** of the MIDI performance the program read. Making it again reads the copy, so it depends on no
  other item. The order of its events is checked, never repaired.
- An item id in either is a hint to where it came from. The item may be gone.
- The record belongs to the take. Copies carry it, and pieces with different records do not join.

### Turned knobs

A note can turn knobs of the instrument that plays it, for itself alone, as an offset from wherever the knob stands
([ADR-0133](../decisions/0133-playing-a-turn.md)).

- **The note owns the turn.** It carries the knob's key, name and range, not the instrument's id. An instrument with an
  equal knob takes it. One without leaves it on the note, which plays plainly.
- A note turns at most eight knobs. Two notes that are equal in all but their turns are two notes.
- **History records numbers.** An edit by a word of the instrument's vocabulary is kept as the turns it set, so that a
  merge needs neither the instrument nor its script.

### Comps

A comp plays one take here and another there. **It has no object of its own**: it is adjacent items on one track that
hold the same takes in the same order, each with its own active take. Splitting an item and choosing another take in
one half already makes one. So nothing in the engine knows of comps, and every edit of items works on them.

`model::compRun` finds the pieces. Two items continue each other when they touch or overlap, agree in lane, timebase
and takes, and **every take plays the same source position on both sides of the seam**, to the sample. A copy placed
right after the original therefore isn't part of its comp. Audio may overlap; MIDI has to touch. When two items could
be the next piece, it refuses instead of guessing.

`take.comp` cuts a run into the wanted spans:

- **The result depends only on the spans and the seams that are kept.** It first takes the crossfades out, joins
  neighbours that are one piece cut in two, cuts where the take changes, and puts crossfades in. Calling it again
  changes no byte, and moving a seam five times leaves no slivers.
- **A crossfade sits in the middle of its seam** and never uses more than half of the piece on either side. MIDI and
  takes with envelopes get a hard cut, with a warning.
- **Seams the call does not touch stay as they are**, with hand-set lengths and shapes, unless a crossfade is given.
- **An edit group is comped together** with the same spans and take numbers. A member without items there, or with a
  single take, is skipped and named. A member that has takes but cannot follow refuses the whole call before anything
  is written.
- `take.comp.get` reads a comp back so that giving its answer to `take.comp` rebuilds it, byte for byte if all its
  seams are alike (`uniform`), to a sample if its audio was stretched to another tempo since.

A crossfade of an item placed in beats is stored in seconds. After a change of tempo that keeps the audio's speed the
two no longer fit, until `take.comp` runs again. `host/engine/tests/recording/test_take_comp.cpp` holds all of this.

## Routes

A route is an edge from a strip, a device input or a rack's module to a strip, a plug-in's key input, a rack's module
or a MIDI output. Parent sends are not routes, and a master's hardware outputs are its own (`hw_output`).

- **A route carries audio or MIDI, never both.** A MIDI route has none of the audio controls.
- **Audio enters a channel only as its record input.** Sends go to busses, masters, keys and racks.
- **No circles.** Every edit that adds an edge checks parent sends, routes, racks' notes and modulation together
  (`model::SignalPaths`) and names the circle it would close.
- `tap` says where a send listens: before the chain, before the fader or after it. For MIDI, everything after the
  chain hears what the chain's plug-ins made of the notes.
- A port that is missing keeps its route. The engine warns and plays without it.

## Plug-ins

**A plug-in's settings are its patch or its state.** One with [semantic
parameters](semantic-params-extension.md) has a patch, which can be read, compared and merged. Any other has an opaque
state, kept as a blob by its hash, and the last values of its parameters. Those values are only for display; the state
is what counts. A version holds the states that its plug-ins have and those that its own step names, for a merge, and the
file has those of the versions saved in it.

A plug-in that is missing here, or of an unknown format, keeps everything and passes audio through. The project
survives being opened on another machine.

### Plug-in parameter references

Envelopes, modulation routes, cables, learned controls and `fx.param.set` name a parameter in the same way, through
`detail::resolveParam`:

- **Accepted** are, in this order: a semantic key; a decimal id without leading zeros; the name shown, in any case.
- **Stored** is one spelling: the key when a key describes the parameter, else the id. So comparing two stored
  references compares the parameters.
- **An ambiguous name is refused**, with the ids to choose from.
- **Values belong to the spelling.** With a key they are in the unit of the schema, with an id or a name in the
  plug-in's own range. `env.add` converts when it stores a key for something that was given by id or name.

A file may hold other spellings. They play, by the same rules, with the first match when ambiguous. Opening warns
(`param.unresolved`, `param.ambiguous`, `param.spelling`, `env.duplicate`), because lookups by parameter, and so
writing automation, do not find them. A missing plug-in's references are not checked.

## Edits that print, join or cut sound

Items can be printed, joined, quantized and written to a file. What the results may differ in, and what they may not:

| Command | What it makes | What stays outside |
| --- | --- | --- |
| `item.consolidate` | one item per track, from the first start to the last end; for audio a print of the takes with their FX, envelopes, warp, fades and gain | the track's own FX, fader and sends, which go on acting on it |
| `item.mix-to-track` | a new muted track with one file, the sum a buss of those channels would hear | sends, busses, mutes and solos; the originals stay |
| `item.apply-fx`, `item.render-fx` | a print of a take through FX; the second of many, in the background | the rest of the track |
| `item.export` | a file of what the item covers: the source's own samples, or the notes as they are played | gain, fades, pitch, FX; warp and rate only decide the span |
| `item.heal` | the item that a split or a slice cut apart | it renders nothing |

- **A print ends where its items end.** The tail of an effect is cut, so that its length is that of what it replaces.
- **A print doesn't contain the master playrate**, because it plays under it.
- **Long prints render first and commit later**, as one step. Both ends compare the material (`itemEditFingerprint`)
  and what the render heard, and refuse to commit when it changed ([bakes](automation.md#when-an-edit-takes-or-copies-a-route)).
  Merging a branch uses the printed file again and renders nothing. It is refused if the target changed what the file
  was made of. The branch's own state from before the print tells that too, since another build may have described the
  same material otherwise.
- `item.heal` undoes a cut and nothing else. The pieces must read one source continuously, to the sample, and agree in
  everything but their edges. The exception is the overlap that slicing made, of at most 50 ms of the recording.
  Anything else is refused with the advice to consolidate.
- **`item.split` can look for a zero crossing**, at most 100 ms back, in the audio as the take plays it. In silence, or
  without a crossing, it cuts where it was asked. History keeps the beat it found, and so a merge need not search.
- **A split, a trim and a change of rate leave the sound where it was**: they move the source offset and the stretch
  markers with the item.

**Hits are stored, not found again.** `take.hits.detect` listens in a job and commits positions in the source. They are
used only while the source is the one they were found in. `audio.quantize` then moves them to the grid, by one warp map
for all takes that belong together, or by cutting all of them at the same times. The map of a loop has the hits of one
pass, and the pass itself ends on the grid too, so that every pass is on it. Of hits that belong on one line the nearest
goes there and the others move with it. One that belongs on the item's start is put there. One that is there already
stays, as does one that belongs on the item's end or outside it. The answer lists the hits that are not on the grid.

## The song's context

`cx_` points say which key and which chord hold from a beat on ([ADR-0095](../decisions/0095-song-context.md)). There is
at most one of each type at a beat. Before the first there is none. A chord point can say "no chord from here".

**The names are data.** A key or chord written by a later build is kept, reads as unknown and is refused only where
someone enters it. Grammar, spelling and the lead sheet are in [harmony](harmony.md).

A region is a section of the song unless `section` is false. The section at a beat is the one that starts latest
there.

`context.write` changes only the points that differ, and history records those steps, not the text. Two branches that
wrote different bars therefore merge.

## What must hold

**An invariant that fails is a bug in a command** (`model.invariant`, with the path of the object). Commands check
first and answer with their own errors. `checkInvariants` runs on every commit and every load. Besides the rules above:

- every id that is named exists, and is owned once where it has an owner;
- there is a tempo point at beat 0 and a meter at bar 1;
- points are sorted, and counters are past every id in use;
- the limits in `objects.h` are kept.

**One wrapper stands around every edit command** (`addChecked`). In order, it

1. refuses an edit of what is [frozen](render.md#freeze), and checks every linked item before the first is touched;
2. runs the command, and then the same edit on each linked item;
3. removes modulation routes that lost an end, with a warning, and refuses an edit that closes a circle or passes the
   limit;
4. checks numbers and groups, so that a script that catches the error sees it at the command that made it.

What an edit reaches beyond the object it names is declared where the command is registered (`EditPolicy`).

## Changing a session

A `Session` is a value. Readers on any thread hold a pointer to one and never see it change.

`EditTxn` is the only way to make another. It works on a copy that shares every collection until the first write to
it, gives out ids, and notes what changed. Removing an object removes what cannot exist without it: its envelopes,
the routes and cables into it, its modulation. `commit()` checks and returns the new session.

Because untouched collections stay shared, "did this change?" is a comparison of pointers (`IdMap::sameStorage`).
Diffs, [live edits](engine.md#editing-a-running-plan) and the memory count all rest on it, so code must not copy a
collection it does not change.

## Versions and undo

Each committed transaction is a version: the session, its parents, the commands with their resolved arguments, and
who made it.

- **A transaction is one undo step.** That is one command, or one `batch`. A step inside it that fails is taken back
  alone, and the others stay. Queries inside see the steps before them.
- **A gesture is one step.** Consecutive edits with the same origin and gesture replace the head.
- **Undo moves the head** to the parent, and redo forward again, until a new edit.
- **What an edit did outside the session is undone with it**: files it wrote, automation it recorded
  (`EditHistory::onRollback`, `Companion`).
- **Every move of the head emits `session.changed`** once, with the version and the branch. It does not say what
  changed. A client reads again what it shows.
- A finished hash of a media file is written into the versions that name it. That is not an edit.

**History has a budget** (`history_budget_bytes`). Beyond it the oldest steps are joined into "earlier history".
Heads, points where branches part, redo steps, versions that a render or a clipboard holds, and those that a paste
copied from which some branch or `main` still lacks stay exact, even if the budget is passed. Two steps are joined only
if every branch that has one of them has both. Shared data is counted
once. While `main` is the only branch, no merge can ask for the states that only the joined steps named, and they go.

## Branches

A branch is a name for a version. It has its own head, its own undo and its own id counters. `main` cannot be deleted.
A new one can start at any version that is still there, also at one whose branch was deleted.

### Merging

If the target has nothing that the branch lacks, it takes over the branch's head. Otherwise the branch's steps that the
target lacks run again on the target, one by one:

1. **Ids that both sides gave out are renumbered.** Only arguments that a command's schema declares as ids are
   rewritten. A track that is *named* `tr_1` keeps its name.
2. **The step is a conflict** (`concurrent_edit`) if it changes a field that the target changed too, or an object that
   the target removed, unless both made the same change or [both have removed it](#both-removed-it); and if it removes
   something that the target changed or added, as an item on a track that the branch removed.
3. **It runs, and a failure is a conflict** (`invalid`), unless [its result is taken over](#steps-taken-over).
   A step whose plug-in on this side has another parameter under the same name is a conflict too.

**A step does what it did on the branch.** A value that its command set to what it was there already changed nothing, so
the target keeps its own, and with it whatever would have followed: an item that `item.set` names with its old position
stays where the target has moved it, and so do its takes' automation and the items of its group. Each command says which
of its arguments are such values (`cmd::Sets`), or that it does so as a whole, like `fx.move`. If a step reaches further
on the target than it did on the branch, the merge runs it on the branch's own state without the values that may have
been so, and leaves out those without which it comes to the same there. A command that is left out whole stays in the
record as `passed`, so that merging on through another branch leaves it out too.

What was one batch there is one transaction again, since it may do in several commands what [the rules](#what-must-hold)
allow only together. A command that makes an object only in some cases, like `take.extract`, goes by what it made itself
on the branch and not by what the whole step made (`RecordedTxn::makes`). A step that an older build recorded says so
(`minor`, the project version of that build), and where a command does something else by now, the merge keeps what the
branch has.
Before 2.30 a plug-in that moved to another track kept its pins.
Before 2.32 a loop didn't play its stretch markers, the copies of a warp bundle were no bundle, each part of a warped take
that was cut was stretched by itself, and a comp cut warped takes hard. Before 2.33 a take that didn't keep its pitch
didn't play its stretch markers either, a gain on MIDI that the track's instrument plays wasn't heard, a plug-in's state
didn't say which of its values an envelope had moved, an automation item made of what played had other points, an
item that was moved or copied left the automation of its takes' plug-ins where it was, what was drawn on a take
stayed where it was when the sound under it moved, and a send before a channel's effects carried neither the channel's
items nor its channels past the pair from there
(`host/engine/tests/edits/test_merged_steps.cpp`). Module types have other sizes and ranges in other builds, so a module
that a step of an older one placed stays where the branch has it, while the rest of the rack is as it was there, and a
cable that was made without an amount keeps the one it got.

**A plug-in goes between the same others in its chain as on the branch**, whatever its number is there: a chain may have
more on the target. What the target had keeps its order (`host/engine/model/src/replayed_chains.h`). A move that finds
the plug-in there already is noted as one (`moved`), and moves it where the target is merged further.

**What the program chose for a new object is not a change**: a free place for a rack module, a track's name and color.
It may be otherwise where the step runs again, and a later step that sets it does so there.

**A step that copies, copies what is there.** A split takes every take of its item along, with its effects and
automation, and so do a comp, a duplicate, a paste and a new version of a take that code made. If the target has
recorded another take by then, that one gets its copy too, and what the target has removed gets none. A merge tells the
copies by what each is a copy of (`Created::of`), so the branch's later steps find theirs. One that uses a copy that
this side lacks is a conflict, unless the branch has removed that copy by now. The step's record names the copies that
only this side has (`extra`), and they go along when it is merged further. A copy that it lacks has a name there all
the same (`absent()`), one that no object gets: when the target is merged into a third branch that has the copy, a
step that removed it does so there (`host/engine/tests/edits/test_merged_copies.cpp`).

A conflict stops the merge and leaves the target as it was. It names objects as the target does.

**Branches can be merged in any order and as often as one likes, and have every step once.** A step that ran again says
which version made the edit first (`edit`, with the number of objects it created). So a merge knows the steps that both
have, also where each had them from a third branch or from the other, and keeps the names they have on the target.
Conflicts are looked for only in what the target did itself.

**Such common steps may lie between the branch's own.** On the target they came first. If that makes a difference, the
target takes the branch's line over and its own steps run last, as if it had been merged into the branch before; then the
result has the branch's ids and undo. A merge finds that out by comparing what the common steps and those before them
changed with what it is on the branch (`host/engine/model/tests/test_random_merges.cpp` merges branches in random order).
Where the target would lose a copy that only it has, the merge is a conflict instead.

**A merge that takes the branch's line over may give the target's own objects other ids**, and so may a switch to
another branch. `branch.merge` lists them as `renumbered`. Whoever holds on to an id asks what the object is called now
(`VersionStore::correspondence`): a recording and a pass of automation that are under way, what was launched, a running
render's destination, what the windows show and have selected, the clipboards, a text being typed and what a dialog or a
prompt is about.

**Undo takes a merge back step by step**, as it was run.

A command whose result depends on more than the session records what it decided: a random choice records its values, a
pass of automation its points, a recording its takes and punch range. **A name whose meaning lies outside the project is
recorded with what it meant**, since the file, the preset, the library or the plug-in may be another one by the time of
the merge: an audio file as the source it became, a MIDI file and an opaque state by its hash, whose bytes the kept
versions have, a preset or template of an FX, a chain, a track, a rack, a module or a render with what it held, and a
plug-in or module type by its id (`host/engine/tests/project/test_merge_names.cpp`,
`host/engine/tests/edits/test_merged_imports.cpp`). A step that recorded only a file's path takes the source, or the
notes, that the branch got from it. If the same step has changed those notes since, it reads what is at the path.

**A step must be safe to run, whoever wrote the file.** `EditHistory::replayable` admits only known edit commands with
valid arguments. Rendering, saving and everything else that is an action never runs from history. A replayed edit
writes files only inside the project's own folder, never through a link or over a file, and installs nothing in the
user's libraries. A merge that fails removes the files it made. A test pins the list of edit commands, so a new one
has to be looked at.

Reading is not restricted. A step may read a file the user can read, as the project's media do.

#### Both removed it

If the branch has removed by now what the target has removed too, the two agree, whatever the branch did to it before.
Its commands about that object are left out and stay in the record as `passed`. Of a command that names several objects,
or takes others along, only what the target still has is removed: an item that is linked to the one both removed, the
rest of a track. What else went with it counts as well, such as the take that is heard after the one that was removed
(`host/engine/model/src/replayed_removals.h`, `host/engine/tests/edits/test_merged_removals.cpp`).

It stays a conflict where one side has removed what the other goes on using: the right half of an item that the target
removed and the branch had split before it removed the left one, or an item that the branch moved off a track before
both removed that.

#### Steps taken over

A step that can't be run again to the same end is taken over by its result (`host/engine/model/src/step_result.h`): the
target gets the objects that it made, the fields that it changed, and what it added to a chain or another list or took
out, with the states of its plug-ins. New modules that would lie on one that the target has put there go to the right
of all in its rack. The rules for conflicts and [what must hold](#what-must-hold) apply as to any step. A command asks
for it where its result depends on something that its arguments don't say (`EditHistory::unrecorded`):

- `rack.paste` pastes what was copied when it ran.
- An older build recorded a preset, a chain or a template only by its name, and a random draw without its seed.

A step is also taken over if a module type or a plug-in that it needs is not installed, which the branch has all the
same, or if an older build let it do what is refused by now: before 2.30 a send kept channels that its new destination
lacks (`host/engine/tests/edits/test_taken_steps.cpp`, `host/engine/tests/project/test_merge_names.cpp`).

## The project file

The file is one JSON document, `supple.project/2.35`. Equal sessions give equal bytes. Fields at their default are left
out. Sound, plug-in states and text are inside; audio files are beside it. A save that would write more than
`kMaxProjectBytes` (8 GiB) is refused, so that whatever was saved opens again.

**The document is always `main`.** What else the project has is in a `branches` section at the end: the branches, and
the versions that merging and undo need, each as its difference from `main`. A program that knows nothing of branches
reads the rest and is right.

**Long lists are rows**, one to a line, so that a text comparison shows single notes:

| list | row |
| --- | --- |
| notes | `[start, length, channel, pitch, velocity, off_velocity]`, in ticks, channels from 1 |
| controls | `[tick, kind, channel, number, value]` |
| envelope points | `[position, value, shape, tension]` |

A note that turns knobs of its instrument ([ADR-0133](../decisions/0133-playing-a-turn.md)) has a seventh cell,
`[[knob, amount], …]`, which counts into the sequence's `knobs`. A program that doesn't know it refuses the note, and so
cannot lose it by saving.

**What a file keeps of the history:**

- By default it keeps every branch's head and its steps since the last that `main` has too, with the versions they
  pasted from, so that it can still be merged and undone. Of `main` it keeps the steps that a branch lacks, in the same way, so that
  they can be merged into it. `main`'s own undo is dropped, unless the save asks for it (`history: true`).
- If the section is damaged, or `main` was changed by another program (its hash is stored), `main` opens alone with a
  `project.history` warning. The first save over that file keeps a copy of it (`<file>.pre-branches.bak`).
- Every saved step is checked before anything opens, as above.

### Other versions of the program

- **A newer minor version** opens with a warning. Fields it doesn't know are dropped with a warning; whole sections it
  doesn't know are kept.
- **An older 2.x** is brought up to date when it opens. A 1.x is refused.
- **A file that passed through an older build** may have lost counters or the ends of routes. Counters are derived again
  from the ids in use. A modulation route or a clip that lost what it names is dropped with a warning that says which.
  Everything else that is wrong refuses the file.

What a file older than a version needs is in `migration.cpp` and nowhere else, but for the steps of its branches
([merging](#merging)) and the word about MIDI items (`midi/item_edges.cpp`), which needs to know what they play. What
the head of a branch lost by it, and `main` didn't, is said with the branch's name:

| Before | What it had | What it becomes |
| --- | --- | --- |
| 2.2 | anything under `groups` | kept in `extensions`, inactive |
| 2.4 | a master's route to hardware channels | the master's `hw_output` |
| 2.9 | a rack whose Out lost its channel to a keyboard | the Out connected again |
| 2.9 | one pan law, and a loss at every sum | the -3 dB law, with a warning about the level |
| 2.9 | a take's pan by that law | the balance and gain that sound the same; a warning for one with an envelope |
| 2.10 | a chain in which one plug-in heard the notes | `chain_midi: instrument`; Notes modules that ignore sends |
| 2.12 | an audio and a MIDI input on one track | one of them, with a warning |
| 2.19 | envelopes on a clip's effects in song time | in the clip's own time |
| 2.32 | stretch markers that an item that loops did not play | no markers, with a warning |
| 2.32 | a warped take that was [stretched](playrate.md#stretched-together) otherwise than its recording is now | `recording: unknown` on its file |
| 2.33 | a warp bundle, whose takes didn't say with which files they are stretched | the files in `warped_with`, by where its takes play them |
| 2.33 | stretch markers of a take whose pitch follows its speed, which did not play | no markers, with a warning |
| 2.33 | a gain on MIDI that the track's instrument plays, which was not heard | no gain, with a warning. A take with an effect that may itself play the notes keeps it, with a warning |
| 2.33 | a plug-in's state read while an envelope moved a parameter | the same, with the parameter in `displaced` |
| 2.33 | MIDI items that begin or end within their source, played without [its controllers from outside them](midi.md#the-edges-of-an-item) | the same, with a warning that names those for which it matters |
| 2.33 | a send before the effects of a channel, which carried neither its audio items nor its MIDI items with an instrument of their own | muted if it was silent for that, with a warning, and a drawn mute turned off; one that carried something else goes on, with a warning |
| 2.33 | such a send, or one of a buss, of channels past the first pair, which it took behind the effects | before the fader if it takes no others; if it was silent but for them, it keeps only those, with a warning; otherwise it goes on, with a warning |
| 2.34 | `align` of a rack, whose cables waited for each other beside a plug-in with latency | gone, with a warning if the rack has plug-ins: an [Align](rack.md#host-modules) module does it where it is wanted |

Other old spellings are read where they are declared: `console9`, and the old render settings.

**To change the format:** raise the minor version, migrate in `migration.cpp`, add a small file of the old version to
`host/engine/model/tests/test_migration.cpp`, and check that saving what it opened gives the same bytes again.

### Media

Audio is in `media_dir`, usually `media/` beside the file, and is named relative to it. A file from elsewhere is copied
in or named where it is, as the user prefers. A missing file never stops a project from opening: `project.media_missing`
names it, what plays it is silent, and [`project.media.locate`](project-transfer.md#finding-missing-recordings) finds it
again.

- **Long files come in as a job** (`item.import`), which is how the interface imports. A worker hashes each file and
  copies it in the same pass, or clones it where the disk can. The items then appear together, as one undo step. A
  file that is still written to is refused (`media.changed`). `item.add` does the same at once, and holds up everything
  else for as long as it reads.
- **A MIDI file plays at the project's tempo.** `midi_parts` makes a track of each of its
  [parts](notation.md#the-midi-model). `midi_tempo` first gives the project the file's tempos and metres, for a file that
  starts at beat 0. `midi.file` says what a file holds before anything is imported.
- **A first save moves the files** of an unsaved project into the new folder. On the same disk each gets a second name
  there; on another one it is copied, and read back to check it. Then the project is written, and only then the
  originals go. A file that something still holds open stays, with a warning.
- **A save into another folder copies the whole media folder**, since any version may use any of it: at once and without
  using the space twice where the disk can (btrfs, XFS, APFS, ReFS). A different file of the same name there refuses the
  save.
- **Both can be a job** (`project.save` with `job`), as the interface asks for them. A worker makes the files in the new
  media folder's `.pending`, and the project goes on meanwhile. Then the main thread gives them their names and writes
  the project as it is by then. What came or changed since, the worker makes first. Cancelled before that, the save
  leaves everything as it was, and so does a crash.
- **A save that was accepted is not lost.** Another project, a recovery, a save elsewhere and the end of the program wait
  for it. If it fails, the project stays open, or can be recovered in the next run.
- **Neither is written during a recording.** The command is refused then, and a job waits for the end. Saving in place
  does not mind.
- **What another job has not finished stays behind.** That job then fails, and its command can be run again in the new
  folder.
- Audio is on the disk before a project that names it is. A first save that fails removes what it put there, unless the
  project may already be there (`project.sync`). One that copies leaves it for the next try.
- **A crash before the project was written** leaves the media in their places without it. The next save into that folder
  uses each file that has the same bytes. Any other file of the name refuses the save, as it may be another project's.

- **Files that were recorded together** have the same `recording`, which decides
  [how they are stretched](playrate.md#stretched-together), also by those that no take plays any more. It means nothing
  else, and a file without one is a recording of its own.
- **A print says what it was made of** (`prints`, from 2.35): which part of which file each item played, at what speed,
  how loud, looped or not, with a fade or not, in which phase it was stretched and between which stretch markers. Only
  [the items beside it](playrate.md#stretch) use that. It belongs to the file, so every copy and every part of the print
  has it, and a file that replaces it hasn't.
- **An import finds them by their sound** (`host/engine/src/project/same_sound.cpp`). Files that are as long as each
  other are more often the parts of a song than microphones, and linking those is heard: the loudest file of a recording
  leads the phase of all, so a quiet chord beside loud drums gets rough. So files of one sample rate that are as long to
  the frame, or hold the same `bext` time reference, are only compared. They are linked if the levels and phases of the
  one follow from those of the other (a coherence over .5, where a drum kit has .7 and separate parts have less than .1).
- **It is careful with what is there.** A new file can be linked to one of the project's, but not if that is stretched,
  locked or printed already, and two that were there are not compared again. Files that only one track plays are left
  alone, since they aren't heard together. The import's answer names what it linked (`recorded_together`), and undoing it
  undoes that too. `audio.recording.join` and `audio.recording.detach` correct it.

Sending a project to someone else is in [project transfer](project-transfer.md).

## Presets and templates

Presets of an FX, a chain, a rack or a render, and templates of a track or a project, are files in the user's library,
not in the project: in the configuration folder, those of racks and renders in the data folder. A program started with
`--workdir` keeps all of them there instead, and never reads the user's. Loading one is an edit; saving or deleting one
is not, and changes no project.
An FX's presets are in a folder named after the plug-in's id, made safe and followed by a hash, so that two ids never
share one.
A project template holds copies of its audio, and a project made from it copies them again, so neither depends on the
other. Replacing one that is interrupted leaves the old one, which the next use of the templates puts back.

## Autosaves and unsaved projects

[ADR-0078](../decisions/0078-unsaved-recovery.md) says why.

- **Once a minute, if something changed**, the project is written to `autosave-<n>.json`, and the newest five stay. For a
  saved project they are in `<file>-data/`, for an unsaved one in its own folder. A failure is reported and tried again
  a minute later.
- **A worker writes it**, from the project as it was when it was due. Whatever moves, reads or gives up the autosaves
  waits for it first: a save, another project, a recovery and the end of the program. So the autosave of a project that
  was discarded never comes back, and none is newer than the save after it.
- **Newer is a question of numbers.** A saved file records the highest autosave it includes (`autosaved_through`), and
  every autosave is numbered above all others. A save that cannot read the folder fails, because it would record a
  number that is too low. Only files without the field go by time.
- **Opening never loads an autosave by itself.** It says that there is one, and `project.recover` takes it. The project
  then counts as unsaved.

**An unsaved project has a folder of its own**, with its recordings and autosaves, and the run that uses it holds a lock
there. The system releases it however the program ends. So a folder with a free lock was left behind, and one with a
held lock belongs to a running program and is not touched.

Recovering one takes its newest autosave that can be read, puts recordings back that no version used
([recording](recording.md)), and adopts the folder. The rules:

- **Nothing changes until it is sure to work.** If nothing can be recovered, the open project and every file stay as
  they are.
- **What could not be restored is kept.** An unreadable autosave, or one whose branches did not open, is copied aside
  first, and the next save puts it beside the project. One whose bytes can't be had now, for want of memory or on a
  disk with a fault, gets a second name instead, or stays in its folder. What is owed to the project's own file stays
  owed: if its branches did not open, that save still copies it first.
- **Only ordinary files inside the folder are opened**, with links followed to where they end. A path that leads out,
  a pipe or a device is refused and left alone. Someone else may have made the folder.

Proven by `host/engine/tests/project/test_autosave.cpp`, `test_autosave_jobs.cpp`, `test_first_save.cpp`,
`test_item_import.cpp`, `test_media_stage.cpp`, `test_save_job.cpp`, `test_recovery.cpp` and
`test_scratch_session.cpp`.
