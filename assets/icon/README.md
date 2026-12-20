# Application icon

Four blades lean into the wind and rise like the bars of a meter. The
desktop icon keeps Slate’s mint on graphite in every design.

| File | Use |
|---|---|
| `app.svg` | Master on Apple's icon grid (824 of 1024); source of `app.icns` |
| `app-square.svg` | Nearly full-bleed variant for Windows and Linux (`png/`, `app.ico`) |
| `app-small.svg` | Wider gaps and pixel-aligned roots for small sizes on every platform |
| `png/app-<n>.png` | 16 to 1024 px, for Linux icon themes and the window icon |
| `app.ico` | Windows: 16, 24, 32, 48, 64, 256 (PNG entries) |
| `app.icns` | macOS: 16 to 1024, including the @2x sizes |

Everything here is generated. Change the geometry in `tools/icon/build.py`,
then rebuild and commit the results.

```sh
python3 tools/icon/build.py      # needs resvg or rsvg-convert
```
