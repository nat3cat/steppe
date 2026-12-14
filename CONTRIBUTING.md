# Contributing

Thanks for looking at Steppe. The engineering rules in [AGENTS.md](AGENTS.md)
apply to every contribution, whether written by hand or with a coding agent.
This document covers issue reports, pull requests, GitHub Actions CI and
distribution packaging.

## Reporting a problem

Open an issue with:
- what you did, what you expected, and what happened;
- the Steppe version or commit, OS, and audio setup (JACK/PipeWire, CoreAudio,
  WASAPI or ASIO; sample rate and buffer size);
- the smallest project file that reproduces it (projects are JSON with media in
  the adjacent `media/` folder);
- for crashes, terminal output and a crash report or backtrace (`Help > Crash
  reports…`).

For plugin issues, include the plugin name, format (CLAP/VST3), version and
isolation mode. Report security issues privately per [SECURITY.md](SECURITY.md).

## Proposing a change

For anything larger than a fix, open an issue first. Changes to a file format,
command schema, control/bridge protocol or public library header require a spec
update in the same commit; changes of direction require an ADR
([docs/decisions/README.md](docs/decisions/README.md)).

A pull request should:
- do one thing, with explicit-path commits titled `Area: what changed`;
- include tests that fail without the fix or cover the new behaviour (in
  doctest suites, unwrap `Result<T>` with `supple::requireValue` /
  `supple::requireError` from `<supple/test/result.h>` for fatal diagnostics
  at the call site);
- update specs, `skill/generated/` (`tools/gen/update-generated.sh`) and
  `STATUS.md` where affected;
- pass `tools/ci/run-all.sh` locally (note which presets you ran if not all);
- state exact commands run and anything verified visually in the GUI.

Agent-assisted code is welcome on the same terms: you own every line and must
have run everything you claim works.

## Licensing of contributions

Contributions use the license of the component they modify: GPL-3.0-or-later
for DAW code, MIT for `plugins/`, `modules/` and plugin-linked libraries
(ADR-0033, ADR-0062). All contributions must be original—no code copied from
GPL/AGPL projects or assets from proprietary software (see
[AGENTS.md](AGENTS.md)).

## Continuous integration

`.github/workflows/build.yml` runs on demand only (never on plain branch
pushes):

```sh
gh workflow run build.yml --ref <branch> -f platforms=all   # linux | macos | windows | all
gh run watch <run-id> --exit-status
gh run view <run-id> --log-failed
```

**Iteration inputs** (mark the run `ITERATION, not a merge gate`; merge gates
must omit them):
- `-f targets='engine.tests'` — build only listed targets (`engine.tests`,
  `sandbox.tests`, `sandbox-optimize.tests` and `clap-host.tests` pull in the
  stock/player plugin targets they need when plugins are enabled).
- `-f tests='^engine\.tests\.test_app$'` — CTest regex filter.
- `-f repeat=<n>` — rerun selected tests up to `n` times until failure.
- `-f scribble=true` — heap scribbling (`MallocPreScribble`/`MallocScribble` on
  macOS, `MALLOC_PERTURB_` on Linux).
- `-f verbose=true` — print passing test output (`ctest -V`); use only with a
  narrow `-f tests=...` filter (does not mark the run an iteration).

**CI tags** also trigger runs: push an annotated tag `ci/<branch>-<n>` with
body `platforms=linux|macos|windows|all` (unannotated runs `all`), and delete
the tag locally and remotely once finished. Superseded runs cancel per branch
and platform.

