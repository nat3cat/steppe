# Distribution contract

ADRs 0048, 0049 and 0144 define the layouts and rationale. Product identity comes exclusively
from `cmake/Product.cmake`. `cmake --install` exposes components `Runtime`
(five programs, Script Player, SDL3, resources, licenses and desktop
integration sources) and `Plugins` (the 24 stock CLAPs plus licenses and
notices).
`package-runtime` builds exactly the needed distribution targets.

The executable-relative stock-plugin and skill lookup is public host API.
Linux: `../lib/<slug>/plugins` and `../share/<slug>/skill` from `bin/`.
Windows: `plugins/clap` and `skill` from the flat executable directory.
macOS: `../PlugIns/CLAP` and `../Resources/skill` from `Contents/MacOS/`.
The private Script Player module is `Script Player.clap` in
`../lib/<slug>/player/` on Linux, `plugins/player/` on Windows and
`../PlugIns/Player/` on macOS. These paths are executable-relative.
`host::appendAppPluginPaths()` adds stock, then this one module, then
the standard paths, preserving earlier entries. An explicit GUI
`--plugin-path` still replaces the search path. In a build tree the
stock directory already contains the player. In packages it scans
under the same supervision as other non-stock modules. Stock-only
copies for external hosts never include it.

The build and the installed application ship the same self-contained
skill. Its music guide links to copies of the example scores and Water
Piano instrument in `skill/examples/`. Keep the originals with their
session builders in `docs/demos/`.

Fonts are a sibling `fonts/` directory to the installed skill. Installed
paths take precedence over build-tree fallback; CMake's macOS GUI bundle
also resolves resources and bridge/scanner helpers from its containing build tree. `engine exec` uses
the same stock discovery as the GUI and other engine modes.

Windows GUI startup creates no console; CLI invocations preserve redirected
output and attach to a parent console when available. Engine/MCP/bridge/
scanner remain console programs. macOS's bundle declares microphone access,
high DPI, the configured minimum OS, product identity and icon. The build
keeps a `daw/gui/<slug>` symlink for existing launch commands; CTest uses the
actual executable target path.

Artifacts are `<slug>-<version>-<platform>-<arch>.<ext>`: Linux x86_64 tar.xz,
macOS arm64 dmg/zip, Windows x86_64 exe/zip. Draft-release creation and updates
require a successful all-platform run. An existing draft must target the exact
commit being built; a different revision requires deleting the draft or bumping
the version and rebuilding all platforms. Published releases are never modified.
Linux packages use the `linux-package` preset's hidden static C++ runtimes
for all five programs, Script Player and the stock CLAPs; the parent forwards configure
flags without modifying shared plugin-template files. Release CI uses Clang 22
with GCC 12 libstdc++ on Ubuntu 22.04. Package audit rejects
unresolved/undeclared ELF dependencies, shared libstdc++/libgcc_s, C++ runtime
exports and linked JACK. macOS finalization
rejects unbundled non-system absolute dylib references and verifies the
finished ad-hoc signature. Installed smoke checks exercise GUI snapshots,
stock plugin discovery without explicit paths, creation, reopening,
playback and binary export of a new instrument, MCP's clean missing-app
failure, and required helper/resource presence in an isolated user profile.
macOS plugin notices stay inside each CLAP bundle's `Contents/Resources`;
the surrounding `PlugIns` directory contains code only. Finalization signs
nested binaries, then CLAP bundles, then the application and its main executable.
This follows Apple's [nested-code placement and signing rules](https://developer.apple.com/library/archive/documentation/Security/Conceptual/CodeSigningGuide/Procedures/Procedures.html).
The installed private SDL dylib contains the resolved library bytes even when
the package manager's imported path is a symlink. Bundle finalization rejects
dangling symlinks and links that leave the application.

Installers upgrade their own prior installation and refuse foreign target
collisions. Windows checks mapped binaries before uninstalling the previous
version, remembers the external-plugin choice, and removes only staged file
paths with nonrecursive directory cleanup.
Windows persists relative UTF-16 ownership inventories in `.installed-files`
and `.installed-plugins`. Upgrade preflight checks both the app and selected
external CLAP files before removal; unowned new paths are refused. `/PLUGINS`
selects the optional component for silent installation. Uninstall refuses
reparse points in private app/plugin directory chains before any deletion.
Linux similarly refuses symlinked private payload ancestors, keeping the
manifest on refusal; external bin/desktop/icon/CLAP entries remain path-based.
Linux validates every ownership file/directory record before removal and rejects
parent traversal outside the recorded installation roots.
Windows DLL staging resolves PE dependencies, excludes OS API sets/OpenGL,
and audits the exact staged root set against the resolved inventory. Both SDL
and zlib runtime notices ship, with zlib's configured version recorded.
Linux records owned payload and
integration paths, preserves user files during upgrade/removal, and prunes
only owned directory ancestors. Linux upgrades remember external-plugin opt-in
and preflight all new destinations against previous ownership before uninstalling,
so a collision leaves the old version intact. Optional macOS CLAP installation documents
recursive quarantine removal after copying trusted plugins.

`SUPPLE_PACKAGE_ONLY=ON` (requires `SUPPLE_BUILD_TESTS=OFF`) sets
`SUPPLE_BUILD_VST3` off in the shared stock/player build
(`plugins/stock/CMakeLists.txt`), building CLAP and notice outputs only without
unshipped wrappers (such as VST3), while `package-runtime` builds only the five
programs, `skill-tree`, `plugin-player` and the 24 shipped stock `plugin-<name>` targets.
Normal native builds retain tests and any opt-in plugin formats
(`SUPPLE_PLUGIN_VST3=ON`); no shared template file changes are required.
