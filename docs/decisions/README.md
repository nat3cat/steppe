# Decisions

Each page says what was decided, why, and what else was considered. Read one before you change what it
describes: the code shows how something works, not which other way was tried.

**Write one** when a choice is hard to reverse, or when the next person would ask why. A page has a decision,
the reason if the decision does not show it, and the alternatives. Forty lines are enough. How the thing works
in detail belongs in a [spec](../specs), and what was measured in [benchmarks](../benchmarks.md).

**Keep it true.** When a decision changes, edit its page in the same commit. When it no longer matters,
delete the page and add its number under [Retired numbers](#retired-numbers), since code and history may
mention it. Numbers are never used again. `tools/docs-check` fails if a page is missing here.

## The program and how it is built

- [0003](0003-toolchain-and-dependencies.md) Vendored permissive dependencies, two licences, CI on request
- [0035](0035-headless-platform-layer.md) One small layer for what differs between systems
- [0048](0048-packaging-and-distribution.md) Unsigned downloads for one user, with everything they need
- [0083](0083-crash-reports.md) Crash reports stay on the user's computer

## Commands, scripts and data

- [0006](0006-embedded-scripting.md) Lua 5.4 for scripts that use commands
- [0007](0007-command-bus-and-control-protocol.md) One registry of commands for the interface, agents, scripts and tools
- [0008](0008-session-model-undo-branches.md) Immutable project versions, short ids, branches that replay
- [0009](0009-text-formats.md) Canonical JSON with a schema field, and merge patches
- [0078](0078-unsaved-recovery.md) Unsaved work comes back after a crash

## Playing audio

- [0004](0004-audio-backend.md) JACK on Linux, PortAudio elsewhere, and a dummy
- [0012](0012-anticipative-processing.md) Render ahead of the playhead on background threads
- [0024](0024-live-multiprocessing.md) The callback shares live work with helpers and never sleeps
- [0051](0051-read-ahead-latency-compensation.md) Latency is compensated by reading ahead
- [0060](0060-live-edits.md) Which edits reach a running plan without a new one
- [0107](0107-executors.md) One set of rules for every thread that plays
- [0162](0162-engine-behind-its-header.md) The engine is one-shot, behind its header, and made of classes by subject

## Recording, tempo and other machines

- [0014](0014-recording-and-live-nodes.md) Record off the audio thread, monitor in it, lose at most five seconds
- [0045](0045-master-playrate.md) The master playrate changes sources, not the mix
- [0068](0068-midi-routing.md) MIDI flows through a channel, between strips, and to and from devices
- [0070](0070-timecode-and-sync.md) Following and leading other machines
- [0094](0094-file-audition-outside-the-project.md) A file is previewed beside the project, not through it

## The mixer

- [0019](0019-console9-strips.md) Channels, busses and masters, with an analogue-style sum built in
- [0020](0020-auxiliary-channels.md) Strips are stereo with extra channels beside them
- [0054](0054-freeze.md) Freezing replaces a channel's whole chain and keeps its timing
- [0055](0055-render-settings.md) Render settings belong to the project, the render folder does not
- [0056](0056-master-hardware-outputs.md) Masters choose their outputs, record what they play, and hold the print
- [0061](0061-automation-write-holds.md) While you write automation, you hear your hand

## Plug-ins

- [0010](0010-semantic-parameters.md) Parameters in physical units, one place that converts
- [0011](0011-stock-plugins-from-template.md) Stock plug-ins are DSP scripts, compiled together
- [0013](0013-plugin-isolation.md) Plug-ins can run in a process of their own
- [0017](0017-vst3-hosting.md) VST3 through the MIT SDK, behind the same interface as CLAP
- [0027](0027-midi-learn.md) Controllers move things through commands
- [0032](0032-dsp-scripting.md) DSP scripts are a checked part of C++, played by a plug-in
- [0081](0081-waiting-for-bridged-plugins.md) How long the engine waits for a plug-in in another process

## Racks, clips and harmony

- [0062](0062-modular-racks.md) Racks of modules inside the mixer
- [0095](0095-song-context.md) The song knows its sections, key and chords
- [0096](0096-modulation.md) Racks modulate anything through routes
- [0097](0097-clip-launcher.md) A clip launcher beside the arrangement
- [0098](0098-clip-context.md) Clips follow the song's harmony

## Music code

- [0121](0121-music-code.md) Music code on the timeline
- [0122](0122-music-source-library.md) A personal library of music programs
- [0123](0123-gesture-audition.md) Draw automation and hear a draft in the mix
- [0124](0124-inside-a-note.md) Listen inside a note
- [0125](0125-keeping-a-performance.md) Keep a player's edits when the score changes
- [0126](0126-a-played-part.md) Give a score a copy of a played MIDI part
- [0127](0127-controller-lanes.md) Give the player a whole controller lane
- [0128](0128-portable-instruments.md) Take the instrument to another song
- [0129](0129-instrument-revisions.md) Reopen the instrument a player shaped
- [0130](0130-revise-a-playing-voice.md) Revise one instrument on its track
- [0131](0131-ringing-modes.md) Let a recording set a tuned body ringing
- [0132](0132-harmonic-bands.md) Move a band across the harmonics of a note
- [0133](0133-playing-a-turn.md) Let each strike turn a knob
- [0134](0134-travel.md) A speed change starts here
- [0135](0135-revising-scores.md) One change across a song
- [0136](0136-collect-instruments.md) Take the band to another studio
- [0137](0137-recordings-in-another-studio.md) A player keeps the same recording in every studio
- [0138](0138-refresh-recording.md) Keep the recording an answer heard
- [0139](0139-instrument-words.md) Let a player give names to the sounds of a note
- [0140](0140-trying-a-word.md) Try a word on a written note before changing the score
- [0141](0141-words-in-the-roll.md) Play a word on piano-roll notes
- [0142](0142-hear-the-selection.md) Hear a piano-roll selection on its track
- [0143](0143-wrap.md) Find a point inside a repeating motion
- [0144](0144-installed-player.md) Play the instrument in an installed studio
- [0145](0145-changing-a-stage.md) Change one oscillator or filter from inside a note
- [0146](0146-play-a-cycle.md) Play a handful of harmonics from a recording
- [0147](0147-draw-harmonics.md) Shape a harmonic sound by ear
- [0148](0148-finger-pressure.md) Play a melody without striking another key
- [0149](0149-shared-numerical-kernels.md) Write each numerical formula once per side of the export boundary
- [0150](0150-music-buffers.md) Compute with arrays of numbers in a score and hear them
- [0151](0151-prepared-fft-for-scripts.md) Give DSP scripts a prepared Fourier transform with its own work storage
- [0152](0152-music-components.md) Write a small processor once and use it in music code
- [0153](0153-music-voice-fingerprint.md) Name a music voice apart from the script that plays it
- [0154](0154-music-profile-writes.md) Write a music take under a larger profile and keep that profile
- [0155](0155-scratch-buffer-reset.md) Let generated delay memory skip the reset clear
- [0156](0156-linked-rack-captures.md) Keep a rack capture linked to its rack, refreshed only on request
- [0157](0157-creative-mcp-discovery.md) Make creative tools discoverable in Core

## The interface

- [0005](0005-gui-and-windowing.md) Our own toolkit on SDL3 and OpenGL, native plug-in editors, no agent panel
- [0158](0158-workspace-designs.md) Four complete designs, one layout to learn

## Retired numbers

What these pages decided is now where the second column says.

| Number | Now in |
|---|---|
| 0001, 0059 | `cmake/Product.cmake` |
| 0002 | [ARCHITECTURE.md](../../ARCHITECTURE.md) |
| 0015, 0080, 0082, 0103 | [0014](0014-recording-and-live-nodes.md) |
| 0016, 0042, 0067, 0069, 0072 | [0068](0068-midi-routing.md) |
| 0018, 0021, 0104 | [0020](0020-auxiliary-channels.md) |
| 0022, 0052 | [session model](../specs/session-model.md) |
| 0023, 0025, 0026, 0028, 0084 | [0012](0012-anticipative-processing.md) |
| 0029, 0030, 0044 | [0035](0035-headless-platform-layer.md) |
| 0031, 0036, 0037, 0112 | [0013](0013-plugin-isolation.md) |
| 0033, 0034 | [0003](0003-toolchain-and-dependencies.md) |
| 0038, 0050 | [0004](0004-audio-backend.md) |
| 0039, 0040, 0041, 0043 | [0005](0005-gui-and-windowing.md) |
| 0046, 0117, 0118, 0119 | [0045](0045-master-playrate.md) |
| 0047, 0109, 0113 | [0011](0011-stock-plugins-from-template.md) |
| 0049 | [0048](0048-packaging-and-distribution.md) |
| 0053 | [playrate](../specs/playrate.md) |
| 0116 | [realtime](../specs/realtime.md) |
| 0057 | [0056](0056-master-hardware-outputs.md) |
| 0058 | [0027](0027-midi-learn.md) |
| 0063, 0077, 0079, 0087, 0089, 0099 | [0007](0007-command-bus-and-control-protocol.md) |
| 0064, 0065, 0074, 0075, 0161 | [0062](0062-modular-racks.md) |
| 0066, 0106, 0115 | [0019](0019-console9-strips.md) |
| 0071, 0073 | [0070](0070-timecode-and-sync.md) |
| 0076 | [0008](0008-session-model-undo-branches.md) |
| 0085, 0114, 0120 | [0024](0024-live-multiprocessing.md) |
| 0086, 0088, 0090, 0101, 0102 | [0081](0081-waiting-for-bridged-plugins.md) |
| 0091 | [0083](0083-crash-reports.md) |
| 0092, 0093, 0110, 0111 | [0060](0060-live-edits.md) |
| 0100 | [0095](0095-song-context.md) |
| 0105 | [command bus](../specs/command-bus.md) |
| 0108 | [Drumlin](../specs/drumlin.md) |
| 0159, 0160 | [0158](0158-workspace-designs.md) |
