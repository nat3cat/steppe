---
name: steppe
description: Companion guide to the Steppe DAW and plugin sandbox MCP server — exploring sessions, commands, plugins, racks, MIDI notation, audio rendering/analysis, and writing custom DSP plugins and rack modules. Use whenever working with Steppe through its MCP tools.
---

# Steppe

Steppe is a DAW (and optional standalone plugin sandbox) driven by typed commands shared with the GUI. Session edits enter the undo history; queries, previews, and renders do not.

The MCP server is self-describing. Explore the live session, commands, plugins, and modules directly instead of guessing.

## Discovering and calling commands

Dedicated MCP tools cover common operations (`session_describe`, `track_*`, `item_*`, `midi_*`, `fx_*`, `route_add`, `env_*`, `modulate`, `render_*`, `analyze_*`, `branch_*`, `transport_*`, `batch`, `gui_selection`). For everything else:

1. `describe {}` — lists every command group with a one-line summary.
2. `describe {"group": "rack"}` or `describe {"text": "preset"}` — lists matching commands.
3. `describe {"command": "rack.patch"}` — returns full argument/result schemas, errors, and examples.
4. Run mutating commands with `exec {"command": "...", "args": {...}}`, or read-only ones with `query {"command": "...", "args": {...}}`.

Registry commands use dotted names (`fx.patch.list`); dedicated MCP tools use underscores (`fx_patch_get`). Only names in `tools/list` are callable directly.

| Operation | DAW tool | Sandbox tool |
|---|---|---|
| Render | `render_mix` / `render_audition` | `render` |
| Analyze / compare | `analyze_render`, `analyze_track`, `analyze_compare` | `analyze`, `compare` |
| Read / merge patch | `fx_patch_get`, `fx_patch_merge` | `patch_get`, `patch_merge` |
| Inspect before adding | `query` with `plugin.describe` and `plugin` | Load a sandbox instance first |
| Inspect a loaded instance | `fx_describe {"fx":"fx_1","full":true}` | `plugin_describe` with `instance` and `detail:"full"` |

## Practical mechanics

