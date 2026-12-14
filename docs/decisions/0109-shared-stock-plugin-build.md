# ADR-0109: Shared static build for stock plugins

**Status:** Accepted, 2026-12-13; implemented (`plugins/stock/`). Amends
[ADR-0011](0011-stock-plugins-from-template.md) (§2),
[ADR-0032](0032-dsp-scripting.md) (stock plugin builds) and
[ADR-0047](0047-stock-plugins-as-scripts.md) (§2, §3).

**Amended 2026-12-14.** [ADR-0113](0113-shared-player-and-script-reset.md)
extends the shared build to Script Player and replaces §4's separate player
build and template synchronization policy.

Contracts: `plugins/README.md`, `plugins/AGENTS.md`, `docs/specs/effects.md`,
`docs/specs/distribution.md`.

## Context

Under ADR-0011 and ADR-0047, all 24 stock plugins were DSP scripts, each keeping
its own generated product folder (`product.cmake`, `Catalog.cpp`, `Layer.cpp`,
`Processor.h`, `Theme.h`, `targets.cmake`, `NOTICES.txt`) and running a full
isolated `ExternalProject` build against `plugins/template/`.

That layout compiled the identical framework, script runtime, NanoVG/Pugl GUI
stack, CLAP implementation and default semantic layer 24 separate times,
configured 24 independent CMake trees, ran the framework's internal test suite
24 times, and required committed `Catalog.cpp` files checked against fresh
exports. Meanwhile, `Script Player` (`plugins/suite/player`) and standalone
customer exports (`dsp.export` with `format: "source"`) still need the
unmodified template workflow tested in isolation so `plugins/template/` stays
byte-identical to its upstream release and exported C++ projects build cleanly
on their own.

## Decision

1. **One shared static build (`plugins/stock/CMakeLists.txt`).** Compile the
   template framework (`product-core`, `product-impl`, `product-gui`), the
   script suite (`plugins/suite/suite.cmake`), and the default semantic layer
   (`stock-layer` from `plugins/suite/export/product/Layer.cpp`) once, directly
   from the unchanged `plugins/template/` and `plugins/suite/` trees and
   vendored `third_party/` dependencies. Each `stock_plugin(...)` call links its
   catalog, embedded assets and layer into a self-contained CLAP module under
   `build/<preset>/plugins/clap/` (plus optional VST3 when
   `SUPPLE_PLUGIN_VST3=ON` and `SUPPLE_PACKAGE_ONLY=OFF`). No extra shared
   library has to ship alongside a plugin. On macOS with GUI enabled, each
   plugin compiles its own Objective-C-prefixed Pugl and NanoVG Metal static
   objects so Objective-C class names stay unique across loaded modules.
2. **Build-time catalog generation and automatic factory assets.**
   `stock-catalog` (`plugins/stock/catalog.cpp`) compiles
   `plugins/<name>/script/<name>.cpp` at build time, checks `Info.name`,
   `Info.id` and `Info.version` against `stock_plugin(...)`, and generates
   `Catalog.cpp` from `plugins/suite/export/product/Catalog.cpp.in` via
   `supple::scriptc::catalogFields` (the same helper `dsp.export` uses) with
   `plugins/stock/ProductInfo.h`. `stock_assets` embeds any
   `plugins/<name>/samples/*.flac` via `Bin2c.cmake` as `factory:<name>`, so
   replacing a sample needs only a rebuild, not a reconfigure. Per-plugin
   boilerplate (`product.cmake`, committed `Catalog.cpp`, default `Layer.cpp`,
   `Processor.h`, `Theme.h`, `targets.cmake`, `NOTICES.txt`) is removed; a
   plugin adds `plugins/<name>/Layer.cpp` only when it overrides the default
   layer (such as `plugins/drumlin/Layer.cpp` for `CLAP_EXT_NOTE_NAME`).
3. **Per-product checks without 24 nested suites (`plugins/stock/Tests.cmake`).**
   Each stock plugin is exercised through its public binary entry point while
   keeping existing CTest naming: `host_smoke` (`plugin.<name>.stereo`, plus
   `mono` for effects, using the knob, `TRANSPARENT` and optional `LATENCY`
   arguments on `stock_plugin`), optional C++ `processor` tests, platform editor
   embedding probes (`plugin.<name>.embedding` via `stock-probe` /
   `stock-<name>-probe`), `reset`, `reset-stepped`, `blocks`, `state`,
   `semantic`, Linux `exports`/`unload`, optional VST3 checks (`vst3-exports`,
   `vst3-unload` on Linux; `module-ownership` on Windows), `validator`, and
   `plugin.<name>.response` run through the shared Python stdlib harness in
   `plugins/stock/response/{run.py,harness.py,<name>.py}` (replacing per-plugin
   `response.cmake`).
4. **Isolated template workflow kept for Script Player and source exports.**
   `plugins/template/` remains an unmodified, byte-identical copy of a released
   template commit. `Script Player` (`plugins/suite/player`) remains an isolated
   `ExternalProject` (`supple_add_template_product` in `plugins/CMakeLists.txt`)
   and runs the template framework's own test suite once (`plugin.player.ctest`
   and `plugin.player.embedding`). Standalone `dsp.export` (`format: "source"`)
   projects keep the isolated template workflow, verified by
   `plugin.export.source` (`plugins/suite/tests/source_export.py`; four
   representative interfaces by default, all scripts when
   `SUPPLE_TESTS_FULL=1`).

## Consequences

- Full builds and CI compile the shared plugin framework, runtime and GUI stack
  once instead of 24 times; stock plugin folders hold only their own script,
  samples, custom layer or C++ tests, and `Catalog.cpp` regenerates
  automatically on script edits.
- Shipped stock CLAPs remain self-contained with the same CLAP ids, state tags,
  licenses/notices, sanitizer instrumentation, frame pointers and static Linux
  C++ runtime packaging.
- `plugins/stock/CMakeLists.txt` lists source files inside
  `plugins/template/framework/`; template upgrades that add, move or rename
  framework sources require a matching update there (caught at configure/build
  time).
- Framework unit tests run once in `Script Player` rather than 24 times, while
  standalone template and `dsp.export` independence stay covered by
  `Script Player` and `plugin.export.source`.

## Alternatives considered

- **Keep 24 `ExternalProject` builds behind `ccache`.** Still configures 24
  CMake sub-builds, duplicates 24 boilerplate folders and framework test runs,
  and pays full recompilation cost on clean builds and sanitizer presets.
- **One multi-plugin CLAP module for all 24 stock plugins.** Breaks per-plugin
  distribution (`plugins/clap/<Artifact>.clap`), per-plugin validation and
  safe-load isolation, and per-bundle macOS/Objective-C identity.
- **Shared dynamic runtime library (`.so`/`.dylib`/`.dll`).** Breaks standalone
  copying of individual stock CLAPs into external DAWs without extra rpath or
  DLL deployment rules; static linking keeps each module self-contained.
