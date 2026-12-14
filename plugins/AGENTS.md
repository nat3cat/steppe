# Working on plugins

Root `AGENTS.md` rules apply here too. This file covers `plugins/` (MIT-licensed
stock plugins, DSP scripting suite and shared template).

## Layout

- `stock/` and `<name>/`: each stock plugin is a DSP script (ADR-0047, ADR-0109)
  at `plugins/<name>/script/<name>.cpp`, with optional `samples/*.flac`
  (auto-embedded as `factory:<name>`), `test/*.cpp` or `tests/*.cpp`, or a
  custom `Layer.cpp` (e.g. `drumlin/Layer.cpp`). `plugins/stock/CMakeLists.txt`
  declares every stock plugin (`stock_plugin`), compiles the shared
  runtime/GUI/CLAP stack from `template/` and `suite/` once, and generates each
  plugin's `Catalog.cpp` at build time via `stock-catalog`. `plugins/stock/Tests.cmake`
  registers each plugin's CTest suite, including `plugin.<name>.response`
  through the Python stdlib harness `plugins/stock/response/{run.py,harness.py,<name>.py}`.
  Built CLAPs land in `build/<preset>/plugins/clap/`.
- `template/` and `suite/` hold the shared plugin framework and the DSP
  scripting stack. `template/` is maintained directly in Steppe (upstream
  synchronization deferred), while `suite/` holds the script compiler, runtime
  (including the bundled `<supple/sampler.h>` library), semantic layer and
  `Script Player`. `plugins/CMakeLists.txt` preserves the standalone template
  `ExternalProject` workflow (`supple_add_template_product`) for
  `suite/player` and `dsp.export` source exports (tested by
  `plugin.export.source`).
- `common/`: shared CLAP extension headers (`common/include/supple/clap/`),
  test harnesses (`clap-reset-check`, `clap-block-check`, `clap-state-check`,
  `clap-unload-probe`, `semantic-conformance`), and manual profiling tools
  (`clap-bench`, `clap-worstblock`).

## Rules

- **Maintaining `template/` safely.** `template/` may be edited directly in
  Steppe, with upstream synchronization deferred. Keep changes MIT-licensed,
  self-contained and cross-platform with no Steppe-only dependencies, preserve
  the framework's real-time and ABI contracts (`template/framework/AGENTS.md`),
  and verify standalone builds with `plugin.player.ctest` and
  `plugin.export.source`.
- **Permanent identifiers and factory assets.** Never change or reuse a shipped
  CLAP id (`com.suppleaudio.<name>`), state tag or parameter key—only add new
  keys. Factory sample names (`factory:<name>` from `samples/*.flac`) and their
  audio are permanent too: ship changed sounds under a new filename and keep
  the old file.
- **Single parameter source.** Names, ranges, defaults, physical units
  (ADR-0010), value text, `.help()` and `.activeWhen` come only from the
  script's parameters—agents inspect them live via `fx.describe` /
  `plugin.describe`.
- **Determinism and reset.** Use seeded randomness only, keep output identical
  across host block sizes, and leave no stale state after `reset()` (checked by
  `clap-reset-check` and `clap-block-check`).
- **Extension headers in pairs.** Keep `common/include/supple/clap/` and
  `suite/semantic/include/supple/clap/` byte-identical
  (`semantic-params-abi.copies`).
- **No `trace()` left in.** Committed stock scripts must not call `trace()` or
  define a member named `trace`.

## Specs and checks

Contracts: `docs/specs/stock-effects.md`, `docs/specs/marram.md`, per-instrument
specs in `docs/specs/`, `docs/specs/fitting.md` (reference-fitted instruments),
and `docs/specs/semantic-params-extension.md`.

```sh
cmake --build build/dev --target plugin-<name>
ctest --test-dir build/dev -R '^plugin\.<name>\.'
```

On-screen embedding probes (`plugin.<name>.embedding`) run on Linux and Windows
only when `SUPPLE_EDITOR_PROBE_TEST=1` (set in CI; macOS stock probes run in
the ordinary suite — see `plugins/README.md#editor-probes`). Extra checks:
`tools/validator/run.sh build/dev/plugins/clap/<Name>.clap` and
`python3 tools/reaper-check/check.py --build-dir build/dev --plugin <CLAP id>`
(`--editor` opens the editor).
