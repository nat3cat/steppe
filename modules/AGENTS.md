# Working on modules

Root `AGENTS.md` rules apply here too. This file covers `modules/`: the
MIT-licensed modular rack runtime and stock modules ([ADR-0062](../docs/decisions/0062-modular-racks.md),
`docs/specs/rack.md`).

## Layout

- `stock/<name>.cpp`: one stock module per file (`struct <Name> : Module`),
  wrapped into C++ at build time by `cmake/stock_module.cmake` with embedded
  source text (`module.get` / `module.fork`).
- `patches/<name>.json`: factory rack patches compiled into `rack-stock`.
- `rack/`: MIT rack runtime (types, instances, schedules, automatic layout).
- `tests/`: `test_stock.cpp` (generic invariants), `test_jit.cpp` (JIT/native
  parity), `tests/stock/test_<name>.cpp` (per-module tests), `module_harness.h`.

## Rules

- **Script subset and wrapper syntax.** Every stock module must compile
  identically in the JIT and as C++ (`test_jit.cpp`). Follow
  `skill/guides/dsp-language.md` and `skill/guides/modules.md` (max 256 params
  including arrays, 32 ports per direction). Put `struct <Name> : Module` on its
  own line and declare one scalar or `Params<N>`/`Inputs<N>`/`Outputs<N>`
  member per line so `cmake/stock_module.cmake` extracts keys accurately.
- **Permanent identity and keys.** File `stock/<name>.cpp`, id
  `com.suppleaudio.rack.<name>`, vendor `Supple Audio`, version `1.0.0`. Never
  rename shipped ids, parameter keys or port keys—only add new ones. Keys
  default to `snake_case` member names (`_1`..`_N` for arrays) unless
  overridden with `.withKey()`.
- **DSP, polyphony and UI.** Follow the [signal ranges](../docs/specs/rack.md#signals) (use `Trigger`
  for gate hysteresis, `Pulse` for 1 ms triggers and one `StepClock` for the song's
  steps, asked before the voices' loop), physical units, musical
  defaults, `.help()` on every param/port, `.smoothed()` on audio gains, and
  `.in()` groups for larger panels. Loop `channels()` with `Array<State, 16>`,
  read modulatable knobs via `p.at(i, c)`, do not check inputs for NaN (the
  rack cleans every output), seed `Random`/`Noise` from `seed()`
  in `prepare()` (never read a clock), and size `Buffer`/`DelayLine` in
  `prepare()` (no allocation in `process()`). Omit `panel()` for automatic
  layout; add `panel()`/`draw()` (`Theme` colours, `Shared` members) only for
  custom displays. Keep names, panel art and data tables original (no
  third-party trademarks; root Rule 1 applies).

## Checks

```sh
cmake --build build/dev --target rack-stock.tests && build/dev/modules/rack-stock.tests
```

Also run `rack.tests` for runtime changes. Every stock module must pass
`test_stock.cpp` and `test_jit.cpp` and have a `tests/stock/test_<name>.cpp`
verifying its behaviour.
