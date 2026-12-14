# Working on Steppe

Engineering rules for everyone working on Steppe—people and coding agents alike.
Treat existing behaviour, tests and docs as deliberate unless evidence shows
otherwise. See `README.md` for overview and `CONTRIBUTING.md` for PRs, GitHub
Actions CI and packaging.

## Orientation

Read what applies before changing code:

- `ARCHITECTURE.md`: system map, threads and real-time model.
- `docs/specs/` and cited ADRs in `docs/decisions/`: specs are contracts, ADRs
  explain why (for long specs like `docs/specs/engine.md`, read only the
  sections you touch via the opening index).
- `STATUS.md` (current state and known limits) and `docs/guides/`
  (`building.md`, `installing.md`, `manual.md`).

If code, a spec and an ADR disagree, determine which is right from tests and git
history, update the rest in the same change, and report what you found.

## Rules

1. **Licensing.** First-party DAW code is GPL-3.0-or-later; `plugins/`,
   `modules/` and plugin-linked libraries stay MIT (ADR-0033, ADR-0062). All
   first-party code and assets must be original: never copy from GPL/AGPL or
   proprietary software, and do not read GPL source while implementing. Vendor
   third-party dependencies under `third_party/` with their license file,
   `third_party/manifest.json` entry and `THIRD_PARTY.md` listing (permissive
   only: MIT, BSD-2/3, ISC, Zlib, Apache-2.0, BSL-1.0, CC0/PD, Unlicense; fonts
   OFL-1.1). Sanctioned DAW-only exceptions (never plugins or MIT libs): ASIO
   SDK (Windows DAW; source may be read for that integration), LAME (ADR-0055)
   and libltc (ADR-0070). Checked by `tools/license-check/check.py`; LGPL/MPL
   additions require maintainer approval.
2. **Real-time safety.** Audio-path code never allocates, frees, locks, blocks,
   logs synchronously, throws, or touches files or the network. Pass state via
   lock-free queues and atomic pointer swaps. Mark audio-path entry points
   `SUPPLE_RT` and verify with `rtsan`. Only ADR-sanctioned syscalls inside
   `rt::ScopedSanctionedSyscall` are allowed (nonblocking wakes, bounded
   bridged-plugin waits, and live-helper waits during bridged calls; see
   `ARCHITECTURE.md` and ADRs 0013, 0024, 0028, 0081, 0085, 0102).
3. **Product identity and version.** `cmake/Product.cmake` defines product name,
   slug, vendor, vendor ID and version, exposed to C++ via `<supple/product.h>`
   (`supple::product::kName`, `kSlug`, `kVendor`, `kVendorId`, `kVersion`).
   Never hard-code `"Steppe"`, `"steppe"` or the version in code, binary names,
   paths, sockets or UI strings (C++ namespace is `supple::`; docs may say
   "Steppe"). Run `tools/gen/update-generated.sh` after editing
   `cmake/Product.cmake`.
4. **Leave the user's system alone.** Never alter system-wide settings (audio
   server config, drivers, services, file associations); device rate/buffer
   applies only to the selected device (ADR-0050). Write outside Steppe's own
   folders only when the user asks.
5. **Stock plugins and the shared template.** All 24 stock plugins (DSP scripts)
   and `Script Player` share one build in `plugins/stock/CMakeLists.txt`,
   compiling runtime/UI/CLAP objects once from `plugins/template/` and
   `plugins/suite/` with generated catalogs (ADR-0109, ADR-0113).
   `plugins/template/` is maintained directly in Steppe (upstream
   synchronization can follow later) and is also built standalone by
   `dsp.export` source exports (`plugin.export.source`). Keep edits to
   `plugins/template/` MIT-licensed, self-contained and cross-platform with no
   Steppe-specific dependencies, and verify `plugin.framework.*` and
   `plugin.export.source`. See `plugins/AGENTS.md` and `modules/AGENTS.md`.
6. **Cross-platform support.** Every change must hold on Linux, macOS and
   Windows. Update all OS counterparts together (`_WIN32`, `__APPLE__`,
   `__linux__`, Objective-C++, per-platform files) and check for the same bug
   across OSes. Local Linux runs do not prove macOS or Windows; run native CI
   before merge and document any open gap in `STATUS.md` and your report.

## Component practices

