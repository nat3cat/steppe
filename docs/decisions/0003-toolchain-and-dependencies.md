# ADR-0003: Vendored permissive dependencies, two licences, CI on request

## Decision

- **Everything is in the repository.** Dependencies are vendored under `third_party/` at a pinned
  version, with their licence, so a clone builds offline. The exceptions are SDL3, OpenGL and zlib,
  which the system provides. An upgrade is a commit that touches `third_party/manifest.json`.
- **Only permissive licences**, checked by `tools/license-check/check.py` in every build.
- **The DAW is GPL-3.0-or-later; plug-ins, rack modules and the libraries they link are MIT.** The
  build refuses MIT code that links anything else of ours (`cmake/LicenseIsolation.cmake`). Three
  dependencies are for the DAW only: the ASIO SDK (GPL-3.0, Windows), LAME and libltc (LGPL).
- **C++20**, Clang and GCC on Linux, AppleClang with the system's libc++ on macOS 14.4 and later,
  clang-cl on Windows 10 1903 and later. Errors are values, `supple::Result<T>`, with a code, a
  message, a path and a hint.
- **Output is bit-identical within a platform**, not between platforms.
- **CI runs when someone asks for it**, never on a push. Hosted macOS and Windows runners are slow and
  cost money; the everyday gate is `tools/ci/run-all.sh` on a developer's machine.

## Why

The ASIO SDK is available under the GPL or a signed agreement with Steinberg; the DAW's licence follows
from choosing the first. Plug-ins stay MIT because people build on them in other hosts, and one GPL
library in a plug-in binary would end that. The boundary is a link-time check because a comment in a
document did not hold.

## Alternatives

- **FetchContent or a package manager:** needs a network at configure time and moves under us.
- **Our own JSON instead of nlohmann or RapidJSON:** ours, for error messages with line, column and
  path, ordered keys and canonical output. Agents write these files by hand.
- **Our own loudness meter instead of libebur128:** ours, checked against the EBU's test signals; the
  other analyzers share its filters.
- **A bundled LLVM runtime on macOS:** a second libc++ beside plug-ins that use the system's.
