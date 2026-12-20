# ADR-0105: Audio for audio-capable agents

**Status:** Accepted, 2026-12-01. Extends ADR-0055 (render settings and outputs) and the MCP
adapter of ADR-0007. Requested by the co-director for agents whose model can listen.

Contracts: `specs/command-bus.md` §4.2–4.4 (core tools, audio content, tests); `specs/engine.md` §3
(Results, Listening, `render.audition`); `specs/sandbox.md` §3–4 (`preview`, `include_audio`);
`libs/command-bus/include/supple/cmd/inline_audio.h`.

## Context

An agent reached the audio it made only as numbers (`analyze.*`) or as a path it could not open.
Models that take audio input can listen, and MCP 2025-06-18 has `type: "audio"` content blocks
(base64 `data` and a `mimeType`). Three things were missing:

- a way to hand a render to the client as audio, without bloating every other caller's result;
- a short listening render: a few bars, one or two tracks, before against after, that does not
  change the project or its history;
- a way to relate what the agent hears ("the snare at 3.2 s") to the song ("bar 2, beat 3"), which
  needs the bar lines and markers in file seconds across tempo and meter changes.

The MCP output budget is 64 MiB (`mcp/src/wire_size.h`), a proxy's RPC frame 16 MiB, and the
engine's MP3 encoder is LGPL LAME (ADR-0055), which the sandbox and MIT libraries never link.

## Decision

1. **Commands name files; the MCP adapter attaches them.** With `include_audio`, a render command's
   result carries `inline_audio: [{path, mime_type, bytes}]`, never audio. The adapter (in process
   or the proxy, which runs on the same machine) reads each named file and appends one
   `{"type":"audio","data","mimeType"}` block after the text block. The base64 is made once and
   appears once: the text and `structuredContent` keep only the descriptors, and no audio crosses
   RPC. Only the render commands' results are honoured (`render`, `render.mix`, `render.stems`,
   `render.regions`, `render.audition`, dedicated or through `exec`), and only absolute paths whose
   extension matches the MIME type, so no other result can make the adapter read a file.
2. **Two budgets, both reported.** A command names at most 16 MiB of file bytes and 8 files per
   result; the rest are listed in `inline_audio_omitted` with a reason and a `render.inline_audio`
   warning. The adapter charges each block against the 64 MiB output after the result's two copies
   and stops at the first file it cannot attach, adding `inline_audio_error` (`mcp.audio` or
   `mcp.audio_too_large`) with a hint. A large render is never silently dropped or truncated.
3. **Previews are small.** `preview: true` on the engine's render commands writes one 160 kbps CBR
   MP3 (LAME, already linked by the engine) in place of the settings' outputs; `render.audition`
   previews by default. The sandbox, which links no LGPL code, writes a dithered 16-bit WAV beside
   its float render. Vorbis (BSD) could serve the sandbox later.
4. **`render.audition` is a listening render, not an edit.** A core MCP tool, an Action: a bar or
   beat range of the main master as heard (no normalization, limiting or trim), with an optional
   solo applied to the render's own copy of the session, so no version or undo step is made. Its
   file goes to `renders/auditions/<render id>` and is a render id like any other. `before`
   (a version, branch or render) makes one A/B file: A, `gap_s` of silence, B, with each part's
   range in seconds. Bars count in each side's own map, so A and B are the same bars.
5. **Results map bars and markers.** Every render file entry, and the audition, carries `bars:
   [{bar, time_s, meter?}]` and `markers: [{id, name, bar, beat, time_s}]` in seconds from the
   file's first sample, through tempo ramps and meter changes; a playrate envelope makes them
   approximate and says so.

## Consequences

- An audio-capable client hears a render in the same call that made it; others see three small
  fields. Clients that ignore audio blocks lose nothing.
- The engine's core MCP tool set grows to 39 (`render_audition`), within the 60,000-byte
  `tools/list` budget.
- MP3 adds encoder delay and padding, so preview times are close but not sample-exact; exact
  positions need `preview: false`.
- A/B with a render file has no bar map for A (a file has no session).
- `include_audio` is refused with `job: true` (a job's result is read later, by `job.get`, where
  the adapter does not attach audio); `render.dry-run` ignores it.

[ADR-0157](0157-creative-mcp-discovery.md) updates the dedicated Core count.
