# ADR-0048: Unsigned downloads for one user, with everything they need

What the packages contain is in [distribution](../specs/distribution.md).

## Decision

- **Linux:** a tar.xz that runs where it is unpacked, with an installer for the home folder. **macOS:** a dmg
  and a zip of the app. **Windows:** an installer without administrator rights, and a zip.
- They change nothing outside their own folders: no file associations, no audio or agent settings. Copying
  the stock plug-ins to where other hosts look is an option, off by default.
- **Binaries are not signed by a paid identity.** The guide says what to click.
- **On Linux every binary carries its own C++ runtime, hidden.** A shared one would be loaded before a
  third-party plug-in that needs a newer one, and the plug-in would fail.
- Releases are built in an Ubuntu 22.04 container, on request; publishing is a person's click.
- `<slug>-mcp` sits beside the app at a stable path, for agents to register.

## Alternatives

- **Flatpak, Snap:** the sandbox stands between the DAW and the user's plug-ins, real-time audio and agents.
- **AppImage:** another mount path at each start, so no stable path for agents.
- **WiX, Inno Setup:** licences of parts of their output. NSIS is used without its LZMA compressor.
