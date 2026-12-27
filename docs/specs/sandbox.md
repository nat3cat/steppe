# The plug-in sandbox

`<slug>-sandbox` plays plug-ins without the DAW: load some, set them in physical
units or as a patch, render a phrase, measure it, compare, and try again. An
agent drives it over MCP, a script from the command line. It is also how our own
plug-ins and DSP scripts are tested.

| part | code |
|---|---|
| the session: instances, chain, renders, presets, transactions | `host/sandbox/src/session.cpp` |
| the offline renderer, which the engine's `dsp.test` uses too | `host/sandbox/src/render.cpp` |
| commands and the host behind them | `host/sandbox/src/commands.cpp`, `host/sandbox/src/analysis_commands.cpp` |
| tuning parameters towards a sound | `host/sandbox/src/optimize_commands.cpp`, see [optimizer](optimizer.md) |
| `dsp.*` and the plug-in lists, shared with the engine | `host/commands` |

The arguments, results and errors of its commands are in
[`skill/generated/sandbox/`](../../skill/generated/sandbox/index.md), and how a
plug-in is loaded in [plug-in hosting](plugin-hosting.md).

## A session

A session holds **instances** (`in_1`, …), a **chain** of them in playing order
whose first may be an instrument, the **renders** it made (`rd_1`, …) and its
settings. An id is never used twice, also after a rollback.

Audio is named by a render's id or by a path. Only `rd_` and digits is an id, so
`rd_reference.wav` is a file.

A session writes to its work folder: `--workdir`, or a new one under
`<cache>/<slug>/sandbox/`. Starting without `--workdir` removes such folders
nothing was written in for 30 days, except those with saved presets. Every
command is logged there in `commands.ndjson`.

Plug-ins are found in this order: `--plugin-path`, the stock folder, the
standard folders. They load in this process.

## Rendering

`render` turns notation, a MIDI file or an audio file into a WAV, through the
chain:

1. Every instance is activated at the session's rate and block size. Its ports
   are checked again after that, because activation may change them
   (`render.layout`). The chain is stereo: a wider plug-in gives and takes its
   first two channels, and one without an output (a meter) passes on what it hears.
2. Blocks are processed one after another. Notes and parameter changes land on
   their sample. The transport runs, and the floating-point mode is the engine's.
3. After the music the tail follows, until every plug-in's reported tail has
   ended or the output stayed below −120 dBFS for 200 ms, and no longer than the
   session's limit. The tail is asked again after every block, since it may
   change while the chain plays. A plug-in that reports none, or an endless one,
   leaves the end to the silence and the limit. If nothing over −120 dBFS came
   of an endless one, the render ends with the music.
4. The chain's latency is cut from the start.

**Two renders of the same session are identical bit for bit**
(`host/sandbox/tests/test_render.cpp`), and a chain sounds here as it does in the
DAW. A render has at most 2²⁵ frames, about 11 minutes at 48 kHz. What is out of
range is refused before any audio is allocated.

`preview` adds a 16-bit WAV with seeded dither. It is no MP3, because the sandbox
does not link the DAW's encoder. `include_audio` hands the file to an MCP client,
up to 16 MiB.

`RenderRequest::sidechain` feeds a key to the first plug-in of the chain.
`dsp.test` and `dsp.preview` use it. Both render the plug-in alone, so the key
always reaches the one that is tested.

## Parameters and patches

A plug-in with our [semantic parameters](semantic-params-extension.md) is set by
key and in physical units, and its patch is text. The plug-in checks units and
ranges itself; its errors come back with paths into the caller's arguments. Any
other plug-in is set by CLAP id or name, as a number or as the text it would
show.

A plug-in whose schema does not match its own parameter list is treated as one
without. A command that must answer with a current value and gets none reports
`sandbox.plugin_contract`.

## Presets

