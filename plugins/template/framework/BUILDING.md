# Building an exported script

You need CMake 3.27, Ninja, Git and a C++20 compiler.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
cmake --build build/release --target product-install    # into your own plug-in folders
```

The plug-ins are in `build/release/plugins/`, each with its licence and notices. A folder has one build type; Visual
Studio's and Xcode's own generators are refused.

| System | Formats | Notes |
| --- | --- | --- |
| Linux | CLAP, VST3 | Debian and Ubuntu: `build-essential libx11-dev libxcursor-dev libxrandr-dev libxext-dev libgl1-mesa-dev` |
| macOS 13.3 or later | CLAP, VST3, Audio Unit | the Xcode command-line tools; the editor draws with Metal (`-DSUPPLE_METAL=OFF` for OpenGL) |
| Windows, x64 | CLAP, VST3 | in a Visual Studio developer prompt, with `-G Ninja`; the editor needs an OpenGL 2 driver |

Configure again after changing `product/product.cmake`, and from an empty build folder after changing the plug-in's ID.

## Presets and options

| Preset | For |
| --- | --- |
| `release` | what you ship |
| `debug` | debugging, with warnings as errors |
| `asan` | AddressSanitizer and UBSan |
| `tsan` | ThreadSanitizer, without the editor |
| `rtsan` | RealtimeSanitizer (Clang 20 or later): an allocation, a lock or a file access on the audio thread fails the test |

The options `SUPPLE_BUILD_VST3`, `SUPPLE_BUILD_GUI` and `SUPPLE_BUILD_TESTS` are on; turn off what you don't need.

## Without a network

The first configure downloads the libraries that `cmake/Pins.cmake` names. To build without a network, fetch them once:

```sh
cmake -P framework/tools/vendor.cmake
```

They land in `vendor/`, which later configures use by themselves. Give another folder with `-DDIR=` here and
`-DSUPPLE_VENDOR_DIR=` when you configure.

## Before you release

- `cmake -DPRESET=release -P framework/tools/validate.cmake` runs pluginval, clap-validator when it is installed, and
  `auval` on macOS.
- Open each format in the hosts you support, on each system you ship. A test proves that the window opens and draws, not
  that a host is happy with it.
- Choose your own `PRODUCT_AU_MANUFACTURER` and register it with Apple.

`cmake --build build/release --target product-package` writes an archive to `build/release/package/`, on macOS also a
`.pkg`, and on Windows an installer when Inno Setup 6.3 is installed. Signing is off until you ask for it, with an option
or an environment variable of the same name:

| Option | Effect |
| --- | --- |
| `SUPPLE_SIGN_IDENTITY` | macOS: signs the plug-ins with this Developer ID Application identity |
| `SUPPLE_INSTALLER_IDENTITY` | macOS: signs the `.pkg` with this Developer ID Installer identity |
| `SUPPLE_NOTARY_PROFILE` | macOS: notarizes both with this `notarytool` profile |
| `SUPPLE_SIGN_COMMAND` | Windows: a command that signs the file named after it |
