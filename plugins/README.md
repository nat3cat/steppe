# Stock plugins

The twenty-four stock plugins are DSP scripts (ADR-0047, ADR-0109) compiled natively as C++ in one shared build defined in `plugins/stock/CMakeLists.txt`. Each plugin produces its own CLAP module under `build/<preset>/plugins/clap/` along with `<Artifact>-LICENSE.txt` and `<Artifact>-NOTICES.txt` (and `Contents/Resources/` copies inside macOS bundles). Setting `SUPPLE_PLUGIN_VST3=ON` with `VST3_SDK_ROOT` also builds a per-product VST3 module when `SUPPLE_PACKAGE_ONLY` is off.

| Folder | Plugin | Id |
|---|---|---|
| `yarrow` | Yarrow, the equaliser | `com.suppleaudio.yarrow` |
| `sundew` | Sundew, the compressor | `com.suppleaudio.sundew` |
| `treeline` | Treeline, the limiter | `com.suppleaudio.treeline` |
| `gorse` | Gorse, the transient shaper | `com.suppleaudio.gorse` |
| `hickory` | Hickory, the stereo utility | `com.suppleaudio.hickory` |
| `sorrel` | Sorrel, the gate and expander | `com.suppleaudio.sorrel` |
| `teasel` | Teasel, the saturation | `com.suppleaudio.teasel` |
| `bracken` | Bracken, the delay | `com.suppleaudio.bracken` |
| `ghyll` | Ghyll, the reverb | `com.suppleaudio.ghyll` |
| `lichen` | Lichen, the analyzer | `com.suppleaudio.lichen` |
| `marram` | Marram, the synthesizer (`docs/specs/marram.md`) | `com.suppleaudio.marram` |
| `withy` | Withy, the chorus | `com.suppleaudio.withy` |
| `pollia` | Pollia, the phaser | `com.suppleaudio.pollia` |
| `umber` | Umber, the tape machine | `com.suppleaudio.umber` |
| `sedge` | Sedge, the chromatic tuner | `com.suppleaudio.sedge` |
| `gain` | Gain, a level change | `com.suppleaudio.gain` |
| `hornbeam` | Hornbeam, the guitar amp and cabinet | `com.suppleaudio.hornbeam` |
| `coppice` | Coppice, the sampler (`docs/specs/coppice.md`) | `com.suppleaudio.coppice` |
| `pollard` | Pollard, the drum sampler (`docs/specs/pollard.md`) | `com.suppleaudio.pollard` |
| `drumlin` | Drumlin, the acoustic drum kit (`docs/specs/drumlin.md`) | `com.suppleaudio.drumlin` |
| `alder` | Alder, the electric piano (`docs/specs/alder.md`) | `com.suppleaudio.alder` |
| `rowan` | Rowan, the electric bass (`docs/specs/rowan.md`) | `com.suppleaudio.rowan` |
| `larch` | Larch, the antique upright piano (`docs/specs/larch.md`) | `com.suppleaudio.larch` |
| `spruce` | Spruce, the modern concert grand piano (`docs/specs/spruce.md`) | `com.suppleaudio.spruce` |

## Shared build and isolated template builds

`plugins/stock/CMakeLists.txt` compiles the shared framework, runtime, GUI, CLAP implementation and default layer (`plugins/suite/export/product/Layer.cpp`) once, drawing from `plugins/template/` (maintained directly in Steppe) and `plugins/suite/`. Each `stock_plugin(...)` target attaches its `Layer.cpp` (or the shared `stock-layer` objects) alongside its catalog and assets so both the plugin modules and `plugin.<name>.processor` tests link the same layer into self-contained binaries. In non-sanitized Debug builds, native `stock-<name>` targets and `product-core`'s hot sources (`Definition.cpp`, `script_files.cpp`, `runtime.cpp`) compile at `-O2` while keeping debug symbols, assertions and strict floating point (`cmake/Defaults.cmake`). On macOS with GUI enabled, each plugin builds prefixed Pugl and NanoVG Metal objects to keep Objective-C class names unique across loaded modules.

