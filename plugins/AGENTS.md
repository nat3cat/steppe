# Working on plugins

Root `AGENTS.md` rules apply here too. This file covers `plugins/` (MIT-licensed
stock plugins, DSP scripting suite and shared template).

## Layout

- `stock/` builds the stock scripts and Script Player together. Each
  `<name>/` contains `script/<name>.cpp` and can also have `test/` or `tests/`,
  factory audio in `samples/`, or a custom `Layer.cpp`. Scripts share code
  through `common/script/*.h`. See [the plugin guide](README.md)
  for catalogs, shared libraries, processor tests and response measurements.
  Built CLAPs land in `build/<preset>/plugins/clap/`.
- `template/` holds the standalone framework. `suite/` contains the compiler,
  runtime (including `<supple/sampler.h>`), semantic layer, shared CLAP
  extension headers (`suite/semantic/include/supple/clap/`), and Script Player.
  Keep `suite/player/targets.cmake` usable in standalone template builds.
- `common/` exports `supple::semantic-params-abi` from
  `suite/semantic/include/`. It also holds `plugins/common/tests/test_module.h`, test
  harnesses (`clap-reset-check`, `clap-block-check`, `clap-state-check`,
  `clap-unload-probe`, `semantic-conformance`), and manual profiling tools
  (`clap-bench`, `clap-worstblock`).

## Rules

- **Maintaining `template/` safely.** `template/` may be edited directly in
  Steppe, with upstream synchronization deferred. Keep changes MIT-licensed,
  self-contained and cross-platform with no Steppe-only dependencies, preserve
  the framework's real-time and ABI contracts (`template/framework/AGENTS.md`),
  and verify direct framework checks (`plugin.framework.*`, including
  `plugin.framework.dsp` and `plugin.framework.probe_audio` in sanitizer
  builds) plus standalone source exports (`plugin.export.source`).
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

On-screen embedding probes (`plugin.<name>.embedding`, including
`plugin.player.embedding`) run on Linux and Windows only when
`SUPPLE_EDITOR_PROBE_TEST=1` (set in CI; macOS probes run in the ordinary
suite — see `plugins/README.md#editor-probes`). Extra checks:
`tools/validator/run.sh build/dev/plugins/clap/<Name>.clap` and
`python3 tools/reaper-check/check.py --build-dir build/dev --plugin <CLAP id>`
(`--editor` opens the editor).
