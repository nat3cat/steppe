# Music components as rack modules

A [component](music-components.md) written in music code can also become
an ordinary custom rack module ([rack.md §3.8](rack.md#38-the-library)).
The score only *declares* the export; installing it is a separate,
explicit command. This spec is the contract for the declaration
(`libs/music/src/module_lua.cpp`), the generated module source
(`libs/music/src/rack_module.cpp`, public in
`libs/music/include/supple/music/rack_module.h`) and the `music.module`
command (`host/engine/src/music_module.cpp`).

```lua
local clay = component [[
struct Clay : Processor {
    double y = 0;
    double process(double x, double heat) {
        y += 0.1 * (tanh((1 + 4 * heat) * x) - y);
        return y;
    }
};]]
module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})
play(clay(saw(pitch), 0.3), 0, 'C4', 1)  -- the score still uses it as before
```

```json
{"command": "music.module", "args": {"source": "<the program above>"}}
```

installs `Clay` in the module library under the name `clay` with the id
`<vendor id>.music-module.clay`; `module.add {"rack": ..., "type": <id>}`
places it like any other module.

The export runs as a standalone program at 48 kHz. If a score reads a
recording or MIDI part, extract its component and module declarations into
a separate program. A dry run checks for ID conflicts before installation.

## The declaration

```
module(name, component, ports)
ports := {inputs = {<parameter> = port, ...}, output = port?, description = text?}
port  := kind | {kind = kind, normal = number?, help = text?}   -- normal: inputs only
kind  := 'audio' | 'cv' | 'pitch' | 'gate' | 'unipolar' | 'phase'
```

- `name` is the module's display name (`ModuleInfo.name`): 1 to 63
  letters, digits, spaces, `-` or `_`, starting with a letter.
- `component` is the function `component [[...]]` returned, itself, not a
  signal made by calling it.
- `inputs` names every `process()` parameter of the component exactly once,
  in any order; ports follow `process()` order. Each gets a kind (the rack
  convention and factory: `audioIn`, `cvIn`, `pitchIn`, `gateIn`,
  `unipolarIn`, `phaseIn`), an optional `normal` (what the port reads with
  no cable, default 0, finite) and optional `help`.
- `output` is the one output's kind, default `'audio'`, optionally with
  `help`.
- `help` and `description` are at most 200 printable ASCII characters.
  Left out, a generated sentence is used.

### Purity

Evaluating `module()` checks the declaration and records it in the plan
(`Plan::exports`, in call order). It returns nothing. It schedules no
event, adds no node to any voice, charges no voice work, touches no file
and installs nothing: a program with and without the declaration has the
same events, voices, components and rendered samples (tested). Every
music command other than `music.module` ignores exports. A program that
only exports, with no events, still fails `music.empty` except where a
caller sets `Context::allowInstrumentOnly`, which now also accepts a
program with at least one export.

### Refusals

Each is a source error with `loc` at the `module()` call's line and a
hint, code `music.module` unless noted:

| Declaration | Message |
|---|---|
| name not a string; ports not a table; wrong argument count | `music.arguments` |
| a bad name | `'<name>' is not a module name` |
| a signal (`clay(x, h)`) | `module() exports a component, not a signal` |
| a Lua function or built-in such as `lowpass` | `module() exports a component, not a Lua function or built-in signal` |
| anything else | `module() exports a component made with component [[...]]` |
| a field other than `inputs`, `output`, `description` | `module() does not take '<field>'`; the hint explains `outputs` (one output), `params`/`knobs`/`controls` (no knobs yet: patch into an input), `stereo`/`poly`/`voices`/`channels` (already polyphonic), `id`/`vendor`/`name`/`version` (chosen by `music.module`), `tags`/`width`/`height`/`panel` |
| ports named by non-strings | `module()'s ports are named by strings` |
| `inputs` not a table | `inputs is a table of process() parameters and their kinds` |
| a name that is no parameter | `<Component> has no input '<name>'`, hint listing them |
| a missing parameter | `inputs does not give a kind for <parameter>` |
| an unknown kind, or a value neither kind nor table | `input <p> has no kind '<k>'` / `input <p> needs a kind` |
| an unknown field in a port table | `input <p> does not take '<field>'` |
| a normal that is not a finite number | `input <p>'s normal is not a finite number` |
| help or description too long or not printable ASCII | `... is not a short line of plain text` |
| a parameter with no valid port key (`_x`) | `input <p> makes no port key` |
| two parameters with one key (`aB`, `a_b`) | `inputs <p> and <q> make the same port key <k>` |
| a second export of the same name or library name | `module '<n>' is already exported (line L)` / `modules '<a>' and '<b>' would share the library name <slug>` |
| a seventeenth export | `use at most 16 module exports` (`kMaxModuleExports`) |

Where several fields are wrong, the first in byte order is reported, so
the error does not depend on Lua's table order.

### Keys and names

- A port's key is its parameter in snake_case, as the module compiler
  derives keys from member names (`inHz` → `in_hz`); it must match
  `[a-z][a-z0-9_]*`. Its display name is the parameter as written.
- The output's key is `out`, or `output` when an input's key is `out`
  (then `out_1`, ...). Its display name is `Out`, or `Output` when an
  input is named `out` or `Out`.
- The export's *slug* is its name in lower case with every other run of
  characters one `-` (`Clay Hot` → `clay-hot`): the default library name
  and the default id's last label.

## The generated module

`rackModule(program, name, options)` returns the source of one module
file. It is pure: the same program, export and id give the same bytes,
and components that differ only in comments or spacing give the same
source (it is written from the canonical text). The file:

1. `#include <supple/script.h>`, then a comment naming the export and
   quoting the component's canonical text (comment lines only).
2. `struct MusicModule : Module` with `ModuleInfo` `name`, `id`,
   `vendor = "Music code"`, `version = "1.0.0"`, the description, and tags
   `music-code`, `poly`. No `panel()`: the automatic layout.
3. One `Input in<k>` per parameter (`<kind>In("<parameter>")
   .withKey("<key>")[.normal(n)].help(...)`) and `Output out`. No
   parameters (knobs).
4. With state fields, `struct ChannelState { double s<k> = <init>; ... }` and
   `Array<ChannelState, 16> lanes`. With delays, a `DelayPool` with one `Buffer` per channel holding one
   ring per delay call, with [music-delay](music-delay.md)'s lanes, ring
   lengths, tap convention and read/push arithmetic (`DelayNote`).
5. `prepare()` sets every channel's fields to their declared values and
   prepares the pool at the sample rate.
6. `process(frames)` runs, for each channel `c < channels()` and frame
   `i`, the body `Component::writeBody` prints (the same instructions,
   order, finiteness check and settling as `Component::step` and the live
   instrument) with inputs `in<k>[c][i]`, state `s.s<k>` of
   `ChannelState& s = lanes[c]`, rate `sampleRate()`, temporaries prefixed `m_`,
   and delay lanes `delays.read(c, k, ...)` / `delays.push(c, k, ...)`;
   then `out[c][i] = m_out`.

Meaning in a rack:

- **Polyphony.** Every port carries up to 16 channels. The module runs
  `channels()` channels, the widest connected input; the output has that
  width. A mono cable reaches every channel; past a poly cable's width an
  input reads 0; an unconnected input reads its normal on every channel
  (rack.md conventions, unchanged).
- **Independent state.** Each channel has its own fields and delay
  lanes, and each placed module its own channels. A channel keeps its
  state while it plays; one that stops being run keeps what it had and
  continues from it if run again. A new or rebuilt instance, a
  `prepare()` and the rack's `restart()` (which restores the prepared
  struct) start every channel from the declared values with empty delay
  lanes.
- **Per sample**, a channel does exactly what
  [Meaning of one sample](music-components.md#meaning-of-one-sample)
  says, with `rate` the rack's sample rate: a non-finite result outputs 0
  and resets that channel's fields; tiny fields settle to 0. The output is
  not clamped.
- **Delays** are admitted by `checkDelayLayout` as a voice's are. Each
  placed module holds `16 × delayVoiceElements(delays, rate)` doubles,
  sized in `prepare()` at the actual rate.

Tests (`host/engine/tests/test_music_module.cpp`) compile the source with
the module compiler and run it through `rack::test::ModuleHarness`: three
poly channels each match a hand-written one-pole saturator within 1e-12
with a mono `heat` cable reaching all; a disconnected input reads its
normal; a feedback delay rings at exactly 480-frame intervals (0.5, 0.2,
0.08) per channel from that channel's own impulse.

### Not supported yet

Knobs (parameters), more than one output, stereo pairs as one port,
Lua functions or built-in signal graphs as the exported code, buffers,
custom panels and drawing. Each is refused at the declaration with a
hint, or simply not offered; none is silently dropped.

## `music.module`

| Command | Kind | Contract |
|---|---|---|
| `music.module` | action | `{source \| library, export?, name?, id?, dry_run?, include_source?}` → `{name, path, ok, diagnostics, type, reloaded?, playing?, export, id, ports: {inputs: [{key, input, kind, normal}], output: {key, kind}}, installed, source?}` |

- Exactly one of `source` (a program) or `library` (a saved program's
  name, run with its saved length and seed); otherwise
  `command.invalid_args`.
- The program is compiled at 48 kHz with `allowInstrumentOnly` and
  `inspectOnly`, so a program with only exports, or one over the render
  budget, still exports. Any compile error is returned as `music.check`
  returns it (refused declarations included).
- `export` names the declaration; it may be left out when there is
  exactly one. Otherwise `music.module` at `/export` with the names in
  the hint.
- `id` defaults to `<vendor id>.music-module.<slug>` and must be a
  reverse-DNS name (`music.module` at `/id`). Built-in ids are refused as
  `module.write` refuses them (`module.id_taken`).
- The source is compiled before anything is saved; one that does not
  compile is never written (`music.module` at `/export`; this is a bug).
- **Placement.** `name` is the library name. Without it: the name a
  library module with the same id already has (installing again replaces
  it), else the slug, else the first free `slug-2`, `slug-3`, ...
  (`availableModuleName`). A given `name` holding a different module is
  `music.module` at `/name`.
- Then the source is saved as `module.write` saves it
  (`saveLibraryModule`): the catalog takes the type at once, racks
  playing that id are rebuilt (`reloaded`), and a project's copy gives
  way. With `dry_run` nothing is saved or changed; the result has
  `installed: false` and the would-be `name`, `path`, `type` and the
  `source`. `include_source` adds `source` to an install.

The installed file is a normal library module: `module.get`, `module.edit`,
`module.fork`, rack presets and project copies treat it like any other.
Editing it by hand is allowed, but installing the export again replaces
it.

## C++ interface

```cpp
namespace supple::music {
inline constexpr const char* kModuleExportCode = "music.module";
inline constexpr std::size_t kMaxModuleExports = 16;
enum class PortKind { Audio, Cv, Pitch, Gate, Unipolar, Phase };
std::string_view portKindName(PortKind);
std::optional<PortKind> portKindNamed(std::string_view);
struct RackModulePort { std::string input, key; PortKind kind; double normal; std::string help; };
struct ModuleExport {
    std::string name, slug, component;
    std::vector<RackModulePort> inputs;
    PortKind output; std::string outputKey, outputHelp, description;
    int line; std::size_t states, instructions, delays; std::string canonical;
};
std::vector<ModuleExport> moduleExports(const Program&);
std::string defaultRackModuleId(std::string_view slug);
struct RackModuleOptions { std::string id; };
struct RackModule { ModuleExport exported; std::string id, source; };
Result<RackModule> rackModule(const Program&, std::string_view name = {},
                              const RackModuleOptions& = {});
}
```

`delay_pool.h` is unchanged: the module writes its own per-channel pool
text, so instrument scripts and IDs do not change.
