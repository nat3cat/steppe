# Architecture

A map for finding your way: what the parts are, which thread does what, and how a change gets from a click to
the speakers. What each part promises is in its [spec](docs/README.md#specs), why it is that way in the
[decisions](docs/decisions/README.md).

## The shape

```
   interface        Lua script        agent (MCP)       another program
       └────────────────┴───────┬─────────┴────────────────────┘
                                ▼
                           command bus            one list of commands: checked, logged
                    edits │           │ queries, actions, jobs
                          ▼           ▼
                    session model    renders · analysis · files · plug-in scans
              immutable versions,
                  undo, branches │
                                 ▼  compiled on the model thread
                            render plan           an immutable graph, handed over with one pointer
                                 ▼
                             executors            the device's callback, and a renderer that works ahead
                                 ▼
                   JACK · PortAudio · dummy · offline render
```

Three ideas carry the rest.

- **Everything that changes a project is a command.** The interface has no private way in. An agent's edit is
  checked, undone and merged like a person's. What isn't part of the song (windows, selection, preferences) stays
  outside.
- **What the audio threads use is immutable or handed over.** The model thread builds a new plan, swaps a pointer,
  and frees the old plan when no audio thread uses it any more.
- **Playing and rendering give the same samples**, bit for bit, whatever the block size, the number of threads or
  the process a plug-in runs in. Tests compare every way of playing with an offline render.

## Where things are

| Folder | What | Licence |
|---|---|---|
| `libs/core-base`, `core-json`, `core-schema`, `core-params`, `core-dsp`, `core-analysis` | results and files, JSON, schemas, parameters, DSP, measuring sound | MIT |
| `libs/harmony` | keys, scales, chords, spelling | MIT |
| `plugins/template` | the plug-in framework, also part of every exported plug-in | MIT |
| `plugins/suite` | DSP scripts: compiler, runtime, Script Player, export | MIT |
| `plugins/<name>`, `plugins/stock` | the stock plug-ins, each a DSP script, and their common build | MIT |
| `plugins/common` | shared script headers, fit tools and plug-in checks | MIT |
| `plugins/legacy` | [session readers](docs/specs/session-readers.md) for retired plug-ins | MIT |
| `modules/rack`, `modules/stock` | what runs a rack, and its modules, each a DSP script | MIT |
| `libs/midi`, `notation`, `timeline`, `sync` | MIDI files, notes as text, tempo maps, clock and timecode | GPL |
| `libs/audio-file`, `audio-codecs`, `console` | audio files, lossy formats, the mixer's console sums | GPL |
| `libs/music`, `lua-source` | music code: Lua programs that write notes, audio and automation | GPL |
| `libs/command-bus`, `control-protocol`, `lua-bus`, `mcp` | commands, and the ways to call them from outside | GPL |
| `libs/diagnostics-context`, `image-identity`, `host/diagnostics` | crash reports | GPL |
| `libs/optimize`, `rgba-png` | a parameter search, PNG files | GPL |
| `host/clap-host` | CLAP and VST3 plug-ins, here or in a bridge process | GPL |
| `host/engine/model` | the session: objects, versions, branches, the project file | GPL |
| `host/engine` | the DAW without a window: commands, plans, devices, rendering | GPL |
| `host/sandbox`, `host/commands` | plug-ins without the DAW, to build and test them; the commands it shares with the engine | GPL |
| `daw/gui` | the application | GPL |
| `skill` | what agents read: guides, and a reference made from the code | GPL |

**Dependencies point one way.** The core libraries know only each other. The model doesn't know the engine, the engine
doesn't know the interface, and the sandbox knows neither. MIT code links only MIT code: the engine uses the script
compiler and the rack modules, and they never use it. The build and `tools/license-check` hold that
([ADR-0003](docs/decisions/0003-toolchain-and-dependencies.md)).

Public headers are in a library's `include/supple/<name>/`, tests in its `tests/`. Tests need no audio hardware and no
screen; [building](docs/guides/building.md) says how to run them, and what the sanitizers and fuzzers are for.

### The engine, `host/engine/src`

| Folder | Holds |
|---|---|
| `app` | `EngineApp`: the open project and its file, autosaves, recovery, the running engine, background jobs |
| `commands` | the list of all commands, what their files share, undo and history |
| `timeline` | commands for tempo, metre, markers, regions, keys and chords, and the transport |
| `tracks` | tracks, their mixer settings, groups and sends |
| `items` | items and takes: editing, comping, warping, quantizing audio |
| `automation` | envelopes, automation items, modulation routes |
| `midi` | editing notes, MIDI sends and buses, ports, controllers |
| `launcher` | scenes and clips: launching, playing, following the harmony, capturing |
| `music` | the commands of music code: from a score to a take, a drawing or an instrument |
| `rack` | racks: cables, the module library, presets, capture, and a rack's node in the plan |
| `plugins` | effects on chains, presets, and the pool of running instances |
| `playback` | the plan: compiling it, running a block of it, carrying state into the next; offline rendering |
| `playrate` | the master playrate and time-stretching |
| `disk` | long audio read while it plays: pages, the threads that read them, converted files |
| `realtime` | the running engine: callback, renderer, helper threads, transport |
| `devices` | the audio backends, and hearing a file outside the project |
| `sync` | following and sending MIDI clock and timecode |
| `recording` | from the callback to files on the disk |
| `render` | rendering to files, freezing, listening renders for agents, analysis |
| `project` | saving, branches, templates, media files, collecting a project for another studio |

### The application, `daw/gui`

`platform` has windows and OpenGL, `ui` the toolkit, `views` the arrange view and the launcher, `peaks` the waveforms,
`actions` keys and actions. `app` puts them together:

| Folder of `daw/gui/app` | Holds |
|---|---|
| `shell` | `main`, the `Application` that makes and joins everything, the loop, menus, files, saved interface state |
| `arrange` | what the arrange view asks of the app: clipboards, longer edits, the launcher's state |
| `transport` | the transport bar, tempo tapping, sync and timecode dialogs |
| `panels` | the side panel (Inspector, Browser, History), the status line, the actions list, the base of floating windows |
| `mixer` | the mixer, the routing matrix, the menus of a strip |
| `midi` | the MIDI editor |
| `music` | the Music window |
| `rack` | the Racks window |
| `plugins` | the FX window, plug-in editors, the plug-in browser |
| `render` | the render dialog |
| `settings` | preferences, audio device, designs, MIDI control of actions, the mouse map |
| `help` | crash reports, connecting an agent |

## A command

Every caller ends in `Dispatcher::execute` ([command bus](docs/specs/command-bus.md)), on the **model thread**:

1. The arguments are checked against the command's schema. All problems are reported at once, with paths and hints.
2. An edit opens a transaction on a draft of the session, which shares everything it doesn't change with the version
   before. A `batch` of commands is one transaction, and the edits of one drag replace each other: one undo step each.
3. The handler changes the draft. The model's rules are checked, and the draft becomes a new version: one undo step.
4. Everyone who listens gets `session.changed`, and reads again what they show.

Long work is a **job**: the command answers at once, a thread works on a snapshot, and its result comes back to the
model thread, where it is published or refused if the project has moved on.

Other programs reach the running application through a local socket, and `steppe-mcp` connects an agent to it.
`steppe-engine` and `steppe-sandbox` serve MCP without a window. Undo moves back one version. A branch is a name for a
version, and merging replays its commands on another ([ADR-0008](docs/decisions/0008-session-model-undo-branches.md)).

## From an edit to sound

`Engine::load` gets the new version and does the least that is right
([engine](docs/specs/engine.md#editing-a-running-plan)):

- a name or a colour: nothing;
- a level, a pan, a knob: new values for the running plan, which the audio threads read as a whole set;
- anything else: a new **plan**, compiled on the model thread while the old one plays.

A plan is the session as a graph of tracks and racks, with all buffers, notes, envelopes and latencies worked out.
**Executors** run it. They take over a new plan between two blocks, with ramps, held notes and delays carried along, so an
edit elsewhere isn't heard.

**Most tracks are rendered ahead.** A track without live input can be computed early, in larger blocks, on several cores;
the callback only copies the result. Arm it or monitor it, and it moves into the callback with everything after it
([ADR-0012](docs/decisions/0012-anticipative-processing.md)). An offline render runs the same plan code without a device.

## Threads

| Thread | Does | Owns |
|---|---|---|
| model thread | commands, plans, plug-ins' main-thread calls, and the interface | the session, the engine's controls |
| the device's callback | the live tracks, and copies what was rendered ahead | the live part of the plan |
| `audio-live-…` | help the callback inside one cycle | nothing |
| `audio-render` | everything that nobody plays live, up to a fraction of a second ahead | the rendered part of the plan |
| `audio-bg-…` | help the renderer, and offline renders | nothing |
| `audio-recorder` | writes recordings | the files being recorded |
| `disk-reader` | read long audio before it is played ([audio from the disk](docs/specs/disk-audio.md)) | the media files being played |
| MIDI threads (macOS, Windows) | carry messages between devices and the callback | their queue |
| `main-wake` | wakes the model thread for an audio thread, which may not do so itself | nothing |
| jobs | renders, analysis, waveforms, hashing, scores | their snapshot and unfinished files |

- **The four that run a plan never allocate, free, lock, log or open a file while they do.** Their functions are marked
  `SUPPLE_RT`, and the `rtsan` build stops at the first forbidden call. The callback waits for nothing, with one
  exception: a plug-in in another process, until a deadline
  ([ADR-0081](docs/decisions/0081-waiting-for-bridged-plugins.md)).
- **A plug-in or rack module has one owner at a time**, and changes hands only between blocks.
- **To the audio threads** go plans, by a pointer, and small sets of values that are read whole or not at all.
  **From them** come the latest values with a flag, and rings that drop and count when they are full.
- **Nothing polls.** The model thread sleeps until something is published, a deadline comes or a file descriptor is
  ready.

[Real-time execution](docs/specs/realtime.md) has the rules, [ADR-0107](docs/decisions/0107-executors.md) the reasons.

## A recording

The callback copies input into a ring for each armed track and goes on. `audio-recorder` empties the rings into WAV files
in the project's media folder, with a journal beside them that says which frames belong where in the song. Stopping
places the takes in one undo step, `record.commit`. After a crash the journal is enough to place them just the same
([recording](docs/specs/recording.md)).

## Plug-ins

CLAP and VST3 look alike to the engine: both are a `host::Instance`. Each runs in the application, in a bridge process
(`steppe-bridge`) shared with others, or in one of its own; audio goes through shared memory. If a bridge dies, its
plug-ins fall silent or pass audio on, and the song keeps playing. One that returns an error or NaN is taken out alone.
A scan opens plug-ins in a bridge too, so a broken one can't stop it ([hosting](docs/specs/plugin-hosting.md),
[in a session](docs/specs/session-plugins.md)).

Parameters of our own plug-ins have a key and a physical unit, so a sound is a patch one can read
([ADR-0010](docs/decisions/0010-semantic-parameters.md)).

## Two languages

**DSP scripts** make sound live: the stock plug-ins, the rack modules, and what users write. They are a checked part of
C++. The stock ones are compiled with the application; a user's is compiled to machine code when it is saved, by Script
Player or a rack, and the two ways give the same bits ([DSP scripts](docs/specs/dsp-scripts.md)).

**Music code** writes a performance once: a Lua program, a *score*, becomes notes, audio or automation on the timeline.
Playing never runs it again. A voice of a score can become an instrument, which is then a DSP script
([music code](docs/specs/music-code.md)).

`script.run` is a third, smaller thing: a Lua script that calls commands.
