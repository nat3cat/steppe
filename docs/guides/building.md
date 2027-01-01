# Building Steppe

Steppe builds with CMake and Ninja on Linux, macOS and Windows. The GUI needs
SDL3, OpenGL and zlib; Linux also needs the X11 and EGL development libraries.
The other library dependencies are vendored under `third_party/`. Once the
platform's build tools and system dependencies are installed (including the
first vcpkg install on Windows), the normal build works offline.

Binary names follow `PRODUCT_SLUG` in `cmake/Product.cmake` (`steppe` today).
Each preset builds into `build/<preset>/`. The examples use `release` on
Linux and the platform presets on macOS and Windows.

For prebuilt downloads, see [Installing Steppe](installing.md) instead. Using
the app, plugins and agents is covered in the [manual](manual.md).

## Linux (x86_64)

You need:

- CMake 3.25 or newer, Ninja, Python 3 and Git;
- Clang with C++20 support (CI uses Clang 22);
- the development packages for SDL3 (3.2 or newer), OpenGL/EGL, zlib and X11.

On Arch Linux:

```sh
sudo pacman -S --needed cmake ninja clang python git sdl3 mesa zlib libx11
```

On Debian or Ubuntu:

```sh
sudo apt install cmake ninja-build clang python3 git \
  libgl-dev libegl-dev zlib1g-dev libx11-dev libxext-dev libxcursor-dev libxrandr-dev
```

Distributions without an SDL3 package (Ubuntu 24.04 and older, for example)
can build it into a private prefix, as CI does:

```sh
curl -fLO https://github.com/libsdl-org/SDL/releases/download/release-3.2.30/SDL3-3.2.30.tar.gz
tar -xzf SDL3-3.2.30.tar.gz
cmake -S SDL3-3.2.30 -B sdl3-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local/sdl3" -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cmake --build sdl3-build && cmake --install sdl3-build
export CMAKE_PREFIX_PATH="$HOME/.local/sdl3"   # before configuring Steppe
```

