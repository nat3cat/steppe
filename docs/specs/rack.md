# Modular racks

Racks of modules and cables inside the mixer: what they are in a project, how they run, and how they join the channels.
Why it works this way is in [ADR-0062](../decisions/0062-modular-racks.md) and, for modulation outside a rack,
[ADR-0096](../decisions/0096-modulation.md). What a musician sees is in [the manual](../guides/manual.md#racks), the
window in [gui-editors](gui-editors.md#racks), and how to write a module in
[the module guide](../../skill/guides/modules.md).

| Part | Where |
| --- | --- |
| objects, checks | `host/engine/model` (`Rack`, `RackModule`, `Cable`) |
| module types, instances, the schedule | `modules/rack` (MIT) |
| stock modules, factory patches | `modules/stock`, `modules/patches` (MIT) |
| the rack in a plan | `host/engine/src/rack/rack_compile.cpp`, `rack_process.cpp`, `rack_latency.cpp` |
| instances from plan to plan | `host/engine/src/rack/rack_pool.cpp` |
| plug-ins as modules | `host/engine/src/rack/plugin_module.cpp` |
| commands, layout, presets | `host/engine/src/rack/rack_*_commands.cpp`, `rack_layout.cpp`, `rack_preset*.cpp` |
| listening to a rack | `host/engine/src/rack/rack_probe.cpp`, `rack_capture.cpp` |

## The promise

- **A patch sounds the same however it is cut into blocks,** live, rendered ahead or offline.
- **Without a loop, nothing is late.** Modules run in order, so a signal passes any number of them in the same frame.
- **An edit keeps what it doesn't touch:** a sounding delay goes on while a cable elsewhere is moved.
- **One bad module is silent and named; the rest of the rack plays.** What reaches the mixer is always finite.
- **A patch is never cleaned up behind the user's back.** A missing type, plug-in or port is kept, reported and silent.

## In the project

A rack (`rk_N`) has a home channel. A module (`mo_N`) is in one rack and has a *type*, by its id. A cable (`cb_N`) goes from
an output to an input or a knob of the same rack, or to a parameter of a plug-in there. An *end* is
`"<object>.<key>"`: `mo_3.out`, `mo_4.cutoff`, `fx_9.cutoff`.

- Knobs are saved in physical units, and only where they differ from the default.
- **A type that isn't installed is kept** with everything it had, and is silent.
- A plugin module owns its effect. The effect is in no chain and can be edited like any other.
- **An amount belongs to a cable into a knob** and to no other: how far a value of 1 moves the knob, in the knob's
  unit, or in octaves for a frequency.
- No two cables join the same two ends. A cable from a module into itself is feedback, and allowed.
- Limits: 1024 racks; in each, 512 modules, 4096 cables, and 32 each of Out, In and Mod Out.

**Removing the home channel** removes its racks, except one that another channel hears. That one moves there, with the
name it showed, and its Notes modules play the new home's MIDI. The command's warnings say which racks went and which
moved.

### Joining the mixer

| from | to | what it is |
| --- | --- | --- |
| Out | a channel | the channel's input. It is heard armed or not, before the items and effects |
| Out | a buss or master | a *rack send*, added after the destination's decoding, with a level and a mute |
| a track | In | a send like any other, always linear |
| Note Out | a channel, a Notes module, a device | [MIDI](midi.md#sends) |
| Mod Out | a parameter anywhere | [modulation](automation.md) |

**A channel has one input,** so choosing an Out replaces a microphone or a keyboard, and the other way round. A keyboard
plays a rack through a MIDI send, or through a Notes module that hears the device itself.

**A rack isn't a summing stage.** What leaves an Out was never console encoded, so a send adds it where the signal is
linear again. It follows the mute and solo of the rack's home channel, never its fader.

**No circles through the mixer:** a track can't reach a rack that feeds it (`route.cycle`). Loops belong inside a rack.

## Signals

| signal | values |
| --- | --- |
| audio | about ±1, 1 is full scale at an Out |
| pitch | octaves from C4 |
| gate | 0 or 1; it rises at 0.5 and falls below 0.25 |
| cv | −1 to 1 |
| unipolar, phase | 0 to 1 |

A cable carries up to 16 voices. A mono cable reaches every voice of its input. Past a poly cable's voices an input reads
0, and with no cable its *normal* value. Several cables into one input are summed. Any signal can go into any input; a
mismatch is a warning.

## Running

`Schedule` compiles a rack on the main thread and runs it on an audio thread. It splits each block on a grid of 32 frames
that is fixed to the song, not to the block.

**At each grid point** a module gets its knobs, their automation and the transport. Knobs glide, if they are declared to,
frame by frame. Then the modules run, each once for the interval. A *group* of modules that feed each other runs frame by
frame.

**A host block may end inside an interval, and the module mustn't notice.** It is called again for the rest, with the
values it already had. A module therefore advances by the frames it gets and never takes a new call for a new beat, a new
random value or a lost trigger. Positions are computed from the interval's start (`gridTransport()`), the same way
whatever call a frame falls in. `rack-stock.tests` holds every stock module to this, with split and with whole calls.

**The order** is that of the cables, and the lowest id first where they leave a choice. Inside a group modules run by
id, and a cable against that order carries the previous frame. `cable.add` and `rack.get` say which ones do. Only an
Align module leaves that order: it runs right behind what leads to it, before what it leads to (`rack::runOrder`), so
putting one into a cable of a loop delays nothing by a frame. It has one place for all its lanes: a cable forward and
one back in the same loop need an Align module each. A cable that carries nothing, at a module that isn't installed,
at a port its module no longer has or into the parameters of a plug-in that isn't there, closes no loop (`carries` in
`rack_latency.cpp`).

**A sample that isn't finite becomes 0** as its module finishes, so that no module has to guard against another. A
module that runs past its budget of steps is silent until it is reset.

**A bypassed module** passes each input to the first output of the same kind, and is silent where there is none.

### A module's state

An instance is kept by module id from plan to plan, and made anew only when its code changes. A plan holds
what belongs to it (buffers, bindings, a plug-in's stage) and hands it over at the start of each block, because an older
plan may have run the same instance a moment before.

**A seek restarts every module, a loop wrap none.** That is what an offline render from there would have, and what
plug-ins get. `prepare()` makes a copy of the finished state, and a restart copies it back without allocating.

**A rack someone plays into isn't restarted** when the song stops or jumps ([realtime](realtime.md#cuts-and-monitoring)):
its voices, tails, oscillators and loops go on. The song's notes in it end, also at a loop's end, and the player's don't.
What the song clocks goes back to its first step (`Schedule::rewind`), and plays from there what the render plays:

- That is a module with inputs named `Clock` and `Reset` and no audio output, if a cable brings the Clock something that
  the Transport module drives, or if it has no cable and the module counts the song's steps with a `StepClock`.
- Its Reset is raised in a frame of its own before the song goes on, so what was recorded into it stays. The Reset has no
  cable in that frame (`connected()` is false), which tells it from one that is asked for: the Arpeggio's lets go of what is
  latched, and this one doesn't. One whose Reset plays at once is restarted instead.
- Its gates close at once. Its other outputs stay where they are until its first step, so nothing that still rings changes
  pitch.
- One without a Reset, or with an audio output, goes on from the step it is at. One that reads its place in the song is
  there by itself.

**One executor at a time owns a rack's modules** ([realtime](realtime.md#executors)). While another still does, a plan plays
silence for that rack and its Mod Outs hold their values.

### What is measured

Every output's level is always there (`rack.levels`), as a peak that costs the audio thread one store. Values for the
window (ports, moved knobs, what `draw()` shows) are filled about sixty times a second, for the modules that are watched.
Nobody waits for either.

## In the mixer

A rack is a node of its own in the [plan](engine.md#the-graph), whether anyone hears it or not. It comes after the tracks
that send to it and before the channels it feeds.

**It is live** when it hears a device or a live track, and when it modulates something live. Then everything it feeds is live
too. Otherwise it is rendered ahead.

**Notes modules** play the MIDI of their source track (items, clips, sends into it, the device it monitors), the sends that
go to them, and the device they name. They never hear their own rack's Note Outs through the track, so an arpeggiator can
sit on the track it plays. A changed input ends only the notes that came through it. The module plays on through an edit of
the song, so it knows each held note by an id that says where it is written (`NoteNames`): the note keeps its voice to its
own end, and one that the song no longer holds there ends at once.

**A Note Out plays while the song stands** only in a rack that someone plays into. What a patch does by itself, with a
clock of its own say, plays other tracks and devices with the song.

**A Note Out sends notes and the pressure on their keys,** and no other controller. The pressure is that of the voice, read
once on each block of the rack's grid (32 frames) and sent where it has changed. A voice whose Pressure has no cable
sends none.

**Freezing the home channel locks its racks,** since their sound is in the print. Rack sends aren't in it, and the rack
keeps running for them. Positions, labels, colours and the sends themselves can still be edited.

### Latency

It comes from plug-ins and from modules that report a fixed delay per output with `Output::setLatency`
in `prepare()`. A plug-in set to `pdc: ignore` keeps its dry delay for wet/dry and bypass alignment but contributes
nothing to mixer compensation. *Spectral Cut* (`out`, `rest`), *Spectral Trail* (`out`, `dry`) and *Imprint* (`out`,
`dry`) report their inherent processing delay at the current sample rate. Their analysis and status outputs
(`share`, `age`, `busy`, `ready`) report zero, as do intentional delays, variable pitch shifts and minimum-phase
oversampling. Projects using these stock modules gain the timing correction on playback and capture.
Project-local copies keep their saved source until updated.

For each Out, Note Out and Mod Out input, arrival latency is the longest forward signal path through the patch,
excluding feedback cables and parameter modulation cables (which move knobs or plug-in parameters without delaying
audio). Each outgoing mixer edge compensates its own output's latency without padding shorter outputs to the rack's
maximum. The rack total is the largest latency among outputs routed outside the rack. Hosted plug-ins downstream of
latent modules shift their parameter automation and transport by their upstream arrival inside the rack.

**Inside a patch, ordinary cables keep their timing.** Each of the four paired lanes of `align` (`in_1..4` to
`out_1..4`) delays its signal to match the slowest forward-connected lane. Unconnected and feedback-only lanes
add no delay. A lane preserves polyphony and keeps its history across edits while its delay stays the same.
Changing the delay starts that lane with silence. To bound delay memory, preparation refuses a script output
declaration or an individual Align lane delay above 1,048,576 samples (`rack.latency`).

Where signals that set out together meet at one module at different times, they comb-filter or flam, and the rack
says so without changing it. Together are cables that lead back to one module, and all that follows the song (In,
Notes, Transport). Cables into knobs count, feedback cables don't, and each input of an Align or a Mod Out is a path
of its own. The rack window has a tag over such a module, whose menu inserts an Align module. `rack.get` lists them in
`apart`, `rack.probe` warns of them, and `cable.add` and `rack.patch` warn of those they bring about (`rack.apart`),
for which they start a plug-in whose latency is not known. `module.align` leads the cables that meet there through
Align modules.

`rack.get` reports the rack total,
per-module and per-output latencies, `applied_samples` on `align`, and arrivals on `outs`, `note_outs` and `mod_outs`
(per input), without starting cold plug-ins unless asked for `detail: "full"`.


### Host modules

| type | does |
| --- | --- |
| `out`, `in` | the rack's audio connections; a missing right side repeats the left |
| `notes`, `notes_out` | MIDI to voices and back, with the same rules for a gate as captures have |
| `mod_out` | 16 values for modulation outside the rack, one per grid point |
| `transport` | play, bar, beat, a clock, their phases, and the tempo |
| `align` | four paired lanes that delay faster signals to match the slowest connected lane |
| `plugin` | a CLAP or VST3 plug-in |

Their ports and knobs are in [the generated reference](../../skill/generated/rack-modules.md).

### Plug-ins

A plugin module runs its plug-in on the rack's grid, with oversampling, bypass and wet as in a chain. A plug-in that
`fx.set` or a drawn curve bypasses, or that is offline, is shown like a bypassed module, and `rack.get` says so.

- **`in_l`, `in_r`, `out_l` and `out_r` are its pair.** What it has past that goes through `in_more` and `out_more`, a voice
  for each channel, 16 at most: a surround plug-in's third channel and those after it, then the other outputs of an
  instrument. Pack and Unpack join and split them. Without a cable the plug-in hears silence there, and a warning says how
  many of its main channels are left out.
- **`key_l` and `key_r` are its key,** the sidechain input of a ducker or a gate. A cable at `key_l` alone keys both sides.
  `key_more` has what a wider key hears past the pair, like `in_more`. While no cable is at any of them the plug-in runs
  as one on a track that nothing keys. A cable at a key that it does not have carries nothing, with a warning.
- **Each voice of the gate cable is a note.** Its key is read when the gate rises. A gate that rises and falls while the
  plug-in isn't available still ends the old note and starts the new one when it comes back.
- **Every one of its parameters can have cables.** At each grid point the plug-in is told the sum for each, if it changed,
  and 0 once when the last cable goes. What one block has no room for, as when the amounts of many voices move at once,
  follows at the next points, each voice in its turn. More than 1024 cables into one plug-in are refused with
  `rack.limit`.
- **A parameter that allows no modulation moves through its envelope,** as [a route](automation.md#what-the-target-gets)
  moves one: every VST3 parameter, and in a CLAP plug-in any that is automatable and continuous. `cable.add` gives it an
  envelope with one point where the parameter stands, unless it has one (`envelope` in the result). One that the user
  turned off is not turned on: the cable is refused with `env.exists`. Copying the modules copies the envelope, and a
  preset keeps the value it starts at.
- With `per_voice` each voice has its own pitch, pressure and amounts ([scores and racks](music-racks.md#play-a-voice-note-by-note)).
- **After a reset or a fault it hears everything again:** the notes that are held, and all modulation.

## Modules as files

**The library** is `<data>/<slug>/modules/<name>/<name>.cpp`, one module each, compiled when the engine starts. Writing a
module replaces its type at once, in every rack that plays it, with the knobs as they were. One that doesn't compile is
saved, and the last version that did plays on. The library can't take the id of a built-in type; `module.fork` gives
a copy an id of its own.

**A project keeps a copy of each module it plays**, beside its media, so that it sounds the same elsewhere. That copy wins
over the library's when the project is opened. A copy that can't be read or compiled is named in the warnings of
`project.open`, with what plays instead.

**A preset** is a group of modules and their cables, with the source of every module that isn't built in, so that one
file is enough. Loading checks everything before it changes anything: each source must compile and have the id it is
filed under. A missing type or plug-in refuses the preset; a missing knob or port is left out with a warning. What
belongs to a project (source tracks, learned controllers, envelopes, sends) isn't in it.

With `io: join`, the default, the preset's Outs and Ins become the rack's own, in order. The patch is then heard in a new rack
at once.

**Factory patches** are presets built into the program, made of stock modules only. A preset saved under the same name
hides one, and deleting that brings it back. `host/engine/tests/rack/test_rack_patches.cpp` plays each of them and
checks that it sounds, stays 3 dB below full scale, and loads without warnings.

## Editing

`rack.patch` builds a whole patch in one step, or nothing. `rack.get {detail: "graph"}` gives it back with readable names,
and can follow the cables up or down from one module.

**Values are physical:** `80` on a percent knob is 80 %, and `"0.05 kHz"` is understood where there is a unit. A value out of
range or an unknown choice refuses the edit. Only loading a file is lenient, and takes the default.

**The automatic layout** puts modules in columns along the flow, a modulator beside what it modulates, and orders each column
so that few cables cross. It breaks long patches into bands of about a window's shape. The same patch gives the same
layout.

**The clipboard** (`module.copy`, `rack.paste`) holds modules, the cables among them and the plug-ins' settings at that
moment. It outlives the originals and isn't part of undo.

## Listening

`rack.probe` renders a copy of the project offline, with a listener on up to eight outputs, and says what is there: level,
pitch, notes, rate. Nothing changes. It names notes as [the harmony](harmony.md) of that place spells them. A frame's
place in the song is read from the render's own clock, so the names are right at any playrate. The listeners may take
512 MiB; more is refused (`rack.probe_size`).

`rack.capture` writes what a rack plays to a track, as notes or as sound, and can
keep the take [linked](music-racks.md#linked-captures) to the rack: [captures](music-racks.md#capture).

## Stock modules

One MIT script each, in `modules/stock`. The [catalogue](../../modules/README.md) introduces them by family.

- **Each must run the same from source as compiled into the program,** since a user can fork any of them. Tests compare
  sound, panel and drawing.
- **They expose what happens between their stages** as cables, rather than hiding it behind a knob.
- **All use the project's rate.** Oversampling is a switch, and off. *4x Send* and *4x Return* oversample a chain of
  modules that have no memory: one voice becomes four channels with a quarter of a frame between them.
