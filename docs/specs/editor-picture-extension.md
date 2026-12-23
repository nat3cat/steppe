# CLAP extension: editor picture

`com.suppleaudio.editor-picture/1`, `plugins/suite/semantic/include/supple/clap/editor_picture.h`. A host asks a plug-in to draw its
editor without a window, optionally after mouse or keyboard input. An agent can't look at a window; with this it sees
what it has drawn and tries its own controls (`dsp.preview`).

Both functions are called on the main thread.

- **`watch(on)`** keeps meters and displays up to date as if an editor were open. Turn it on before processing the audio that the
  picture should show, and off afterwards. It never changes audio.
- **`draw(scale, input, count, out, why)`** makes the editor, gives it the input in order and draws it.
  - A `CLAP_SUPPLE_POINTER_KEY` carries an unshifted key code in bits 16 to 31 of `flags`, with modifiers in the low bits. This
    keeps the input size fixed. A plug-in that does not know the event skips it. A key does not move the pointer.
  - What the input edits reaches the host like a user's edits, as gestures that are closed when `draw` returns.
  - The picture shows the state after the input: a menu that is open, a drag still held.
  - `out` gets width and height as little-endian `uint32`, then RGBA with 8 bits each, from the top. `scale` is clamped to 0.25
    to 4 times the design size.
  - It returns false if it can't draw here, with one line in `why`. If the renderer isn't available, the input has not
    been applied.
  - It leaves the host's graphics context and an open editor alone.

The same state gives the same bytes on the same machine, not on another one.

The struct grows only at its end; anything else gets `/2`. Plug-ins in a bridge offer no pictures.

Our script player draws with EGL on Linux, Metal on macOS and WGL on Windows, which needs framebuffer objects. Windows' own
software renderer doesn't have them, so CI brings Mesa.
