# Stock plug-ins

Each stock plug-in is one [DSP script](../skill/guides/dsp-language.md), compiled natively together with
Script Player ([why](../docs/decisions/0011-stock-plugins-from-template.md)). `plugins/stock/CMakeLists.txt`
lists them, and [their spec](../docs/specs/stock-plugins.md) says what they promise.

| Folder | Holds |
|---|---|
| `plugins/<name>/script/` | the plug-in: DSP, parameters, factory patches, editor |
| `plugins/common/script/` | parts several stock scripts share: palettes, editor widgets, small DSP |
| `plugins/<name>/test/` or `tests/` | processor tests in C++, where it needs its own |
| `plugins/<name>/samples/` | factory audio, embedded as `factory:<name>`, CC0 |
| `plugins/stock/` | the shared build, its checks, and `response/` with a measurement for each plug-in |
| `plugins/suite/` | compiler, runtime, Script Player, semantic parameters |
| `plugins/template/` | the framework, and what a source export contains |
| `plugins/common/` | host-side test programs and profiling tools |
| `plugins/common/fit/` | measurements shared by the instrument fit tools |
| `plugins/legacy/` | [session readers](../docs/specs/session-readers.md), built in `build/<preset>/plugins/sessions/` |

A build puts one `.clap` for each plug-in, with its licence and notices, in `build/<preset>/plugins/clap/`.
`SUPPLE_PLUGIN_VST3=ON` with `VST3_SDK_ROOT` adds VST3.

## Changing one

1. Copy the whole script, `build/dev/plugins/stock/stock-<name>/<name>.cpp`, to a scratch folder and give it
   a temporary `Info.id`. Work on it with `dsp.write`, `dsp.test` and `dsp.preview`, over MCP or with
   `steppe-sandbox exec '<json>' --workdir <scratch>`.
2. Carry the change back into `plugins/<name>/script/<name>.cpp`, which keeps its includes and its own id. Ids, parameter keys and factory sample names are permanent.
3. Build and test it:

   ```sh
   cmake --build build/dev --target plugin-<name>
   ctest --test-dir build/dev -R '^plugin\.<name>\.' --output-on-failure
   ```

4. Update the parameters' `.help()` texts and the plug-in's spec.

For a new one, also add a `stock_plugin(...)` line to `plugins/stock/CMakeLists.txt` and
`plugins/stock/response/<name>.py` with a `check(t)` that measures what the plug-in promises.

Put mouse and keyboard checks in `editor(t)` beside `check(t)`. With a GUI build,
the runner checks the light from the opening view and each `t.preview(...)`.
It samples [relative luminance](stock/response/light.py) across the window
and in overlapping squares to catch a bright panel on an otherwise dark desk.
Inspect the pictures too, including selected, disabled and alternate controls.

[The factory renderer](../tools/factory-samples/render.py) plays Moraine's
scores through the stock instruments and effects and Shoal's through
[a percussion synthesizer](../tools/factory-samples/percussion.py).
Use `--out` to audition
changed scores without touching a shipped sound. The session readers
Coppice and Pollard keep their recordings of Marram.
Instruments fitted to recordings follow [fitting](../docs/specs/fitting.md).

Each public stock processor also runs the [common checks](common/tests/guarantees.cpp)
against its own catalog. These include project-rate defaults and factory sounds,
embedded file references, and clean history after a bad sample on either input.
Keep optional rate controls at `Off` or `Sample` in every factory patch.

## Profiling

Use `clap-bench` to compare mean cost across factory sounds and
`clap-worstblock` for the most expensive audio callback. With the latter,
use `--preset` for a named factory sound, `--patch` for a semantic merge
patch or both to measure an edit to a sound. Each run starts in a fresh
instance. For example, stress the shortest stretch window under a chord.

```sh
build/dev/plugins/common/clap-worstblock build/dev/plugins/clap/Moraine.clap \
    com.suppleaudio.moraine --scenario pedal16 --rate 48000 --block 64 \
    --patch '{"params":{"engine":"stretch","grain":12,"speed":68}}'
```

## Shared parts

A stock script takes a part with `#include "../../common/script/knee.h"`, once: at the top with the others, or
after the constants the part says it needs. A part includes nothing itself. C++ reads it as any include. The
script compiler opens no files, so `stock-catalog` puts the parts in place first and leaves the whole script
beside the plug-in's other generated files. Scripts outside `plugins/` cannot include them.

## Editor probes

`plugin.<name>.embedding` opens each editor in a real host window. On macOS it runs with the other tests. On
Linux and Windows it needs `SUPPLE_EDITOR_PROBE_TEST=1`, which CI sets, because it takes over the screen.
Rill and the Gain session reader also get the overlapping-window check on
Linux and run without a host timer on Windows. On macOS the longer set
of lifecycle checks includes Cirrus, Cairn and the Yarrow and Larch session
readers. Set `SUPPLE_TESTS_FULL=1` for the long version on every editor.
