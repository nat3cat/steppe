# Steppe

Steppe is a digital audio workstation in which a language model can work as a
full operator alongside the person at the keyboard. Every edit—human or
agent—is a typed command on one bus, recorded in a branching version history.
It ships with a modular rack, a clip launcher, a harmonic context track, a
suite of twenty-four stock plugins whose parameters are described in physical
units, and a built-in DSP scripting engine for creating new plugins on the fly.

![Nocturne playing in Slate, with audio and MIDI tracks, pad volume automation, the mixer and the plug-in browser](docs/images/nocturne.png)

*Nocturne in Slate.* The sub bass is selected in both the arrangement and the
mixer. [See the rack, music editor and all four workspaces](#inside-steppe).

When you need a plugin Steppe does not have, describe it to an agent: the agent
writes a real-time-safe DSP script inside the running DAW, compiles it with the
built-in JIT, measures and refines it while you listen, and exports it as a
standalone CLAP plugin (or C++ source for CLAP, VST3 and AU). The stock plugins
are built the same way.

Steppe is pre-release (0.7.3). It is used for real work on its author's
machine, but file formats and commands can still change.

## What it does

- **One command bus & branching history.** The GUI, Lua scripts, JSON-RPC
  socket and MCP all call the same typed, schema-checked commands. Every edit
  is a version with origin tracking; you can branch, diff, merge by command
  replay (with field-level conflict reporting), and A/B render two branches.
  Unmerged branches persist across saves and autosaves so agents can propose
  work on a branch for you to review and merge.
- **Agents built in & audio measurement.** An MCP server drives the running
  GUI or a headless engine from Claude Code, Codex, or any MCP client (cloud
  or local). A bundled skill (`skill/`) teaches agents the commands, physical
  units, MIDI notation and DSP language. Built-in analysis measures loudness
  (BS.1770/R128), spectrum, pitch, envelope and stereo image, and compares
  renders against a reference.
- **Music code.** Write a score, invent a playable instrument or turn a
  recording into a kit. Hear changes in the mix, then keep the result as
  a take or an editable automation item. The [music editor](docs/guides/manual.md#music-code)
  and MCP share the same commands. In [A House on the Water](docs/demos/house-on-the-water/),
  one piano recording becomes a five-piece band. Try its
  [Water Piano](docs/demos/house-on-the-water/water-piano.instrument)
  in another song with **Library… → Open instrument…**. In [Porcelain](docs/demos/porcelain/),
  the way a pianist uses the pedal changes the tune a second player answers with.
  Build [Seven studies](docs/demos/seven-studies/) to hear the pieces side
  by side and take all seven instruments into a new song.
- **Clip launcher & performance capture.** Organize scenes and clips beside the
  arrange view, launch quantized clips or whole scenes (including audio clips
  with take FX and per-pass fades, even under a pitch-keeping master playrate),
  and capture live performances. Captured performances render bit-identically
  as heard, or commit straight onto the timeline with scene sections.
- **Context track & harmonic follow.** Author key changes, chord progressions
  (via a chord row or lead-sheet text) and song sections on the timeline. MIDI
  clips and takes can carry their own key/chord context and follow the song's
  key or chords live at playback and in the piano roll—showing sounding notes
  alongside written pitches, scale-degree editing, and one-click baking.
- **Modular racks & universal modulation.** Build modular synth and effect
  racks from stock DSP/utility/MIDI modules and hosted CLAP/VST3 plugins. Route
  modulation from rack signals, LFOs, envelopes or audio sidechains onto strip,
  send, take FX, clip FX and plugin parameters.
- **Plugins from a script.** Write plugins in a checked real-time-safe subset
  of C++20 compiled on save by a built-in JIT, with physical-unit parameters
  and optional custom editors. Edits hot-reload with a short crossfade; compile
  errors leave the running version intact with line/column diagnostics. Agents
  use `dsp_write`/`dsp_edit`, `dsp_test` (level, THD, frequency response,
  tuning), `dsp_preview` (rendered editor PNG) and `dsp_export` (ready-to-use
  CLAP or C++ project for CLAP/VST3/AU).
- **Engine, mixing & editing.** Anticipative processing for non-live tracks and
  live multiprocessing for monitored tracks, plugin delay compensation, CLAP
  and VST3 hosting with optional per-plugin process isolation, Airwindows
  console summing (Console 9 and six more encode/decode curves, chosen per
  project, level-matched), sidechains, multi-output
  instruments (up to 128 channels per track), track groups and VCAs, track
  freeze, take FX, automation (envelopes, automation items, touch/latch/write),
  audio warp and master playrate (0.25×–4×, tape or pitch-preserving), and
  recording with input monitoring, loop/punch, takes and comping. Offline
  renders are deterministic and bit-identical to real-time output.
- **Time sync & hardware MIDI.** Chase or send MIDI clock/SPP, MTC and LTC,
  with project timecode, hardware MIDI port routing and MIDI learn.
- **Stock plugins.** Marram (synth), Alder (electric piano), Rowan (electric
  bass), Larch (upright piano), Spruce (concert grand piano), Coppice
  (sampler), Pollard (drum sampler), Drumlin (acoustic drum kit), Yarrow (EQ),
  Sundew (compressor), Treeline (limiter), Gorse (transient shaper), Hickory
  (stereo utility), Sorrel (gate/expander), Teasel (saturation), Bracken
  (delay), Ghyll (reverb), Withy (chorus), Pollia (phaser), Umber (tape),
  Lichen (analyzer), Sedge (tuner), Gain and Hornbeam (guitar amp/cabinet)—all usable as CLAP plugins in any
  host, with JSON patches and physical-unit parameters.
- **Text formats & local diagnostics.** Projects, patches and FX chains are
  canonical JSON; MIDI can be written in compact text notation. Supervised
  local crash diagnostics record plugin attribution without telemetry and offer
  per-build safe-load isolation for misbehaving plugins.

## Inside Steppe

### Building instruments

In the [music editor](docs/guides/manual.md#music-code), the code for *Halos*
defines a mallet sound and exposes Body, Ring and Decay as playable controls.
Beside it, the [rack](docs/guides/manual.md#racks) shows the signal path of a
polyphonic synth. Both windows sit over the [clip launcher](docs/guides/manual.md#the-clip-launcher)
and timeline in Ochre.

![Halos source, note preview and keyboard on the left, with a patched modular synth on the right](docs/images/instruments.png)

### Four workspaces

Follow the Glass arp notes across the piano roll. From left to right, the
same passage appears in [Slate](docs/images/gui.png),
[Linen](docs/images/gui-linen.png), [Ochre](docs/images/gui-ochre.png)
and [Ion](docs/images/gui-ion.png).

![Four aligned views of the clip launcher, arrangement and MIDI editor, from graphite through cream and walnut to violet](docs/images/workspaces.png)

Choose a design in **View > [Appearance…](docs/guides/manual.md#appearance)**.
The transport can sit at the top or bottom in any design.

## Installing

Downloads for [0.7.3](https://github.com/oscillomancer/steppe/releases/tag/v0.7.3):

| Platform | Installer | Portable |
| --- | --- | --- |
| Linux (x86_64) | [steppe-0.7.3-linux-x86_64.tar.xz](https://github.com/oscillomancer/steppe/releases/download/v0.7.3/steppe-0.7.3-linux-x86_64.tar.xz) (runs in place, or `./install.sh` for your user) | the same tarball |
| macOS (Apple Silicon) | [steppe-0.7.3-macos-arm64.dmg](https://github.com/oscillomancer/steppe/releases/download/v0.7.3/steppe-0.7.3-macos-arm64.dmg) | [zip](https://github.com/oscillomancer/steppe/releases/download/v0.7.3/steppe-0.7.3-macos-arm64.zip) |
| Windows (x86_64) | [steppe-0.7.3-windows-x86_64.exe](https://github.com/oscillomancer/steppe/releases/download/v0.7.3/steppe-0.7.3-windows-x86_64.exe) (per user, no admin) | [zip](https://github.com/oscillomancer/steppe/releases/download/v0.7.3/steppe-0.7.3-windows-x86_64.zip) |

The packages are unsigned. [Installing Steppe](docs/guides/installing.md)
covers user-space installation, unsigned first-launch steps and optional stock
plugins for other hosts. The [manual](docs/guides/manual.md) covers audio
devices, projects, racks, the clip launcher, plugins and connecting an agent
over MCP.

## Building

Steppe builds with CMake, Ninja and Clang on Linux, macOS and Windows; every
dependency except SDL3, OpenGL and zlib is vendored under `third_party/`. On
Linux:

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
build/release/daw/gui/steppe              # a new project
build/release/daw/gui/steppe song.json    # open a project
```

[Building Steppe](docs/guides/building.md) lists requirements and steps for all
three platforms.

## Repository

| Path | Contents |
|---|---|
| `libs/` | Core libraries: JSON/schemas, semantic parameters, patches, MIDI/notation, harmony, sync, analysis, DSP, Airwindows console summing, command bus, control protocol, Lua |
| `modules/` | Modular rack runtime and stock modules (MIT) |
| `host/` | Plugin hosting (`clap-host` and bridge), plugin sandbox, engine, session model, local crash diagnostics |
| `daw/` | The GUI application |
| `mcp/` | The MCP server and proxy |
| `plugins/` | The stock plugins and shared extension code (MIT) |
| `skill/` | Agent skill: hand-written guides and generated command reference |
| `docs/` | Architecture decisions (`decisions/`), component contracts (`specs/`), guides (`guides/`), research and benchmarks |
| `tools/` | CI scripts, generators, packaging, benchmarks, evaluation harness, REAPER check |
| `tests/` | Integration, fuzz and real-time safety tests |
| `third_party/` | Vendored dependencies with their licenses |

Start with [ARCHITECTURE.md](ARCHITECTURE.md). Design decisions are in
[docs/decisions/](docs/decisions/), component contracts in
[docs/specs/](docs/specs/), and current state, known limits and open items in
[STATUS.md](STATUS.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for reporting bugs, pull requests, CI
and packaging. Engineering rules for people and coding agents live in
[AGENTS.md](AGENTS.md). Report security problems privately as
[SECURITY.md](SECURITY.md) describes.

## License

Steppe's DAW code is GPL-3.0-or-later; see [LICENSE](LICENSE). Stock plugins
(`plugins/`), rack modules (`modules/`) and their shared libraries remain MIT
([ADR-0033](docs/decisions/0033-daw-and-plugin-licensing.md),
[ADR-0062](docs/decisions/0062-modular-racks.md)). Third-party components keep
their own licenses; see [THIRD_PARTY.md](THIRD_PARTY.md).