A preset is a `supple.preset/1.0` document in
`<preset folder>/<plug-in>/<name>.json`, in the same place and form as the DAW's
([session model](session-model.md)), of up to 256 MiB as there. A newer schema is
refused before anything changes. A plug-in's own factory patches are listed and loaded with
`source: "factory"`, in the plug-in's order, and are never written. Loading one
sets every parameter, those it does not name to their defaults.

## Transactions

A batch is all or nothing. Before it, and before each command in it, the session
keeps the state of its instances, the chain, the settings and the set of
renders; a failure puts them back and deletes the renders made since. A plug-in
that cannot say its state makes the batch fail before it starts
(`sandbox.snapshot_failed`). If putting back fails too, the reply names every
instance it failed for, and the batch ends even if a Lua script catches the
error.

## DSP scripts

The `dsp.*` commands are the same ones the engine has, over the session's own
script library, `<workdir>/scripts`. Without `--workdir` it is the user's. What
scripts can do is described in the
[guides](../../skill/guides/dsp-language.md); how they are compiled and exported
in [DSP scripts](dsp-scripts.md).

**One script for each plug-in id.** The player offers one plug-in for an id, so
`dsp.write` refuses a script whose id another one has, and `dsp.test`,
`dsp.preview` and `dsp.export` refuse a name whose id is shared
(`dsp.id_taken`).

**`dsp.edit` changes all or nothing.** Each `old` must be in the script exactly
once, as the edits before it left it. When it is not, the error says where it is,
or where the longest part of it that matches ends. A script keeps its line
endings.

### What `dsp.test` measures

Each signal goes through a fresh instance with the same patch. `automation`, a
`sidechain` key and custom `notes` apply to every signal, including silence.

- A time becomes a sample with `llround(time × rate)`. At the same sample,
  parameters change before notes end, and notes end before others begin.
- `automation` holds each value until the next. The render is compared with one
  without it: `excess_step` is how much larger the largest jump between two
  samples became. More than four times the plain one and above 0.05 warns of
  clicks. It is a quick check, not proof: a large change of sound jumps too.
- `sidechain` compares the level in the middle half of the key with the same
  stretch under a silent key. `gain_change_db` is negative when the plug-in
  ducks, and null when either is below −120 dBFS.
- With either, `gain_db` describes a changing render, and distortion and the
  impulse response are left out. `cpu_percent` counts all passes, three at most.
- `meters` are what the plug-in last reported before the tail.
- What a script [traces](trace-extension.md) comes back in intervals, for finding
  out where a number goes wrong.

### Pictures

`dsp.preview` draws the editor without a window, after playing a signal and
sending the requested mouse and keyboard events through the
[editor-picture extension](editor-picture-extension.md). The same state gives
the same picture on the same machine. Without a usable renderer it answers
`dsp.no_picture` and why.

### File names

A saved WAV or PNG is named after the plug-in: up to 64 letters, digits, `.`, `_`
and `-`. An id that does not fit, or that ends like such a name, gets a hash of
the whole id, so two ids never share a file. The result has the path.

## Lists of plug-ins

`plugin.list` and `plugin.scan` are built in one place for both programs
(`host/commands/src/scan.cpp`). Each carries the report of the scan it came from:
which modules failed and why, warnings, and how many were known already. It
belongs to that list and stays with it, whatever is scanned later. An empty list
has a report too.

## Command line

```
<slug>-sandbox --mcp       an MCP server on stdin and stdout
<slug>-sandbox serve       a server on a local socket
<slug>-sandbox exec        one command or batch, then the end
<slug>-sandbox registry    the commands as Markdown, MCP tools or Lua
```

`--help` lists the options. They are read by the code the engine uses
(`libs/command-bus`).

## Tests

`sandbox.tests` uses the smallest instrument that proves its point: the plug-ins
in `host/clap-host/tests/fixture_plugins.cpp`, the scripts in
`plugins/suite/examples`, and the Marram [session reader](session-readers.md) where it takes a real synth.
`sandbox.mcp-sound-design` works as an agent would: over MCP it loads a synth,
patches it, renders, measures, compares and optimizes.