**Compiler caches (ccache):** GitHub lets a branch read only its own caches and
`main`'s (10 GB repo limit; a full 3-platform set is up to ~6 GB: ccache limits of 2.5 GB
on Linux and macOS and 1 GB on Windows, plus dependencies). Runs on `main`
always save caches; CI tags never do; branch runs save only with
`-f save_caches=true` (set on a candidate's first run). After merging to
`main`, seed `main`'s cache with a full build (leave `targets` empty!) and drop
the merged branch's caches:

```sh
gh workflow run build.yml --ref main -f platforms=all -f tests='^core-json'
gh cache delete --all --ref refs/heads/<merged-branch> --succeed-on-no-caches
```

Once seeded, remove superseded older `main` caches (`gh cache list --ref refs/heads/main`).

Linux and macOS CI combine Clang's private precompiled headers with ccache
on the largest targets to reduce compile time on cache misses. To reproduce
locally, pass `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DSUPPLE_CCACHE_PCH=ON`
at configure time. Only these targets use ccache's
`sloppiness=pch_defines,time_macros` and reject date and time macros.

### Runner toolchains

- **Linux (`ubuntu-24.04`, Clang 22):** `dev` preset with `-gline-tables-only`,
  Xvfb + software OpenGL, cached SDL3 and pinned `clap-validator`. 120 min cap.
- **macOS (`macos-15`, arm64, AppleClang + system libc++):** `macos` preset
  (deployment target 14.4, `-gline-tables-only`, 2 parallel jobs for runner RAM
  budget; use `-DCMAKE_CXX_FLAGS_DEBUG=-g` locally for full debug info).
  Homebrew Ninja/SDL3, SDK zlib, vendored `fast_float` and `nanovg_metal` /
  `AudioUnitSDK`. 150 min cap. If switching from Homebrew LLVM, run
  `cmake --fresh --preset macos`.
- **Windows (`windows-2022`, x64, clang-cl + Ninja + vcpkg):** `windows` preset
  with `/Z7` embedded debug info for ccache; because ccache rejects our
  `clang-cl` `/clang:` options, `supple_precompile` (`cmake/Defaults.cmake`)
  clears `CXX_COMPILER_LAUNCHER` on heavy targets (`model`, `engine`,
  `engine.tests`, `rack-stock.tests`, `gui-app`, `gui-app.tests`) so they use
  private precompiled headers instead. CI-only Mesa/llvmpipe DLLs sit beside GUI
  tests. Minimum OS is Windows 10 1903 (UTF-8 process code page, ADR-0044).
  150 min cap.

All three runners set `SUPPLE_EDITOR_PROBE_TEST=1` (editor probes via
[plugins/README.md](plugins/README.md#editor-probes), Linux under Xvfb) and
leave hardware audio/MIDI opt-ins and `SUPPLE_EVAL_INTEGRATION` off (real
evaluation-harness checks require `SUPPLE_EVAL_INTEGRATION=1` and never run in
CI). Native GUI test runners need
a desktop session and OpenGL 3.3 (4.1 on macOS); Linux reference PNGs are never
updated on native systems. Renders must be deterministic per platform;
cross-platform bit identity is not required (ADR-0034).

### Platform-specific test gates

`engine.tests` builds one portable source list everywhere
(`host/engine/CMakeLists.txt`, `_engine_test_sources`), adding Linux-only files
on Linux; `engine.portable-sources` enforces platform guards, and
`-DSUPPLE_TEST_PORTABLE_ONLY=ON` checks the portable subset locally on Linux.
Research spikes and fuzzers reject non-Linux configuration explicitly.

| Gate | Off on | Reason |
| --- | --- | --- |
| JACK / fake-JACK tests & hardware benchmark (`SUPPLE_TEST_JACK`) | macOS, Windows | Linux graph tooling; native audio uses PortAudio (ADR-0038) |
| `test_runtime_protection` (THP, `mlock`, `/dev/cpu_dma_latency`) & `RLIMIT_RTPRIO`/`RTTIME` | macOS, Windows | Linux-only kernel controls; other platforms verify refusal hints |
| `/proc/self/fd` fault & open-handle probes (`test_realtime`, `test_app`) | macOS, Windows | Linux `/proc`; portable I/O seam & Windows delete-sharing cover the same rules |
| Restricted CPU affinity mask (`test_realtime`, `test_workers`) | macOS | macOS has no thread/process CPU affinity API |
| CLAP `posix-fd` service (`test_app`) | Windows | Not offered on Windows |
| Plugin `embedding` probes (`tsan-skip`) | Linux `tsan` | Software GL under TSan takes ~12 min; covered in all other presets |

## Building distribution packages

See [ADR-0048](docs/decisions/0048-packaging-and-distribution.md),
[ADR-0049](docs/decisions/0049-isolated-linux-package-runtimes.md) and
[docs/specs/distribution.md](docs/specs/distribution.md).

**Linux** (use the Ubuntu 22.04 container in `package.yml` for releases so
glibc stays low; the audit rejects shared `libstdc++`/`libgcc_s` and requires
Python 3, `xz`, `ldd` and `nm`):

```sh
cmake --preset linux-package
cmake --build --preset linux-package --target package-runtime --parallel 6
python3 tools/package/linux.py --build-dir build/linux-package
```

**macOS (Apple Silicon)** (requires `hdiutil`, `ditto`, `install_name_tool`,
`codesign`; ad-hoc signed):

```sh
cmake --preset macos -DCMAKE_BUILD_TYPE=Release -DSUPPLE_BUILD_TESTS=OFF -DSUPPLE_PACKAGE_ONLY=ON
cmake --build --preset macos --target package-runtime
python3 tools/package/macos.py --build-dir build/macos
```

**Windows (x64)** (requires NSIS with Zlib compressor):

```sh
cmake --preset windows -DCMAKE_BUILD_TYPE=Release -DSUPPLE_BUILD_TESTS=OFF -DSUPPLE_PACKAGE_ONLY=ON
cmake --build --preset windows --target package-runtime
python tools/package/windows.py --build-dir build/windows
```

Artifacts go to `dist/` (`--output-dir` overrides). `SUPPLE_PACKAGE_ONLY=ON`
disables optional VST3 outputs so `package-runtime` builds only shipped
CLAP/notice targets (requires `SUPPLE_BUILD_TESTS=OFF`).

**Release CI (`package.yml`):** Run
`gh workflow run package.yml --ref <branch> -f platforms=all` to build and
smoke-test all installers/portables (with dummy audio and isolated prefs). Add
`-f draft_release=true` (requires `platforms=all`) to attach artifacts to a
**draft** `v<version>` release; it never publishes, and refuses to overwrite a
draft targeting a different commit (delete the draft or bump `PRODUCT_VERSION`
in `cmake/Product.cmake` first).