Build, test and start the app:

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
build/release/daw/gui/steppe              # a new project
build/release/daw/gui/steppe song.json    # open one
```

At run time Steppe needs X11 or XWayland and a JACK server. PipeWire's JACK
support (`pipewire-jack`) counts. The JACK library is loaded when the engine
starts, so building needs no JACK development package.

## macOS (Apple Silicon, macOS 14.4+)

You need:

- the Xcode Command Line Tools (`xcode-select --install`), which provide
  Apple Clang and the SDK, including zlib and OpenGL;
- [Homebrew](https://brew.sh) for the rest:

```sh
brew install cmake ninja sdl3 python
```

The `macos` preset builds Debug by default. Pass a build type for an
optimized app:

```sh
cmake --preset macos -DCMAKE_BUILD_TYPE=Release
cmake --build --preset macos -j 8
ctest --preset macos
build/macos/daw/gui/steppe                # a new project
```

The `macos` build preset uses two jobs by default, the limit for GitHub's
hosted runners. Pass `-j` to use more cores. The app bundle is
`build/macos/daw/gui/steppe.app`; `build/macos/daw/gui/steppe` is a symlink to
the executable inside it. Only arm64 is supported.

## Windows (x64, Windows 10 1903+)

You need:

- Visual Studio 2022 or its Build Tools, with the **Desktop development with
  C++** workload and the **C++ Clang tools for Windows** component. This
  provides `clang-cl`, the Windows SDK, CMake and Ninja;
- Python 3 and Git for Windows. A few tests use Git's `bash`;
- [vcpkg](https://github.com/microsoft/vcpkg), cloned and bootstrapped, with
  the `VCPKG_ROOT` environment variable pointing at it. The first configure
  installs SDL3 and zlib from `vcpkg.json`, which needs a network connection.

Build from an **x64 Native Tools Command Prompt for VS 2022**, so that the
compiler, linker and SDK are on `PATH`:

```bat
cmake --preset windows -DCMAKE_BUILD_TYPE=Release
cmake --build --preset windows
ctest --preset windows
build\windows\daw\gui\steppe.exe
```

Like `macos`, the `windows` preset builds Debug unless you pass a build type.
Audio uses WASAPI by default, with ASIO available in **Edit > Audio device…**.

## What you get

| path | |
| --- | --- |
| `build/<preset>/daw/gui/steppe` | the app |
| `build/<preset>/host/engine/steppe-engine` | the engine without a window: renders, scripts, an MCP server |
| `build/<preset>/mcp/steppe-mcp` | connects an agent to the running app |
| `build/<preset>/plugins/clap/` | the stock plug-ins and Script Player |

On Windows the programs end in `.exe`. [The manual](manual.md#agents-mcp) explains
how to connect an agent to this copy.

## Presets

| preset | |
| --- | --- |
| `dev` | Clang, Debug. The everyday build |
| `release` | Clang, optimised |
| `gcc` | GCC, Debug, for the warnings only GCC gives |
| `asan` | address and undefined-behaviour sanitizers, with leak checks |
| `tsan` | thread sanitizer |
| `rtsan` | real-time sanitizer over the audio path, without the GUI |
| `fuzz` | libFuzzer targets and their seeds ([guide](../../tests/fuzz/README.md)) |
| `macos`, `windows` | Debug; pass `-DCMAKE_BUILD_TYPE=Release` for speed |
| `linux-package` | what the Linux package ships; no tests |

`cmake --workflow --preset <name>` configures, builds and tests.
`tools/ci/run-all.sh` checks licences and format, then does that for every Linux
preset but the last, in roughly half an hour. `tools/ci/clean-clone.sh` builds a
fresh clone of HEAD offline; run it after adding files or dependencies.

Debug builds compile the hottest DSP files with `-O2` (`supple_hot_sources` in
`cmake/Defaults.cmake`), so that the tests finish; assertions and strict floating
point stay on.

Native Linux builds use ccache when it is installed, and worktrees share what they
compile in build folders of one name. `-DCMAKE_C_COMPILER_LAUNCHER=
-DCMAKE_CXX_COMPILER_LAUNCHER=` turns that off, and another launcher there replaces
it. Precompiled headers are left out then: they hold absolute paths, so what
includes one can't be shared. `-DSUPPLE_CCACHE_PCH=ON` brings them back, for a
faster first build and a slower one in the next worktree. Tests that find files by
`__FILE__` need `FILE_PATHS` in `supple_add_tests`. Most debug information names the
sources relative to the source tree: start the debugger there.

## Tests

`ctest --preset <name>` runs everything the preset covers. Labels: `slow` is left
out of `gcc`, `tsan` and `rtsan`; `gcc-skip`, `tsan-skip` and `asan-skip` name
theirs. To run one file of the engine's tests:

```sh
ctest --preset dev -R '^engine\.tests\.test_realtime_transport$'
build/dev/host/engine/engine.tests '-tc=*punch*'
```

Building a test target also builds the plug-ins and helpers it needs. Run the
GUI's picture tests (`gui-ui.tests`, `gui-views.tests`, `gui-app.tests`) directly
from `build/dev/daw/gui/`: under `ctest` they draw in software and the
pictures differ slightly.

Ordinary tests open no device and no window. These variables, set to `1`, change
that or the amount of work:

| variable | |
| --- | --- |
| `SUPPLE_AUDIO_DEVICE_TEST`, `SUPPLE_MIDI_DEVICE_TEST` | use the real audio device; real MIDI inputs on macOS and Windows |
| `SUPPLE_GUI_DISPLAY_TEST` | open plug-in editor windows on your desktop |
| `SUPPLE_EDITOR_PROBE_TEST` | embed every stock editor on screen (Linux, Windows), and let the framework's own tests open a window |
| `SUPPLE_TESTS_FULL` | the long versions of the seeded tests and all source exports; `run-all.sh` sets it for `release` |
| `SUPPLE_UPDATE_GOLDEN` | rewrite the reference pictures, in a run without a filter |
| `SUPPLE_REQUIRE_OFFSCREEN` | fail instead of skipping when offscreen drawing is missing |
| `SUPPLE_SCRIPT_INTERPRET` | run DSP scripts in the interpreter, to compare with compiled code; it allocates on the audio thread, so Debug only |

`engine.tests` is one list of files on every platform. A case that needs Linux is
fenced in the file, and `engine.portable-sources` finds the ones that forgot.
JACK, `/proc`, memory locking and CPU affinity are the usual reasons.

## Native CI

`.github/workflows/build.yml` builds and tests on GitHub's runners. It never starts
by itself:

```sh
gh workflow run build.yml --ref <branch> -f platforms=all   # or linux, macos, windows
gh run watch <run-id> --exit-status
gh run view <run-id> --log-failed
```

A run before merging uses nothing else. While chasing a failure, narrow it with
`-f targets='engine.tests'` and `-f tests='^engine\.tests\.test_app$'`, repeat with
`-f repeat=20`, fill the heap with junk with `-f scribble=true`, or print passing
tests with `-f verbose=true`. Such a run is titled an iteration. Pushing an
annotated tag `ci/<branch>-<n>` whose message is `platforms=macos` starts one too;
delete the tag afterwards.

GitHub keeps 10 GB of caches, and a branch reads only its own and `main`'s. Runs on
`main` save their compiler cache; a branch saves with `-f save_caches=true`. After a
merge, seed `main` with a full build and drop the branch's caches:

```sh
gh workflow run build.yml --ref main -f platforms=all -f tests='^core-json'
gh cache delete --all --ref refs/heads/<branch> --succeed-on-no-caches
```

## Exported plug-ins

`plugin.export.source` checks in every run that an export sounds like its script, as a
Debug CLAP from the compiler that built Steppe. `.github/workflows/exports.yml` checks
the rest of what an export promises. It exports an effect and an instrument, then does
what [the export's own guide](../../plugins/template/framework/BUILDING.md) says on each
system: a Release build of every format, with GCC, Apple's Clang and Microsoft's
compiler; the export's tests; pluginval, clap-validator and `auval`; the archive and
the installers. The packages are attached to the run.

```sh
gh workflow run exports.yml --ref <branch> -f platforms=all   # or linux, macos, windows
```

Run it before a release, and before merging a change to `plugins/template/`,
`plugins/suite/` or `host/commands/src/source_export.cpp`.

## Packages

What they contain and promise is in the [packages spec](../specs/distribution.md).
Build one on its own platform; it lands in `dist/`.

```sh
# Linux. Release builds use the Ubuntu 22.04 container of package.yml, for its old glibc.
cmake --preset linux-package
cmake --build --preset linux-package --target package-runtime
python3 tools/package/linux.py --build-dir build/linux-package

# macOS
cmake --preset macos -DCMAKE_BUILD_TYPE=Release -DSUPPLE_BUILD_TESTS=OFF -DSUPPLE_PACKAGE_ONLY=ON
cmake --build --preset macos --target package-runtime
python3 tools/package/macos.py --build-dir build/macos

# Windows, with NSIS installed
cmake --preset windows -DCMAKE_BUILD_TYPE=Release -DSUPPLE_BUILD_TESTS=OFF -DSUPPLE_PACKAGE_ONLY=ON
cmake --build --preset windows --target package-runtime
python tools/package/windows.py --build-dir build/windows
```

`gh workflow run package.yml --ref <branch> -f platforms=all` builds all three and
tries the installers. Before a release, [the REAPER check](../../tools/reaper-check/README.md)
tries every plug-in in another host. With `-f draft_release=true` it attaches them to a draft
release for the version in `cmake/Product.cmake`. It never publishes.
