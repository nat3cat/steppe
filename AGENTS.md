# Working on Steppe

Rules for everyone who changes this repository, people and coding agents alike.
[ARCHITECTURE.md](ARCHITECTURE.md) is the map and [docs/README.md](docs/README.md)
lists the rest; read the spec of the part you touch. Existing behaviour and tests
are deliberate unless evidence says otherwise. When code, spec and decision
disagree, find out from tests and git which is right, correct the others in the
same change, and say so in your report.

## Rules

1. **Licences.** The DAW is GPL-3.0-or-later. `plugins/`, `modules/` and the
   libraries listed in `cmake/LicenseIsolation.cmake` are MIT and link nothing
   else of ours. All code and assets are original: never copy from GPL, AGPL or
   proprietary software, and don't read GPL source while implementing. A
   dependency goes in `third_party/` with its licence, a `manifest.json` entry and
   a line in `THIRD_PARTY.md`, and must be permissive. The exceptions (ASIO, LAME,
   libltc) are for the DAW only; any other needs the maintainer.
2. **Real-time safety.** Code on an audio path never allocates, frees, locks,
   blocks, logs, throws or touches files. Hand state over with lock-free queues
   and pointer swaps. Mark entry points `SUPPLE_RT` and run their tests under the
   `rtsan` preset. A system call there needs `rt::ScopedSanctionedSyscall` and a
   decision that allows it.
3. **Determinism.** Offline renders repeat bit for bit, and real-time output is
   identical to them in every executor and through the bridge
   (`host/engine/tests/realtime/test_realtime_mix.cpp`).
4. **Three platforms.** Every change must hold on Linux, macOS and Windows. Change
   the counterparts together (`_WIN32`, `__APPLE__`, `.mm`, per-platform files) and
   look for the same bug on the others. A local Linux run proves nothing about
   them; run native CI before merging, or say that you didn't.
5. **No migrations yet.** Projects, presets, patches and preferences are JSON with
   a `schema`. Nobody keeps old ones, so code never reads an older form: a change
   that would misread older files raises the major version, which refuses them with
   a clear error. Every field needs a round-trip test.
6. **One name.** Product name, slug, vendor and version come from
   `<supple/product.h>`, generated from `cmake/Product.cmake`. Never write them out
   in code, paths or interface text. The C++ namespace is `supple::`.
7. **The user's machine is not ours.** Never change system settings, services,
   drivers or file associations. Write outside Steppe's own folders only when the
   user asks.

## How things are done here

- **Folders.** `host/engine/src`, `host/engine/tests` and `daw/gui/app` have one
  for each subject ([the list](ARCHITECTURE.md#where-things-are)), and an include
  names it: `"launcher/launch_place.h"`.
- **Commands** are defined once, in C++ (`host/engine/src/*/*command*.cpp`,
  `host/commands/src/`, `host/sandbox/src/`): a summary of at most 80 characters,
  tested examples, errors with `code`, `message`, `path` and `hint`. Run
  `tools/gen/update-generated.sh` afterwards and commit `skill/generated/`; never
  edit it by hand.
- **Library APIs** return `supple::Result<T>`. Public headers live in
  `<library>/include/supple/<name>/`. C++20, no warnings on Clang or GCC.
- **Tests** are doctest, next to the code, on the existing fixtures
  (`host/engine/tests/engine_fixture.h`, `daw/gui/tests/gui_fixture.h`). They fail
  without your change, use dummy audio and offscreen rendering, and never decide by
  the clock. Don't weaken one to make it pass.
- **Pictures.** Look at what you changed on screen:
  `build/dev/daw/gui/steppe --offscreen --no-socket --audio dummy --generate 6 --size 1400x900 --frames 5 --snapshot out.png`,
  with `--action ui.mixer` and the like. Run `gui-ui.tests`, `gui-views.tests` and
  `gui-app.tests` directly from `build/dev/daw/gui/`; `ctest` renders in software
  and shifts the reference pictures. Update those with a whole
  `SUPPLE_UPDATE_GOLDEN=1` run and look at every one that changed.
- **Plug-ins and modules** have rules of their own ([plugins](plugins/AGENTS.md),
  [modules](modules/AGENTS.md)). The framework (`plugins/template/framework/`) is
  also shipped inside every source export. Keep it MIT, self-contained and free of
  Steppe.
- **Comments** say why. No dates, review rounds, task names or history.
- **Documentation** follows [these rules](docs/README.md#how-we-write-docs). Change
  the sentence that is no longer true; don't append.

## Build, test, finish

```sh
cmake --workflow --preset dev        # configure, build and test
tools/ci/format.sh                   # --check only verifies
tools/ci/run-all.sh                  # licences, format and every Linux preset
```

[Building](docs/guides/building.md) explains the presets, the test switches and
native CI. Build the whole `gcc` preset after changing C++, since it warns where
Clang doesn't. Keep `TMPDIR` short (`/tmp`): socket paths have a limit.

One topic per commit, explicit paths, titled `Area: what changed`. Report what you
ran and what it said, and name what you did not run. Review for correctness first,
then real-time safety and determinism, then tests, errors, documents, licences and
the other platforms.