- **Orient first.** `session_describe` summarizes tracks, FX chains, routes, and console settings; `gui_selection` shows what the user currently has selected in the app.
- **Find a sound before editing.** Try `plugin_list {"feature":"instrument"}` or `{"feature":"reverb"}`. Use `query {"command":"plugin.describe","args":{"plugin":"Ghyll","filter":"width"}}` to find controls. Check a proposed `patch` in the same query. Put knob values under `patch.params`. Pass the resulting patch to `fx_add`. For a sampler with `material_hint`, put the `sample_input` from `music.instrument` in `patch.properties.material` first.
- **Inspect plugins and modules live.** `plugin_list` lists every available plugin (stock, third-party CLAP, and custom DSP scripts). On a loaded instance, `fx_describe {"fx": "fx_1", "full": true}` returns all parameter keys, physical units, ranges, choices, `active_when` conditions, descriptions, live problems, drum/key note names, and the patch schema. `fx_patch_get {"fx": "fx_1", "changed_only": true}` shows only non-default values. For modular racks, use `module.list`, `module.describe`, and `module.get` (which returns any built-in or library module's full source).
- **Physical units and merge patches.** Semantic plugins accept physical units (`"-3 dB"`, `"1.2 kHz"`, `"5 ms"`, `"50%"`) or plain numbers in their canonical unit. Pass only the keys you want to change to `fx_patch_merge`; `null` removes a key. Plain (non-semantic) plugins use `fx.param.set`.
- **Atomic batches and Lua scripting.** `batch` runs multiple commands as one atomic undo step; later steps can reference earlier results with `"${step_as.field}"` (for example, `"track": "${t.track}"`). For loops, conditionals, or math over the command bus, `script.run` executes sandboxed Lua 5.4 (`q.<group>.<cmd>{...}`, `q.batch(label, fn)`).
- **Listen, measure, and branch.** `render_audition` renders bars (with optional temporary `solo`, or `before` for stitched A/B clips) and returns inline audio (for audio-capable models) plus `bars`/`markers` timestamp maps without editing the session. Pair listening with `analyze_render` / `analyze_track` / `analyze_compare` (in the sandbox, `render` with `preview: true, include_audio: true` and `analyze: "summary"`). Use `branch_*` to try alternatives non-destructively so the user can A/B them.
- **Read errors.** Every error includes `code`, `path`, and an actionable `hint`—follow it rather than guessing.

## What Steppe offers (explore via `describe`)

- **Arrangement & MIDI:** `music`, `track`, `item`, `midi`, `take`, `audio`, `tempo`, `timesig`, `marker`, `region`
- **Clip launcher & song context:** `scene`, `clip`, `launch`, `arrangement`; `context`, `key`, `chord` (takes and clips can follow the song's key or chords)
- **Plugins, routing & automation:** `plugin`, `fx` (track, input, and take chains), `route` (sends, sidechain keys, MIDI routes), `group`, `vca`, `env`, `autoitem`
- **Modular racks & modulation:** `rack` (`rack.patch` adds named modules and cables together; `rack.probe` measures signals; `rack.capture` prints rack CV/gate to MIDI), `module`, `cable`, `modulate`, `modulation`
- **Custom plugins & rack modules:** `dsp` (`dsp.write`, `dsp.edit`, `dsp.check`, `dsp.test`, `dsp.preview`, `dsp.export`) compiles single-file C++ effects and instruments on save and hot-reloads them live; `module.write` and `module.fork` do the same for custom rack modules. Once compiled, custom plugins and modules work identically to built-in ones.
- **Transport, rendering & tuning:** `transport`, `render`, `analyze`, `branch`, `history`; in the sandbox, `optimize_*` can tune up to 32 active continuous parameters against a reference or target profile.

## Language references

Use the relevant guide when writing code or notation in Steppe. Each covers details beyond `describe`.

- **Compose and synthesize sound** with `guides/music-code.md`, a short core with units, examples and common mistakes. Use `query` for `music.examples`, `music.list` or `music.get` and `exec` for `music.check`, `music.preview`, `music.write`, `music.automate` or `music.instrument`. Load a task guide only when the work needs it:
  - `guides/music-code-reference.md`: score functions, chord and scale names, and program limits.
  - `generated/music-signals.md`: signal calls, port units, live support, trace names and processing costs.
  - `guides/music-code-songs.md`: find, revise and audition scores in a song, including several together with `music.revise`.
  - `guides/music-code-phrases.md`: notation as Lua notes, timing and touch.
  - `guides/music-code-voices.md`: vowels, per-note slides, named words, ringing strings, pressure, mapped kits.
  - `guides/music-code-recordings.md`: sample, measure or imprint a recording (`input`), grain clouds.
  - `guides/music-code-midi.md`: pedals and controllers, answering a MIDI part, keeping a player's edits.
  - `guides/music-code-lanes.md`: drawings on mixer lanes (`music.automate`).
  - `guides/music-code-instruments.md`: playable and portable instruments, editing a voice on a track, `music.library`.
  - `guides/music-code-racks.md` covers installing a voice in a rack, playing it, capturing notes and CV, and sharing the project.
  - `guides/music-code-inspect.md`: listen inside one strike with `music.trace`, find expensive voices.
  - `guides/music-code-components.md`: a small stateful processor for a playable voice with `component [[...]]` (a straight-line C++ subset, not general C++).
  - `guides/music-buffers.md`: arrays computed once, offline (a voice that plays a buffer cannot go live).
- **MIDI notation:** `guides/notation.md` (and `generated/notation-reference.md` for complete duration, chord, drum, and CC tables)
- **Custom DSP plugins (`Effect` / `Instrument`):** `guides/dsp-language.md` (and `generated/dsp-examples.md` for tested example scripts). Use its prepared `Fft` for spectral effects on a live signal.
- **Custom rack modules (`Module`):** `guides/modules.md` (plus `module.get` on any built-in module)

`generated/` also holds build-verified offline snapshots of command docs, Lua stubs, and built-in rack modules; prefer live `describe` and `module.describe` against the running host.