- **Contracts & formats:** Update specs in the same change for public headers,
  command schemas, protocols or file formats; write a new ADR for direction
  changes (keep old ADR bodies intact with a pointer note). Formats are
  canonical JSON with a `schema` field—update model/command schemas and docs
  together, add a round-trip test, and migrate old schemas in
  `host/engine/model/src/migration.cpp`.
- **Commands:** Defined once in C++ (`host/engine/src/*commands.cpp`,
  `host/sandbox/src/`). Summaries ≤ 80 chars, examples tested, errors carry
  `code`, `message`, `path` and `hint`. Run `tools/gen/update-generated.sh`
  after changes and commit `skill/generated/`.
- **Engine:** Offline renders are deterministic, and RT output must stay
  bit-identical to offline across executors and the bridge
  (`host/engine/tests/test_realtime.cpp`). Run new audio-path tests under
  `rtsan`. Keep Console 9 encode/decode pairs unbroken (ADR-0019).
- **GUI:** Check visual changes offscreen:
  `build/dev/daw/gui/steppe --offscreen --no-socket --audio dummy --generate 6 --size 1400x900 --frames 5 --snapshot out.png`
  (add `--action ui.mixer`, etc.). Run `gui-ui.tests`, `gui-views.tests` and
  `gui-app.tests` directly from `build/dev/daw/gui/` rather than via `ctest`
  (which forces software GL and shifts goldens). Regenerate goldens with a full
  direct `SUPPLE_UPDATE_GOLDEN=1` run (no `-tc` filter) and inspect changed
  PNGs. Update `docs/specs/gui.md`.
- **Docs:** Keep affected specs, `docs/guides/` and `STATUS.md` (short,
  present-tense) current.

## Build and test

```sh
cmake --workflow --preset dev    # configure, build and test (Clang, Debug)
tools/ci/format.sh               # clang-format (--check to verify only)
tools/ci/run-all.sh              # license, format and all local presets
tools/ci/clean-clone.sh          # fresh offline clone of HEAD (dev)
```

- **Presets** (`CMakePresets.json`, setup in `docs/guides/building.md`): `dev`,
  `release`, `gcc`, `asan` (ASan+UBSan), `tsan`, `rtsan` (Linux), `macos`,
  `windows`. Build the full `gcc` preset to catch `-Wshadow` in app sources.
  Keep `TMPDIR` short (e.g. `TMPDIR=/tmp`) so Unix sockets stay under 108 bytes.
  Check both output and exit status of `run-all.sh` (runs `SUPPLE_TESTS_FULL=1`
  on `release`). Run `clean-clone.sh` after adding files/dependencies or before
  a release.
- **Native CI** (`.github/workflows/build.yml`; options in `CONTRIBUTING.md`):
  `gh workflow run build.yml --ref <branch> -f platforms=<linux|macos|windows|all>`
  then `gh run watch <id> --exit-status` (`gh run view <id> --log-failed` on
  failure).
- **Conventions & tests:** C++20, CMake + Ninja, warning-clean
  (`-Wall -Wextra -Wpedantic` on Clang and GCC), `.clang-format`, doctest
  (`<lib>.tests` per library), `supple::Result<T>` across library APIs, public
  headers in `libs/<name>/include/supple/<name>/`. Extend existing fixtures
  (`host/engine/tests/engine_fixture.h`, `daw/gui/tests/gui_fixture.h`) and
  never decide pass/fail by wall-clock time. Ordinary tests use dummy audio and
  offscreen rendering; `=1` env vars gate hardware/on-screen checks
  (`SUPPLE_AUDIO_DEVICE_TEST`, `SUPPLE_MIDI_DEVICE_TEST`,
  `SUPPLE_GUI_DISPLAY_TEST`, `SUPPLE_EDITOR_PROBE_TEST`), and
  `SUPPLE_REQUIRE_OFFSCREEN` turns offscreen skips into failures (set in CI).
  Extra checks: `tools/validator/{build,run}.sh` and
  `python3 tools/reaper-check/check.py --build-dir build/dev`.

## Reviewing and finishing

Review in priority order: correctness (file:line, failure scenario, repro), RT
safety and RT/offline equivalence, determinism, targeted tests, structured
errors, synced specs/docs/`skill/generated/`/`STATUS.md`, licensing/identity,
and Linux/macOS/Windows impact. Separate findings from suggestions.

Commit one topic per commit with explicit paths (`Area: what changed`; separate
formatting-only commits). Done means code, tests and docs are updated, local
presets and native CI pass, licensing is clean, and nothing is claimed without
running it. Report files changed, exact commands and results, and any open gaps
or pending CI.
