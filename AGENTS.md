# Working on Steppe

Engineering rules for anyone changing or reviewing Steppe—coding agents and
people alike. Steppe is an LLM-native DAW for Linux, macOS and Windows plus a
suite of stock plugins (`README.md`). Most work is maintenance, polish, new
features on existing foundations, and review. Treat existing behaviour, tests
and documents as deliberate unless you find evidence otherwise. For issue/PR
process, GitHub Actions CI details and release packaging, see
`CONTRIBUTING.md`.

## Orientation

Read before designing anything:

1. `ARCHITECTURE.md`: system map, threads and real-time model.
2. The spec for the component you touch (`docs/specs/`) and the ADRs it cites
   (`docs/decisions/`). Specs are contracts; ADRs explain why. Long specs
   are read by section: `docs/specs/engine.md` (about 6,000 lines) opens with
   a section index, so read the sections your change touches, not the whole
   file.
3. `STATUS.md`: current state, known limits and open items.

User guides live in `docs/guides/` (`installing.md`, `building.md`,
`manual.md`). When code, a spec and an ADR disagree, do not silently pick one:
determine which is right (tests and git history usually tell), fix the others
in the same change, and report what you found.

## Rules

1. **Licensing.** First-party DAW code is GPL-3.0-or-later; `plugins/`,
   `modules/` and plugin-linked libraries remain MIT (ADR-0033, ADR-0062). All
   first-party code and assets must be original: never copy code from GPL/AGPL
   projects (e.g. Ardour) or code/themes/assets from proprietary software, and
   do not read GPL source while implementing (notes about GPL software are
   prose in `docs/research/`, implemented by someone else). Dependencies must
   be MIT, BSD-2/3, ISC, Zlib, Apache-2.0, BSL-1.0, CC0/public domain or
   Unlicense (fonts: OFL-1.1), vendored under `third_party/` with their license
   file, declared in `third_party/manifest.json` and listed in
   `THIRD_PARTY.md`. Sanctioned DAW-only exceptions (never plugins or MIT
   libraries): ASIO SDK (GPL-3.0-only, Windows DAW; source may be read for that
   integration), LAME (LGPL-2.0-or-later, ADR-0055) and libltc
   (LGPL-3.0-or-later, ADR-0070). `tools/license-check` enforces this; LGPL/MPL
   additions require explicit maintainer approval.
2. **Real-time safety is absolute.** Audio-path code never allocates, frees,
   locks, blocks, logs synchronously, throws, or touches files or the network.
   State reaches it through lock-free queues and atomic pointer swaps. Mark
   audio-path entry points `SUPPLE_RT` and verify under RealtimeSanitizer
   (`rtsan`). The only exceptions are ADR-sanctioned syscalls inside
   `rt::ScopedSanctionedSyscall`: nonblocking wakes (ADR-0024, ADR-0028),
   waiting for a bridged plugin's answer—with a failure deadline on background
   threads (ADR-0013), or in the device callback until the cycle's bridge
   deadline (its start plus `max(period, 2 ms)` plus OS timer lateness,
   ADR-0081, ADR-0102)—and a live helper's wait within a job while a bridged
   call blocks (ADR-0085).
3. **Product identity and version live in one place.** `cmake/Product.cmake`
   defines the product name, slug, vendor, vendor ID and version
   (`PRODUCT_VERSION`). CMake, packaging scripts and CI read them from there,
   and C++ reads them from the generated `<supple/product.h>`
   (`supple::product::kName`, `kSlug`, `kVendor`, `kVendorId`, `kVersion`).
   Never hard-code `"Steppe"`, `"steppe"`, or the version string in code,
   binary names, paths, socket names or UI strings. C++ lives in namespace
   `supple::`. Docs may say "Steppe". After changing `cmake/Product.cmake`,
   run `tools/gen/update-generated.sh` (which rebuilds and regenerates
   `skill/generated/`, `libs/command-bus/tests/golden/`, and
   `docs/demos/mcp-synth-session.md`).
