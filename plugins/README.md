# Stock plugins

The twenty-four stock plugins are DSP scripts (ADR-0047, ADR-0109) compiled natively as C++ alongside `Script Player` in one shared build defined in `plugins/stock/CMakeLists.txt`. Each product builds its own CLAP module under `build/<preset>/plugins/clap/` along with `<Artifact>-LICENSE.txt` and `<Artifact>-NOTICES.txt` (and `Contents/Resources/` copies inside macOS bundles). Setting `SUPPLE_PLUGIN_VST3=ON` with `VST3_SDK_ROOT` also builds a per-product VST3 module when `SUPPLE_PACKAGE_ONLY` is off.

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

## Shared build and standalone template builds

All 24 stock scripts and `Script Player` build in `plugins/stock/CMakeLists.txt`.
Build `plugin-<name>` for one product, including `plugin-player` for the player.
Each module links the common framework, runtime, GUI and CLAP code with its
own assets and catalog. Its processor test links the same editor layer.
macOS GUI builds give each product distinct Objective-C class names.

The runtime, compiler and semantic libraries come from the host build where
the ABI and sanitizer settings match. MSVC uses the static CRT for modules,
and ASan/UBSan instrument the host only, so those builds compile private
copies. TSan and RTSan cover the modules too. Ordinary Debug builds optimize
native scripts and hot framework sources while retaining assertions,
symbols and strict floating-point behavior.

`stock-catalog` checks each script’s name, ID and version against its
`stock_plugin` entry. It generates `Catalog.cpp` with the same fields as
`dsp.export` and a typed audio reset routine. The compiler embeds
`<supple/sampler.h>` for Coppice and Pollard. The four-character state tag
comes from the script ID, so patches transfer between native and player
builds. See [ADR-0113](../docs/decisions/0113-shared-player-and-script-reset.md).

Maintain `plugins/template/` here. Keep it self-contained for `dsp.export`
source builds, tested by `plugin.export.source`. The export kit bundles the
MIT JSON and base dependencies and `fast_float`. See
[the sandbox contract](../docs/specs/sandbox.md) §7.

## Plugin folder layout

Shared infrastructure lives in `plugins/stock/`, `plugins/common/`, `plugins/suite/` and `plugins/template/` (see `plugins/AGENTS.md`). Each stock plugin folder `plugins/<name>/` holds only its own files.

- `script/<name>.cpp` holds the plugin's DSP, parameters, factory patches and editor in the language documented in `skill/guides/dsp-language.md`. Coppice and Pollard also include the bundled `#include <supple/sampler.h>` library (`plugins/suite/runtime/include/supple/sampler.h`).
- `test/*.cpp` or `tests/*.cpp` (optional) builds direct processor regression tests as `plugin.<name>.processor`.
- `samples/*.flac` (optional) provides factory audio files that `stock_assets` automatically embeds via `Bin2c.cmake` as `factory:<name>`, so replacing a file takes a rebuild without reconfiguring CMake. Coppice and Pollard render their samples from Marram via `recipes.json` and `tools/factory-samples/render.py` (`--check` verifies byte identity), under CC0 (`LICENSE` beside them).
- `Layer.cpp` (optional) overrides the shared default layer when a plugin adds custom CLAP extensions, as `plugins/drumlin/Layer.cpp` does for `CLAP_EXT_NOTE_NAME`.

Audio measurement checks live together in `plugins/stock/response/`: `run.py` and `harness.py` (Python stdlib only) drive `<slug>-sandbox` in a private home (`dsp.test` and `analyze`), and each plugin's `plugins/stock/response/<name>.py` defines `check(t)` for `plugin.<name>.response`.

## Product checks and regressions

`plugins/stock/Tests.cmake` registers product-independent framework checks and per-product checks for all 24 stock plugins and `Script Player` (`player`):

