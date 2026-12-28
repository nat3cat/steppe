# Packages

What the installed app looks like, and what installing and removing it promises.
Why it is built this way: [ADR-0048](../decisions/0048-packaging-and-distribution.md). How to build a package:
[building](../guides/building.md#packages).

`cmake --install` has two components. **Runtime** is the app, its helper
programs, Script Player, the private readers for saved sessions, SDL3, the
skill, fonts, licences and desktop integration. **Plugins** contains the
current stock CLAPs and their notices. The application ships with both.
Only the latter component is also offered for use in other hosts.
`package-runtime` builds exactly the targets both need, and
`SUPPLE_PACKAGE_ONLY=ON` leaves out formats that are not shipped. Names come
from `cmake/Product.cmake` and the build writes the count to `product.json`.

## Where the app finds its parts

Paths are relative to the running program, public host API, and win over the
build tree. Fonts are in `fonts/` beside the skill.

| | stock plug-ins | Script Player | skill |
|---|---|---|---|
| Linux, from `bin/` | `../lib/<slug>/plugins` | `../lib/<slug>/player` | `../share/<slug>/skill` |
| macOS, from `Contents/MacOS` | `../PlugIns/CLAP` | `../PlugIns/Player` | `../Resources/skill` |
| Windows | `plugins\clap` | `plugins\player` | `skill` |

The session readers live beside the Script Player folder, in `sessions`
(`Sessions` on macOS). `host::appendAppPluginPaths()` keeps explicit paths
first, then adds the stock folder, session readers, Script Player and the
standard paths. The engine and sandbox use that order. The GUI uses that
list by default and replaces it altogether when given explicit plug-in paths.
The app resolves old IDs without advertising the readers in
the browser. Script Player is scanned under supervision like a third-party
plug-in. Copies for other hosts exclude both private folders.

The skill is self-contained. `cmake/StageSkill.cmake` copies the example scores
its guides link to.

The Windows app opens no console; redirected output still works, and the engine,
MCP and bridge are console programs. The macOS bundle declares
microphone access and high DPI, and keeps notices inside each CLAP because its
`PlugIns` folder may hold only code.

## What the package scripts check

`tools/package/` names artifacts `<slug>-<version>-<platform>-<arch>.<ext>` and
refuses to finish when:

- a Linux binary has an undeclared dependency, a shared C++ runtime, exports one,
  or links JACK (the `linux-package` preset hides static runtimes);
- a macOS binary refers to a library outside the bundle, a symlink dangles or
  leaves the bundle, or the ad-hoc signature (inside out: binaries, CLAPs, app)
  does not verify;
- a Windows program's DLLs differ from what its imports resolve to.

The smoke test runs the installed app in an isolated user profile. It takes a
GUI snapshot, finds the stock plug-ins and renders a factory recording through
[Cornice](cornice.md) on the master. It checks the one-sample delay and the
peak at full Drive. It also plays a saved session with two private readers and
creates and exports a playable instrument. While the app is closed the
[MCP proxy](command-bus.md#mcp) lists its tools and a call gives the command
to open the installed app.

A draft release needs all three platforms from one commit. A draft made from
another commit is refused, and published releases are never changed.

## Installing and removing

- An installer touches only its own folders, needs no administrator and changes
  no system setting.
- It upgrades its own previous installation, remembers whether the CLAPs for
  other hosts were wanted, and refuses to overwrite anything it did not install.
- Every check runs before anything is removed, so a refused upgrade leaves the
  old version working.
- It keeps a list of the files it owns (on Windows `.installed-files` and
  `.installed-plugins`). Removal deletes those files and then empty folders,
  never recursively, and refuses links or paths that lead outside.
- Projects and preferences survive removal.
