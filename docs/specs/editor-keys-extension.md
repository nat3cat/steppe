# CLAP extension: editor keys

`com.suppleaudio.editor-keys/1`, `plugins/suite/semantic/include/supple/clap/editor_keys.h`. An editor that has the keyboard
hands the keys it has no use for to the host, so that Space, undo and the host's other shortcuts work there. Any plug-in and
any host can implement it; without it such a key ends in the editor.

- `unused(key, modifiers)` is called on the main thread, once for each press. The host may act on it later: what a shortcut does
  can close the editor that is still calling.
- `key` is the unshifted character, or `CLAP_SUPPLE_KEY_USAGE` with the key's USB HID usage where it has none (F1, Home,
  the keypad). Modifiers alone are not reported.
- A key typed into a text field or a menu is a used one, a space too.
- The struct grows only at its end; anything else gets `/2`.

**In the host**, `Instance::takeEditorRequests()` brings the keys in the order pressed, in process and over the bridge. At most 64
wait there. [The window](gui-editors.md#plug-in-editors) gives them to the global section of the keymap.