At build time, `plugins/suite/compiler/Compiler.cmake` (`supple_script_compiler`) builds the shared script compiler for the host, `stock-catalog` and `Script Player`, embedding `plugins/suite/runtime/include/supple/sampler.h` via `Bin2c.cmake`. `stock-catalog` (`plugins/stock/catalog.cpp`) compiles `plugins/<name>/script/<name>.cpp`, checks that `Info.name`, `Info.id` and `Info.version` match the `stock_plugin` entry, and generates `Catalog.cpp` from `plugins/suite/export/product/Catalog.cpp.in` using `supple::scriptc::catalogFields` (the same helper `dsp.export` uses). Each module supplies `product::info::kName` and `product::info::kVendor` (`plugins/stock/ProductInfo.h`). The suite derives the four-character state tag from `Info.id`, matching `Script Player` so saved sessions transfer cleanly.

`plugins/CMakeLists.txt` keeps the isolated `ExternalProject` template workflow (`supple_add_template_product`) for `Script Player` (`plugins/suite/player`), which runs the framework's own tests once. `plugins/template/framework/cmake/PatchedSource.cmake` hashes the copied source files (excluding `.git`) into `.supple-copy`, or reads `.supple-pin` for immutable pins, so unchanged patched dependencies are reused across CMake reconfigurations for both unpacked archives and local checkouts while edited or deleted files trigger a refresh. `plugins/suite/suite.cmake` and `script-export-kit` share MIT `libs/core-json` and `libs/core-base` (`chars.h`, `chars.cpp`, `result.h`) across stock plugins, `Script Player` and standalone `dsp.export` (`format: "source"`) projects. Standalone exports build in isolation from `plugins/template/` and are verified by `plugin.export.source` (`docs/specs/sandbox.md` §7).

## Plugin folder layout

Shared infrastructure lives in `plugins/stock/`, `plugins/common/`, `plugins/suite/` and `plugins/template/` (see `plugins/AGENTS.md`). Each stock plugin folder `plugins/<name>/` holds only its own files.

- `script/<name>.cpp` holds the plugin's DSP, parameters, factory patches and editor in the language documented in `skill/guides/dsp-language.md`. Coppice and Pollard also include the bundled `#include <supple/sampler.h>` library (`plugins/suite/runtime/include/supple/sampler.h`).
- `test/*.cpp` or `tests/*.cpp` (optional) builds direct processor regression tests as `plugin.<name>.processor`.
- `samples/*.flac` (optional) provides factory audio files that `stock_assets` automatically embeds via `Bin2c.cmake` as `factory:<name>`, so replacing a file takes a rebuild without reconfiguring CMake. Coppice and Pollard render their samples from Marram via `recipes.json` and `tools/factory-samples/render.py` (`--check` verifies byte identity), under CC0 (`LICENSE` beside them).
- `Layer.cpp` (optional) overrides the shared default layer when a plugin adds custom CLAP extensions, as `plugins/drumlin/Layer.cpp` does for `CLAP_EXT_NOTE_NAME`.

Audio measurement checks live together in `plugins/stock/response/`: `run.py` and `harness.py` (Python stdlib only) drive `<slug>-sandbox` in a private home (`dsp.test` and `analyze`), and each plugin's `plugins/stock/response/<name>.py` defines `check(t)` for `plugin.<name>.response`.

## Product checks and regressions

`plugins/stock/Tests.cmake` registers per-product checks for every stock plugin.