4. **Leave the user's system alone.** The app and installers change no
   system-wide configuration (no audio server settings, drivers, services or
   file associations). User-selected device rate/buffer applies to the device
   (ADR-0050). Writing outside Steppe's folders (agent registration, skill
   link) happens only when the user asks.
5. **Stock plugins share one copy of the template.** Every stock plugin is a
   DSP script (ADR-0047) whose product folder builds from `plugins/template/`
   with `plugins/suite/`; no plugin carries its own copy of the shared stack
   (GUI stack, wrapper patches, `host_contract.h`, `Telemetry.h`, probes).
   `plugins/template/` is a byte-identical copy of a released template
   commit: change the template's own repository first, then copy it in;
   never edit it in place. See `plugins/AGENTS.md`.
6. **Every change works on Linux, macOS and Windows.** When touching
   platform-specific paths (`_WIN32`, `__APPLE__`, `__linux__`, Objective-C++,
   per-platform sources), update all counterparts in the same change and check
   for the same class of bug across OSes (paths, env vars, sockets, file
   sharing, threads, audio/MIDI, windowing). Local Linux runs do not prove
   macOS or Windows; native CI must pass before merge. Document any unclosed
   gap in `STATUS.md` and your hand-back report.

## Making a change

- **Contracts first.** Changes to frozen interfaces (public library headers,
  command schemas, control/bridge protocols, file formats) update their spec in
  the same commit. Changes of direction get a new ADR amending/superseding the
  old one (keep old ADR bodies intact apart from a dated pointer note).
- **Commands** live once in C++ (`host/engine/src/*commands.cpp`,
  `host/sandbox/src/`). Summaries ≤ 80 chars; examples run as tests; errors
  carry `code`, `message`, `path` and an actionable `hint`. After any command
  change, run `tools/gen/update-generated.sh` and commit `skill/generated/`.
- **Formats** are canonical JSON with a `schema` field (identical content
  serializes to identical bytes). Update model schema, command schema and docs
  together, and add a save/reopen round-trip test. Older schemas migrate in
  `host/engine/model/src/migration.cpp`.
- **Engine.** Offline renders are deterministic, and real-time output must stay
  bit-identical to offline in both executors (in-callback and anticipative) and
  through the bridge (`host/engine/tests/test_realtime.cpp`). Run new
  audio-path tests under `rtsan`. Nothing may sit between a Console 9 encode
  and decode (ADR-0019).
- **GUI.** Verify visual changes in a real offscreen render:
  `build/dev/daw/gui/steppe --offscreen --no-socket --audio dummy --generate 6 --size 1400x900 --frames 5 --snapshot out.png`
  (add `--action ui.mixer`, etc. to open panels). Run `gui-ui.tests`,
  `gui-views.tests` and `gui-app.tests` directly from `build/dev/daw/gui/`, not
  through `ctest` (ctest uses software GL and shifts goldens). Regenerate
  goldens with a full direct run (`SUPPLE_UPDATE_GOLDEN=1`, no `-tc` filter)
  and inspect every changed PNG before committing. Update `docs/specs/gui.md`.
- **Docs.** Update affected specs, user guides (`docs/guides/`), and
  `STATUS.md` (keep `STATUS.md` short and present-tense; history is in git).

## Build and test

```sh
cmake --workflow --preset dev    # configure, build and test (Clang, Debug)
tools/ci/format.sh               # clang-format 23.1; --check to verify only
tools/ci/run-all.sh              # full local CI: license, format and all presets
tools/ci/clean-clone.sh          # fresh offline clone of HEAD: build and test (dev)
```

