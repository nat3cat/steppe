# Steppe

Steppe is a digital audio workstation for Linux, macOS and Windows that you can
play, and that you can hand to an agent. Everything the mouse can do is a
command. So is everything a script or a language model can do, and they are the
same commands with the same undo.

![Nocturne playing in Slate, with audio and MIDI tracks, pad volume automation, the mixer and the plug-in browser](docs/images/nocturne.png)

It is pre-release software (0.7.3), used for real work on its author's machine.
File formats and commands can still change, and
[some things don't work yet](docs/known-limits.md).

## Working in it

**The timeline** records audio and MIDI, loops into takes, comps them, stretches
and warps audio, and automates anything with a knob. The song has a key and
chords of its own on the ruler, so a MIDI part can follow the harmony when you
change it.

**The clip launcher** sits beside the timeline. Play scenes and clips live, then
keep the performance: as a render that is identical to what you heard, or as
ordinary items on the timeline.

**Racks** are modular synths and effects with real cables. Patch from about 150
modules and your own CLAP and VST3 plug-ins, and send any signal in the rack to
a knob elsewhere in the project.

**Agents** connect over MCP to the app while it runs. They read the project,
write notes and patches, measure loudness and spectrum, and render. Every edit
is a version, so an agent can work on a branch and you can listen to both before
you merge. [Connecting one](docs/guides/manual.md#agents-mcp) takes a line of
configuration.

**Plug-ins you need and don't have** can be written on the spot, by you or by an
agent: a small, checked part of C++ that compiles as you save and keeps
playing. Export one as a CLAP for other hosts, or as source for CLAP, VST3 and
AU. The [stock plug-ins](docs/specs/stock-plugins.md) are made this way.
You can play a string section, a wind quintet or a set of vintage keys,
[find a ringing note](docs/guides/manual.md#finding-a-ring-with-cirrus) in
a recording and tame it, or put the band in a room you design.

![Halos source, note preview and keyboard on the left, with a patched modular synth on the right](docs/images/instruments.png)

**Music code** is for writing a score or an instrument as a Lua program. In
[A House on the Water](docs/demos/house-on-the-water/) one piano recording
becomes a five-piece band; in [Porcelain](docs/demos/porcelain/) the pianist's
pedalling changes the tune a second player answers with. Both build themselves
into a project you can open and take apart.

It comes in four designs, chosen in **View > Appearance…**.

![Four aligned views of the clip launcher, arrangement and MIDI editor, from graphite through cream and walnut to violet](docs/images/workspaces.png)

## Installing

Downloads for [0.7.3](https://github.com/nat3cat/steppe/releases/tag/v0.7.3):

| | installer | portable |
| --- | --- | --- |
| Linux (x86_64) | [tar.xz](https://github.com/nat3cat/steppe/releases/download/v0.7.3/steppe-0.7.3-linux-x86_64.tar.xz), then `./install.sh` | the same file, run in place |
| macOS (Apple Silicon) | [dmg](https://github.com/nat3cat/steppe/releases/download/v0.7.3/steppe-0.7.3-macos-arm64.dmg) | [zip](https://github.com/nat3cat/steppe/releases/download/v0.7.3/steppe-0.7.3-macos-arm64.zip) |
| Windows (x64) | [exe](https://github.com/nat3cat/steppe/releases/download/v0.7.3/steppe-0.7.3-windows-x86_64.exe) | [zip](https://github.com/nat3cat/steppe/releases/download/v0.7.3/steppe-0.7.3-windows-x86_64.zip) |

They install for your user only and are not signed, so macOS and Windows ask
before the first start. [Installing Steppe](docs/guides/installing.md) says what
to click. Then the [manual](docs/guides/manual.md) starts with choosing an audio
device.

## Building

CMake, Ninja and Clang; everything except SDL3, OpenGL and zlib is in the
repository. On Linux:

```sh
cmake --preset release
cmake --build --preset release
build/release/daw/gui/steppe
```

[Building Steppe](docs/guides/building.md) has the packages to install and the
steps for macOS and Windows.

## Reading the source

[ARCHITECTURE.md](ARCHITECTURE.md) is the map: what runs on which thread and
where to look. [docs/](docs/README.md) lists the rest. To report a bug or send a
change, see [CONTRIBUTING.md](CONTRIBUTING.md); for a security problem,
[SECURITY.md](SECURITY.md).

## License

The DAW is GPL-3.0-or-later ([LICENSE](LICENSE)). The stock plug-ins, the rack
modules and the libraries they use are MIT, so you can build on them in other
hosts. Dependencies keep their own licenses, listed in
[THIRD_PARTY.md](THIRD_PARTY.md).
