# Working on plugins

Root `AGENTS.md` rules apply here too. This file covers `plugins/` (MIT-licensed
stock plugins, DSP scripting suite and plug-in framework).

## Layout

- `stock/` builds the stock scripts and Script Player together. Each
  `<name>/` contains `script/<name>.cpp` and can also have `test/` or `tests/`,
  or factory audio in `samples/`. Scripts share code
  through `common/script/*.h`. See [the plugin guide](README.md)
  for catalogs, shared libraries, processor tests and response measurements.
  Built CLAPs land in `build/<preset>/plugins/clap/`.
- `template/` holds [the framework](template/framework/README.md) and the root
  files of a source export; `template/tests/` tests it. `suite/` contains the compiler,
  runtime (including `<supple/sampler.h>`), semantic layer, shared CLAP
  extension headers (`suite/semantic/include/supple/clap/`), and Script Player.
- `common/` exports `supple::semantic-params-abi` from
  `suite/semantic/include/`. It also holds `plugins/common/tests/test_module.h`, test
  harnesses (`clap-reset-check`, `clap-block-check`, `clap-tail-check`,
  `clap-state-check`, `clap-unload-probe`, `semantic-conformance`), and manual profiling tools
  (`clap-bench`, `clap-worstblock`).

## Rules

- **The framework** (`template/framework/`) goes into every source export: no
  Steppe-only dependency, no name of ours. Run `plugin.framework.*` after changing
  it, and `plugin.export.source` and [the Exports workflow](../docs/guides/building.md#exported-plug-ins)
  before merging.
- **Permanent identifiers and factory assets.** Never change or reuse a shipped
  CLAP id (`com.suppleaudio.<name>`), state tag or parameter key—only add new
  keys. Factory sample names (`factory:<name>` from `samples/*.flac`) and their
  audio are permanent too: ship changed sounds under a new filename and keep
  the old file.
- **Single parameter source.** Names, ranges, defaults, physical units
  ([ADR-0010](../docs/decisions/0010-semantic-parameters.md)), value text, `.help()` and `.activeWhen` come only from the
  script's parameters—agents inspect them live via `fx.describe` /
  `plugin.describe`.
- **Determinism and reset.** Use seeded randomness only, keep output identical
  across host block sizes, and leave no stale state after `reset()` (checked by
  `clap-reset-check` and `clap-block-check`).
- **A true tail.** `setTail()` follows the settings, and `setSettling()` says when
  a rest changes nothing any more, whatever is turned after it: a line, a loop
  or a ring is empty by then. A free LFO moves on by `io.slept`
  (`clap-tail-check`, with `--patient` after changing a plug-in's sound).
- **No `trace()` left in.** Committed stock scripts must not call `trace()` or
  define a member named `trace`.

## Specs and checks

Contracts: `docs/specs/stock-plugins.md`, a spec for each instrument in
`docs/specs/`, `docs/specs/fitting.md` (instruments fitted to recordings) and
`docs/specs/semantic-params-extension.md`.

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