Presets: `dev`, `release`, `gcc`, `asan` (with UBSan), `tsan`, `rtsan` (Linux),
`macos`, `windows` (requirements in `docs/guides/building.md`). Build the whole
`gcc` preset (not just test targets) to catch `-Wshadow` in app sources. Keep
`TMPDIR` short (e.g. `TMPDIR=/tmp`) so Unix sockets stay under 108 bytes.
`run-all.sh` sets `SUPPLE_TESTS_FULL=1` (full sequence sets) for `release` only
and prints a summary table—read both output and exit status. Run
`clean-clone.sh` before a release or after adding files/dependencies.

Native CI (`.github/workflows/build.yml`) runs on demand on GitHub:
`gh workflow run build.yml --ref <branch> -f platforms=<linux|macos|windows|all>`,
then `gh run watch <id> --exit-status` (`gh run view <id> --log-failed` on
failure; see `CONTRIBUTING.md` for iteration flags and cache seeding).

**Conventions:** C++20, CMake + Ninja, warning-clean under
`-Wall -Wextra -Wpedantic` (Clang and GCC), `.clang-format` (23.1), doctest
(at least one `<lib>.tests` per library), `supple::Result<T>` instead of
exceptions across library APIs, small documented headers under
`libs/<name>/include/supple/<name>/`.

**Writing tests:** a new test extends an existing fixture
(`host/engine/tests/engine_fixture.h`, `daw/gui/tests/gui_fixture.h`, …) or
table rather than copying setup. A new test file needs a reason no existing
file fits. A change that adds a slow test says in its hand-back how long it
takes in `dev` and `asan`.

**CTest labels & opt-in tests:** `rt` (audio-path, runs everywhere),
`tsan-skip` (timing-heavy, excluded from `tsan`), `slow` (excluded from
`gcc`/`tsan`/`rtsan`; `plugin.export.source` also skips `asan`). The `gcc` test
preset also skips the heavy engine entries (those with a 1200 s timeout in
`host/engine/CMakeLists.txt`, and `engine-plan-soak.tests`); it still builds
everything. Never decide test pass/fail by wall-clock time. Ordinary tests use
dummy audio and offscreen rendering. Opt-in env vars (require exact `1`, skipped
otherwise): `SUPPLE_AUDIO_DEVICE_TEST` (real audio device), `SUPPLE_GUI_DISPLAY_TEST`
(native plugin editor windows), `SUPPLE_MIDI_DEVICE_TEST` (native MIDI inputs
with fake audio), `SUPPLE_EDITOR_PROBE_TEST` (on-screen stock plugin editor
probes—set in native CI, never on an active desktop). `SUPPLE_REQUIRE_OFFSCREEN`
(any value; native CI sets `1`) makes GUI tests (`daw/gui/tests/offscreen.h`)
and the plugin template's UI tests fail instead of skipping when offscreen
rendering cannot start; without it they skip, except GUI tests off Linux,
which always fail. On-demand tools: `tools/validator/{build,run}.sh` (`clap-validator` 0.4.1) and
`python3 tools/reaper-check/check.py --build-dir build/dev`.

## Reviewing

Check in this order:
1. Correctness, with a concrete failure scenario per finding.
2. Real-time safety on the audio path and RT/offline bit-equivalence.
3. Determinism of renders and serialized formats.
4. Tests that fail without the change (fixes) or cover new behaviour
   (features), at the right layer.
5. Structured, actionable errors at command and file boundaries.
6. Specs, ADRs, guides, `skill/generated/` and `STATUS.md` updated together.
7. No new license exposure; no hard-coded product name or version.
8. Holds on Linux, macOS and Windows (native CI passed or due before merge).

Cite file and line, what goes wrong, and how to reproduce. Separate findings
from suggestions.

## Commits & definition of done

One topic per commit, staged with explicit paths, subject `Area: what changed`
(body explains *why* when non-obvious). Formatting-only changes get their own
commit. `main` moves only on a green `run-all.sh` and native CI.

Done means: code, tests and docs updated; relevant local presets and native CI
green; `STATUS.md` current; license-clean; reviewed by someone other than the
author. Never claim something works unless you ran it. Hand-back reports list
files changed, exact commands run with results, and open questions/pending CI.
