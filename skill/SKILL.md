---
name: steppe
description: Use when working in the Steppe DAW or its plugin sandbox through MCP. Covers session structure, audio and MIDI editing, analysis, routing, and Steppe's languages.
---

# Steppe

The DAW server works on the open project. Its edits share the user's undo
history. The standalone plugin sandbox has a separate chain of plugin
instances. `session_get` shows that chain, its settings and its renders.

## Reading a project

`session_describe` gives a compact overview with object IDs. In the running
app, `gui_selection` lists selected tracks and items. Names can repeat.
A track (`tr_…`), an item on it (`it_…`) and the active take (`tk_…`) are
separate edit targets.

Even an empty timeline can produce sound. Channels can receive live input
or a modular rack, and the launcher holds clips outside the arrangement.
A waveform on the timeline can have an editable Music Code program or a
linked rack capture behind it.

## Where details live

MCP describes the commands available in this session. A dedicated tool
such as `track_set` has the registry name `track.set`. Other commands are
available through `exec` and, for DAW queries, `query`. With `describe`,
`{"group":"take"}` lists related operations and `{"command":"item.split"}`
gives a single command's arguments, results, errors and examples.

The guides explain how the parts fit together.

- [Sessions](guides/session.md) — routing, takes, time coordinates, edit scope and which signal a measurement represents
- [Racks](guides/racks.md) — channel connections, ports, polyphony, feedback and capture
- [Notation](guides/notation.md) — Steppe's text format for MIDI
- [Music Code](guides/music-code.md) — Lua programs attached to takes and automation, signal graphs and live instruments
- [DSP scripts](guides/dsp-language.md) — the C++ subset for plugins and [custom rack modules](guides/modules.md)