- `plugin.<name>.stereo` and, for effects, `plugin.<name>.mono` exercise the built CLAP with `host_smoke.cpp`, using the knob, `TRANSPARENT` flag and optional `LATENCY` parameter declared in `stock_plugin(...)`.
- `plugin.<name>.processor` runs any C++ tests under `test/` or `tests/`.
- `plugin.<name>.reset`, `plugin.<name>.reset-stepped`, `plugin.<name>.blocks`, `plugin.<name>.state`, `plugin.<name>.semantic` and `plugin.<name>.response` (`plugins/stock/response/<name>.py`) verify reset determinism, block-size invariance, damaged-state handling, semantic conformance and DSP behavior.
- `plugin.<name>.exports` and `plugin.<name>.unload` check exported symbols and clean unload on Linux. When `SUPPLE_PLUGIN_VST3=ON` (and `SUPPLE_PACKAGE_ONLY` is off), `plugin.<name>.vst3-exports` and `plugin.<name>.vst3-unload` run on Linux, and `plugin.<name>.module-ownership` runs on Windows.
- `plugin.<name>.embedding` runs the platform editor probe when `SUPPLE_BUILD_GUI` is on (see [Editor probes](#editor-probes)).
- `plugin.<name>.validator` runs `tools/validator/run.sh` in non-sanitized builds (label `slow`).

`plugins/CMakeLists.txt` also registers `stock-marram.tests` and `stock-nonfinite.tests`. The bundled `<supple/sampler.h>` include rules and `Param::repeat` behavior are checked by `script-compiler.tests` (`plugins/suite/compiler/tests/test_compiler.cpp`) and `script-examples.tests`.

### Editor probes

When `SUPPLE_BUILD_GUI` is on, `plugins/stock/Tests.cmake` registers `plugin.<name>.embedding` through `plugins/editor_probes.py` (`RESOURCE_LOCK plugin-editor-screen`, label `tsan-skip`), with each `plugin-<name>` target depending on its probe executable.

- **macOS (`stock-probe`, `clap_probe.cpp`):** runs in the ordinary suite locally and in CI without `SUPPLE_EDITOR_PROBE_TEST=1`. Every stock product opens its editor with a live audio or note path and checks the realized Cocoa view size against CLAP. By default, most run `stock-probe <plugin> 400 --reopen --resize` directly in one pass; `gain`, `yarrow`, `larch`, plugins with a custom `Layer.cpp` (such as `drumlin`), and all stock plugins under `SUPPLE_TESTS_FULL=1` run the eight-scenario template script (`plugins/template/.github/scripts/clap-probe-mac.sh`).
- **Linux (`stock-probe`, `x11_probe.cpp`) and Windows (per-product `stock-<name>-probe`, `win32_probe.cpp`):** require `SUPPLE_EDITOR_PROBE_TEST=1` (exit 77 otherwise), launched directly by Python so Windows shows the first host window (CMake `execute_process` starts Windows children hidden). `gain`, custom `Layer.cpp` plugins, and `SUPPLE_TESTS_FULL=1` runs also execute `x11_overlap_test.sh` (Linux) or `--no-host-timer` (Windows).
- **`Script Player`:** `plugin.player.embedding` runs its nested CTest on-screen probes through `plugins/editor_probes.py` on Linux and Windows when `SUPPLE_EDITOR_PROBE_TEST=1` (macOS runs its probe inside `plugin.player.ctest`).

## Changing or adding a stock plugin

1. Copy `plugins/<name>/script/<name>.cpp` into a scratch library with a temporary `Info.id` (every id in a library must be unique), then iterate through the sandbox using `dsp.write`, `dsp.test` (with `patch` and `automation`) and `dsp.preview` (with `pointer` steps). `steppe-sandbox exec '<json>' --workdir <scratch>` runs commands directly without MCP.
2. Copy the finished script back into `plugins/<name>/script/<name>.cpp` with its permanent `Info.id` and parameter keys so existing sessions and patches keep loading.
3. For a new stock plugin, declare `stock_plugin(<Artifact> "<Knob>" [INSTRUMENT] [TRANSPARENT] [LATENCY "<Control>"])` in `plugins/stock/CMakeLists.txt` and add `plugins/stock/response/<name>.py` exporting `check(t)` (using `harness.py` helpers such as `t.dsp`, `t.analyze`, `t.near` and `t.pitch`).
4. Build with `cmake --build build/dev --target plugin-<name>` and run `ctest --test-dir build/dev -R '^plugin\.<name>\.' --output-on-failure` (or run one response file directly with `python3 plugins/stock/response/run.py <name> --sandbox build/dev/host/sandbox/steppe-sandbox --plugin build/dev/plugins/clap/<Artifact>.clap --work /tmp/<name>-response`). `Catalog.cpp` regenerates automatically whenever the script changes.
5. Update its documentation in `docs/specs/stock-effects.md` or `docs/specs/<name>.md`, `docs/specs/effects.md` and the table above, keeping parameter `.help()` text current for `fx_describe` and `plugin_describe`.

Synthesized instruments fitted to reference recordings (Alder, Rowan, Larch, Spruce and Drumlin) follow `docs/specs/fitting.md`.
