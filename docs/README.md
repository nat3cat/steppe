# Documentation

| I want to know | read |
|---|---|
| what Steppe can do and how to use it | [guides/manual.md](guides/manual.md) |
| how to install it | [guides/installing.md](guides/installing.md) |
| what doesn't work yet | [known-limits.md](known-limits.md) |
| how to build, test and package it | [guides/building.md](guides/building.md) |
| which thread does what, and where the code is | [../ARCHITECTURE.md](../ARCHITECTURE.md) |
| what a part promises, and must keep promising | a spec, below |
| why something is the way it is | [decisions/](decisions/README.md) |
| the arguments, results and errors of a command | [../skill/generated/](../skill/generated/engine/index.md), made from the code |
| how to write music code, DSP scripts, modules or patches | [../skill/guides/](../skill/SKILL.md) |
| how fast it is | [benchmarks.md](benchmarks.md) |
| how a piece in the README was made | [demos/](demos/) |

## Specs

One file per part. Past about 450 lines, cut one in two by subject.

| spec | what it covers | code |
|---|---|---|
| [engine](specs/engine.md) | session to plan, buffers, latency compensation, editing a running plan, determinism | `host/engine` |
| [realtime](specs/realtime.md) | threads and executors, transport, monitoring, CPU and scheduling | `host/engine` |
| [disk-audio](specs/disk-audio.md) | audio held in memory or read while it plays, converted audio, late and failing disks | `host/engine` |
| [automation](specs/automation.md) | envelopes, writing with a hand on the fader, modulation | `host/engine` |
| [launcher](specs/launcher.md) | clips, scenes, follow, capture and commit | `host/engine` |
| [playrate](specs/playrate.md) | master playrate, stretch, warp | `host/engine` |
| [recording](specs/recording.md) | takes, media files, journals, crash recovery of audio and MIDI | `host/engine` |
| [render](specs/render.md) | offline render, settings, stems, freeze | `host/engine` |
| [devices](specs/devices.md) | audio and MIDI devices, each port's settings, MIDI learn | `host/engine` |
| [midi](specs/midi.md) | a track's notes, sends, the effects' MIDI bus, MIDI to devices | `host/engine` |
| [sync](specs/sync.md) | following and sending MIDI clock, MTC and LTC | `libs/sync`, `host/engine` |
| [rack](specs/rack.md) | module graph, cables, joining a channel, the stock library | `modules`, `host/engine` |
| [session-model](specs/session-model.md) | objects, ids, invariants, versions and branches, the project file | `host/engine/model` |
| [project-transfer](specs/project-transfer.md) | collecting what a project needs in another studio | `host/engine` |
| [plugin-hosting](specs/plugin-hosting.md) | CLAP and VST3, scanning, editors, the bridge process | `host/clap-host` |
| [session-plugins](specs/session-plugins.md) | where a project's plug-ins run, safe loading, failures, edits in their own editors, presets | `host/engine` |
| [diagnostics](specs/diagnostics.md) | crash reports, suspects, safe loading | `host/diagnostics`, `libs/diagnostics-context` |
| [sandbox](specs/sandbox.md) | the standalone plug-in sandbox | `host/sandbox` |
| [optimizer](specs/optimizer.md) | tuning parameters towards a sound | `libs/optimize`, `host/sandbox` |
| [command-bus](specs/command-bus.md) | commands, transactions, jobs, control socket, MCP, Lua scripts | `libs/command-bus`, `libs/control-protocol`, `libs/lua-bus`, `mcp` |
| [gui](specs/gui.md) | the app: thread and loop, toolkit, windows, keys, saved interface state, designs | `daw/gui` |
| [gui-dialogs](specs/gui-dialogs.md) | leaving and opening projects, rendering, preferences, audio device, crash reports, agents | `daw/gui` |
| [gui-side-panel](specs/gui-side-panel.md) | Inspector, Browser, History | `daw/gui` |
| [gui-arrange](specs/gui-arrange.md) | arrange view, launcher, mixer, routing | `daw/gui` |
| [gui-editors](specs/gui-editors.md) | MIDI, music code, racks, FX windows | `daw/gui` |
| [music-code](specs/music-code.md) | scores, budgets, takes, revising, tracing, instruments | `libs/music`, `host/engine` |
| [music-buffers](specs/music-buffers.md) | arrays, notes rendered into them, grains | `libs/music` |
| [music-components](specs/music-components.md) | components, delays, export to modules, shared numerical code | `libs/music`, `libs/core-dsp` |
| [music-racks](specs/music-racks.md) | scores that play racks, voices as modules, captures | `libs/music`, `host/engine` |
| [notation](specs/notation.md) | the text format for MIDI | `libs/notation`, `libs/midi` |
| [harmony](specs/harmony.md) | keys, scales, chords, spelling, following | `libs/harmony` |
| [dsp-scripts](specs/dsp-scripts.md) | the C++ subset, compiler, runtime, Script Player, export | `plugins/suite` |
| [stock-plugins](specs/stock-plugins.md) | the current instruments and effects and their common contracts | `plugins` |
| [Rill](specs/rill.md) | Channel trim, polarity, width, timing and reference matching | `plugins/rill` |
| [Cirrus](specs/cirrus.md) | Equalization and dynamic bands | `plugins/cirrus` |
| [Undertow](specs/undertow.md) | Compression | `plugins/undertow` |
| [Ibis](specs/ibis.md) | Gate, expander, ducking and transient shaping | `plugins/ibis` |
| [Scree](specs/scree.md) | Spectral attenuation and de-essing | `plugins/scree` |
| [Kestrel](specs/kestrel.md) | Limiting | `plugins/kestrel` |
| [Cornice](specs/cornice.md) | Mastering soft clipper | `plugins/cornice` |
| [Meridian](specs/meridian.md) | Loudness, spectrum and stereo comparison | `plugins/meridian` |
| [Wren](specs/wren.md) | Strobe tuner and reference tone | `plugins/wren` |
| [Silt](specs/silt.md) | Saturation | `plugins/silt` |
| [Basalt](specs/basalt.md) | Amplifier, speaker and microphone pair | `plugins/basalt` |
| [Whorl](specs/whorl.md) | Rotary speaker | `plugins/whorl` |
| [Eddy](specs/eddy.md) | Chorus, flanging, phasing and tremolo | `plugins/eddy` |
| [Estuary](specs/estuary.md) | Delay | `plugins/estuary` |
| [Cavern](specs/cavern.md) | Reverberation | `plugins/cavern` |
| [Linden](specs/linden.md) | Acoustic and prepared pianos | `plugins/linden` |
| [Firefly](specs/firefly.md) | Electric keyboards | `plugins/firefly` |
| [Bayou](specs/bayou.md) | Electric tonewheel organ | `plugins/bayou` |
| [Grove](specs/grove.md) | Pipe organ | `plugins/grove` |
| [Strata](specs/strata.md) | Electric bass | `plugins/strata` |
| [Cairn](specs/cairn.md) | Acoustic drum kit | `plugins/cairn` |
| [Canopy](specs/canopy.md) | Bowed and plucked strings | `plugins/canopy` |
| [Dew](specs/dew.md) | Concert harp | `plugins/dew` |
| [Zephyr](specs/zephyr.md) | Woodwinds | `plugins/zephyr` |
| [Aurora](specs/aurora.md) | Brass | `plugins/aurora` |
| [Flint](specs/flint.md) | Concert percussion | `plugins/flint` |
| [Rime](specs/rime.md) | Bowed, rubbed, scraped and struck surfaces | `plugins/rime` |
| [Sundog](specs/sundog.md) | Synthesizer | `plugins/sundog` |
| [Moraine](specs/moraine.md) | One recording | `plugins/moraine` |
| [Shoal](specs/shoal.md) | Multisampler | `plugins/shoal` |
| [session readers](specs/session-readers.md) | plug-ins and factory sounds retained for saved projects | `plugins/legacy` |
| [marram](specs/marram.md), [coppice](specs/coppice.md), [pollard](specs/pollard.md), [drumlin](specs/drumlin.md), [rowan](specs/rowan.md), [larch](specs/larch.md), [spruce](specs/spruce.md) | instruments in saved sessions | `plugins/legacy` |
| [legacy fitting](specs/legacy-fitting.md) | how to measure the fitted session readers | `plugins/legacy` |
| [fitting](specs/fitting.md) | measuring and auditioning the stock instruments against recordings | `plugins/common/fit` |
| [core-base](specs/core-base.md), [core-json](specs/core-json.md), [core-params](specs/core-params.md), [core-analysis](specs/core-analysis.md) | the MIT libraries | `libs` |
| [semantic-params](specs/semantic-params-extension.md), [plugin-status](specs/plugin-status-extension.md), [editor-picture](specs/editor-picture-extension.md), [editor-keys](specs/editor-keys-extension.md), [trace](specs/trace-extension.md) | our CLAP extensions, for other hosts and plug-ins | `plugins/suite/semantic` |
| [distribution](specs/distribution.md) | what the packages contain and promise | `tools/package`, `cmake` |

## How we write docs

**Each fact has one home.** A command's arguments belong to its description in
the code, behaviour a musician sees to the manual, a reason to a decision, an
invariant to a spec. Link to the home; don't retell it.

**Write what is true now, in the present tense.** No dates, versions of the
text, review rounds, step names or "previously". Git has the history. When
something changes, edit the sentence that became wrong, and never add a
correction below it. Delete what no longer helps.

**A spec holds what the code cannot say by itself:** the promises other parts
rely on, the invariants, the order things must happen in, and the traps. Leave
out what a reader sees faster in the code: member lists, widget sizes, call
sequences. Leave out lists of commands and of tests, but name the test that
proves a promise.

**A decision** says what was chosen, what the alternative was and why it lost.
Decisions are edited when they change, and removed when they no longer matter
([how](decisions/README.md)).

**Link so that it can be checked.** Point at headings, `playrate.md#stretch`, not
section numbers; name files by their full path from the repository root; write
commands and paths in backticks. In code, cite a document once, where it is
implemented. `tools/docs-check/check.py`, a CTest, fails on dead links, headings,
paths, decisions and commands.

Short sentences, plain words, active voice. A table for things with the same
shape, a list for steps, prose for reasoning.