- `plugin.framework.dsp` and `plugin.framework.probe_audio` link `stock-player` (also sanitized under ASan/UBSan) so framework DSP and host-probe tests still run when `plugin.export.source` is skipped. On Unix, `plugin.framework.ci-product-names` and `plugin.framework.ci-probe-checker` check `plugins/template/`'s own CI files; framework packaging, patch and tooling tests run in `plugin.export.source`.
- `plugin.<name>.stereo` and, for effects and `player`, `plugin.<name>.mono` exercise the built CLAP with `host_smoke.cpp`, using the knob, `TRANSPARENT` flag and optional `LATENCY` parameter declared in `stock_plugin(...)`.
- `plugin.<name>.processor` runs C++ tests under `test/` or `tests/` (for `player`, `plugins/suite/player/test/processor_test.cpp`).
- `plugin.<name>.reset`, `plugin.<name>.reset-stepped`, `plugin.<name>.blocks` and `plugin.<name>.state` verify reset determinism, block-size invariance and damaged-state handling.
- `plugin.<name>.semantic` and `plugin.<name>.response` (`plugins/stock/response/<name>.py`) check stock plugins; for `player`, `plugin.player.plugin` (`player-plugin-tests`), `plugin.player.semantic.smoke`, `plugin.player.semantic.tilt` and `plugin.player.semantic.pluck` check the player runtime and test scripts.
- `plugin.<name>.exports` and `plugin.<name>.unload` check exported symbols and clean unload on Linux. When `SUPPLE_PLUGIN_VST3=ON` (and `SUPPLE_PACKAGE_ONLY` is off), `plugin.<name>.vst3-exports` and `plugin.<name>.vst3-unload` run on Linux, and `plugin.<name>.module-ownership` runs on Windows.
- `plugin.<name>.embedding` runs the platform editor probe when `SUPPLE_BUILD_GUI` is on (see [Editor probes](#editor-probes)).
- `plugin.<name>.validator` runs `tools/validator/run.sh` in non-sanitized builds with `bash` (label `slow`, excluding `preset-discovery-(crawl|load)`).

Other registered plugin tests: `plugins/CMakeLists.txt` registers `stock-marram.tests`, `stock-nonfinite.tests`, `plugin.player.examples.reset` (reset check over `plugins/suite/examples/*.cpp` except `sampler.cpp`), and `plugin.export.source`; `plugins/suite/CMakeLists.txt` registers `suite-semantic.tests`, `script-compiler.tests`, `script-examples.tests` and `script-examples.guide-drift`; `plugins/common/CMakeLists.txt` registers `semantic-params-abi.copies`.

### Editor probes

When `SUPPLE_BUILD_GUI` is on, `plugins/stock/Tests.cmake` registers `plugin.<name>.embedding` (including `plugin.player.embedding`) through `plugins/editor_probes.py` (`RESOURCE_LOCK plugin-editor-screen`, label `tsan-skip`), with each `plugin-<name>` target depending on its probe executable.

- **macOS (`stock-probe`, `clap_probe.cpp`):** runs in the ordinary suite locally and in CI without `SUPPLE_EDITOR_PROBE_TEST=1`. Every product opens its editor with a live audio or note path and checks the realized Cocoa view size against CLAP. By default, most run `stock-probe <plugin> 400 --reopen --resize` directly in one pass; `gain`, `yarrow`, `larch`, products with a custom `Layer.cpp` (`drumlin`, `player`), and all products under `SUPPLE_TESTS_FULL=1` run the eight-scenario template script (`plugins/template/.github/scripts/clap-probe-mac.sh`).
- **Linux (`stock-probe`, `x11_probe.cpp`) and Windows (per-product `stock-<name>-probe`, `win32_probe.cpp`):** require `SUPPLE_EDITOR_PROBE_TEST=1` (exit 77 otherwise), launched directly by Python so Windows shows the first host window (CMake `execute_process` starts Windows children hidden). `gain`, custom `Layer.cpp` products (`drumlin`, `player`), and `SUPPLE_TESTS_FULL=1` runs also execute `x11_overlap_test.sh` (Linux) or `--no-host-timer` (Windows).

## Changing or adding a stock plugin

1. Copy `plugins/<name>/script/<name>.cpp` into a scratch library with a temporary `Info.id` (every id in a library must be unique), then iterate through the sandbox using `dsp.write`, `dsp.test` (with `patch` and `automation`) and `dsp.preview` (with `pointer` steps). `steppe-sandbox exec '<json>' --workdir <scratch>` runs commands directly without MCP.
2. Copy the finished script back into `plugins/<name>/script/<name>.cpp` with its permanent `Info.id` and parameter keys so existing sessions and patches keep loading.
3. For a new stock plugin, declare `stock_plugin(<Artifact> "<Knob>" [INSTRUMENT] [TRANSPARENT] [LATENCY "<Control>"])` in `plugins/stock/CMakeLists.txt` and add `plugins/stock/response/<name>.py` exporting `check(t)` (using `harness.py` helpers such as `t.dsp`, `t.analyze`, `t.near` and `t.pitch`).
4. Build with `cmake --build build/dev --target plugin-<name>` and run `ctest --test-dir build/dev -R '^plugin\.<name>\.' --output-on-failure` (or run one response file directly with `python3 plugins/stock/response/run.py <name> --sandbox build/dev/host/sandbox/steppe-sandbox --plugin build/dev/plugins/clap/<Artifact>.clap --work /tmp/<name>-response`). `Catalog.cpp` regenerates automatically whenever the script changes.
5. Update its documentation in `docs/specs/stock-effects.md` or `docs/specs/<name>.md`, `docs/specs/effects.md` and the table above, keeping parameter `.help()` text current for `fx_describe` and `plugin_describe`.

Synthesized instruments fitted to reference recordings (Alder, Rowan, Larch, Spruce and Drumlin) follow `docs/specs/fitting.md`.
