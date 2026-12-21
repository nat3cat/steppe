# Architecture decision records

One numbered file per significant decision. Once an ADR is **Accepted**,
its decision changes only through a new ADR that amends or supersedes it;
the old one gets a dated note pointing to the new one (or is marked
**Superseded by ADR-NNNN**). Dated *Implementation*, *Clarifications* or
*Amendments* sections at the end record how a decision was carried out.
Frozen interfaces (library APIs, command schemas, the control protocol,
file formats, the bridge protocol) change only via an ADR.

Format: Status · Context · Decision · Consequences · Alternatives considered.

The earlier records refer to the phases of the original build plan and to
its requirements document (the "build prompt"): Phase 0 foundations, 1 core
libraries, 2 plugin sandbox and MCP, 3 stock plugins, 4 headless engine,
5 GUI, 6 skill and evaluation, 7 scripting ergonomics and a DSP language,
8 hardening and ports. Phases 0 to 5 are complete; `STATUS.md` has the
current state.

| # | Title | Status |
|---|---|---|
| [0001](0001-project-name-and-location.md) | Project name and where it is defined | Accepted |
| [0002](0002-repository-layout-and-namespacing.md) | Repository layout and namespacing | Accepted |
| [0003](0003-toolchain-and-dependencies.md) | Toolchain, dependency vendoring and license gate | Accepted |
| [0004](0004-audio-backend.md) | Audio backend strategy | Accepted |
| [0005](0005-gui-and-windowing.md) | GUI toolkit and windowing (XWayland) | Accepted |
| [0006](0006-embedded-scripting.md) | Embedded scripting language | Accepted |
| [0007](0007-command-bus-and-control-protocol.md) | Command bus, registry, control protocol and MCP | Accepted |
| [0008](0008-session-model-undo-branches.md) | Session model, stable IDs, undo and branches | Accepted |
| [0009](0009-text-formats.md) | Text formats: canonical JSON, versioning, merge patch | Accepted |
| [0010](0010-semantic-parameters.md) | Semantic parameters and value domains | Accepted |
| [0011](0011-stock-plugins-from-template.md) | Stock plugins built from the template | Accepted |
| [0012](0012-anticipative-processing.md) | Anticipative processing and the worker pool | Accepted |
| [0013](0013-plugin-isolation.md) | Plugin process isolation | Accepted |
| [0014](0014-recording-and-live-nodes.md) | Recording, input monitoring and the live region | Accepted |
| [0015](0015-loop-and-punch.md) | Transport loop, punch, and loop recording into takes | Accepted |
| [0016](0016-midi-input.md) | MIDI input — monitoring and recording | Accepted |
| [0017](0017-vst3-hosting.md) | VST3 hosting | Accepted |
| [0018](0018-sidechain-inputs.md) | Sidechain inputs | Accepted |
| [0019](0019-console9-strips.md) | Typed strips with Console 9 summing | Accepted |
| [0020](0020-auxiliary-channels.md) | Auxiliary channels and plug-in pins | Accepted |
| [0021](0021-multi-out-instruments.md) | Multi-output plug-ins | Accepted |
| [0022](0022-strip-polarity-and-mono.md) | Strip polarity and mono | Accepted |
| [0023](0023-background-worker-participation.md) | Background worker participation and parking | Accepted |
| [0024](0024-live-multiprocessing.md) | Live callback multiprocessing | Accepted |
| [0025](0025-floating-point-environment.md) | Engine floating-point environment and first touch | Accepted |
| [0026](0026-background-thread-scheduling.md) | Background audio thread scheduling | Accepted |
| [0027](0027-midi-learn.md) | MIDI learn: controllers drive parameters and actions | Accepted |
| [0028](0028-renderer-wakeups.md) | Renderer deadlines and event-driven wakes | Accepted |
| [0029](0029-shared-main-thread-wake.md) | Shared main-thread notification relay | Accepted |
| [0030](0030-main-thread-scheduling.md) | Main-thread service notifications and deadlines | Accepted |
| [0031](0031-bridge-parent-notifications.md) | Bridge-to-parent notifications and idle audio parking | Accepted |
| [0032](0032-dsp-scripting.md) | DSP scripting: a checked C++ subset, a JIT player and exports | Accepted |
| [0033](0033-daw-and-plugin-licensing.md) | DAW and plugin licensing | Accepted |
| [0034](0034-port-toolchains-and-ci.md) | Port toolchains and on-demand CI | Accepted |
| [0035](0035-headless-platform-layer.md) | Platform mechanisms for the headless core | Accepted |
| [0036](0036-native-plugin-hosting.md) | Native plugin hosting and supervised scanning | Accepted |
| [0037](0037-native-plugin-bridge.md) | Native out-of-process plugin bridge | Accepted |
| [0038](0038-native-device-audio.md) | Native device audio through PortAudio | Accepted |
| [0039](0039-native-gui.md) | Native DAW windowing and agent panel | Accepted |
| [0040](0040-native-plugin-editors.md) | Native plugin editors | Accepted |
| [0041](0041-cocoa-editor-ordering.md) | Cocoa bridged editor ordering | Accepted |
| [0042](0042-native-midi-input.md) | Native MIDI input | Accepted |
| [0043](0043-no-built-in-agent.md) | No built-in agent panel | Accepted |
| [0044](0044-windows-utf8-code-page.md) | Windows processes use the UTF-8 code page | Accepted |
| [0045](0045-master-playrate.md) | Master playrate in device-time graphs | Accepted |
| [0046](0046-live-scalar-playrate.md) | Live scalar playrate controls | Accepted |
| [0047](0047-stock-plugins-as-scripts.md) | Stock plugins written as DSP scripts | Accepted |
| [0048](0048-packaging-and-distribution.md) | Packaging and distribution | Accepted |
| [0049](0049-isolated-linux-package-runtimes.md) | Isolated C++ runtimes in Linux packages | Accepted |
| [0050](0050-audio-device-preferences.md) | Audio device preferences and per-client graph requests | Accepted |
| [0051](0051-read-ahead-latency-compensation.md) | Latency compensation by read-ahead | Accepted |
| [0052](0052-track-groups-and-vcas.md) | Track edit groups and VCA control strips | Accepted |
| [0053](0053-audio-warp.md) | Audio warp, transient editing and prepared sources | Accepted |
| [0054](0054-track-freeze.md) | Whole-chain channel freeze | Accepted |
| [0055](0055-render-settings-and-dialog.md) | Render settings, presets and the render dialog | Accepted |
| [0056](0056-master-hardware-outputs.md) | Masters play to hardware outputs; a mix renders several masters | Accepted |
| [0057](0057-master-recording.md) | Masters record their output and play their own items | Accepted |
| [0058](0058-strip-and-send-learn.md) | MIDI learn on strips' and sends' own controls | Accepted |
| [0059](0059-renamed-to-steppe.md) | The DAW is renamed Steppe | Accepted |
| [0060](0060-mix-value-edits.md) | Mix-value edits update the running plan | Accepted |
| [0061](0061-automation-write-holds.md) | Automation writing holds the hand's level and pan | Accepted |
| [0062](0062-modular-racks.md) | Modular racks | Accepted |
| [0063](0063-command-warnings.md) | Context warnings reach successful command replies | Accepted |
| [0064](0064-rack-latency.md) | Bounded rack latency reaches PDC | Accepted |
| [0065](0065-independent-record-inputs.md) | A rack's channel keeps its MIDI input beside its audio | Accepted |
| [0066](0066-pan-modes-and-laws.md) | Pan modes, selectable pan laws and unity Console 9 staging | Accepted |
| [0067](0067-midi-sends.md) | MIDI sends between channels and rack note modules | Accepted |
| [0068](0068-plugin-midi-output.md) | Plug-in note and MIDI output | Accepted |
| [0069](0069-native-midi-output.md) | Hardware MIDI output device layer | Accepted |
| [0070](0070-timecode-and-sync.md) | Timecode and sync: MIDI clock, MTC, LTC and the chase tracker | Accepted |
| [0071](0071-external-sync.md) | External sync input, LTC output and the project timecode | Accepted |
| [0072](0072-hardware-midi-routing.md) | Hardware MIDI routes, port preferences and causal alignment | Proposed |
| [0073](0073-midi-clock-output.md) | MIDI clock, Song Position and MTC output | Accepted |
| [0074](0074-single-track-input.md) | One hardware audio, MIDI or rack input per track | Accepted |
| [0075](0075-rack-sends.md) | A rack's Out modules send to busses and masters | Accepted |
| [0076](0076-saved-branches.md) | Project files keep branches and their unmerged steps | Accepted |
| [0077](0077-mcp-core-tool-catalogue.md) | A bounded MCP core tool catalogue | Accepted |
| [0078](0078-unsaved-recovery.md) | Unsaved projects autosave and come back after a crash | Accepted |
| [0079](0079-registry-index-exposure.md) | Exposure metadata in the registry index | Accepted |
| [0080](0080-midi-recording-recovery.md) | MIDI takes survive a crash through a journal | Accepted |
| [0081](0081-live-bridged-plugins.md) | Bridged plug-ins run on live nodes, with a bounded wait | Accepted |
| [0082](0082-audio-media-durability.md) | Audio takes and published media survive a crash | Accepted |
| [0083](0083-local-crash-reports.md) | Local crash reports and external supervision | Accepted |
| [0084](0084-audio-thread-page-faults.md) | Audio threads take no page faults the app can prevent | Accepted |
| [0085](0085-live-helpers-park-while-bridged.md) | Live helpers park while a bridged call blocks | Accepted |
| [0086](0086-idle-hold-for-live-bridged-plugins.md) | The idle-latency request is held while a bridged plug-in plays live | Accepted |
| [0087](0087-control-boundary-budgets.md) | Bounded local control input and output | Accepted |
| [0088](0088-lost-bridged-output-ends-held-notes.md) | A bridged block's lost output ends the notes it held | Accepted |
| [0089](0089-endpoint-lock-ownership.md) | A server owns its control endpoint by holding its lock | Accepted |
| [0090](0090-offline-renders-and-bridged-plugins.md) | Offline renders wait for bridged plug-ins, and fail when one fails | Accepted |
| [0091](0091-supervisor-end-and-launcher-stop.md) | A supervisor that ends without saying so is the launcher's stop | Accepted |
| [0092](0092-patch-only-fx-edits.md) | Patch-only FX edits reach the running instances without a plan | Accepted |
| [0093](0093-wet-bypass-mute-solo-on-a-running-plan.md) | FX wet and bypass, strip mute and solo reach a running plan | Accepted |
| [0094](0094-file-audition-outside-the-project.md) | A file audition plays outside the project graph | Accepted |
| [0095](0095-context-track.md) | The context track: sections, key and chords on the timeline | Accepted |
| [0096](0096-modulation.md) | Modulation: racks drive parameters through modulation routes | Accepted |
| [0097](0097-clip-launcher.md) | Clip launcher: scenes and clips beside the arrangement | Accepted |
| [0098](0098-clip-context.md) | Clips know the context | Accepted |
| [0099](0099-three-step-describe-index.md) | A three-step describe index | Accepted |
| [0100](0100-chord-tone-spelling.md) | Chord tones are spelled by their degree | Accepted |
| [0101](0101-bridged-start-lifecycle-deadline.md) | A bridged start in the callback fails at the lifecycle deadline | Accepted |
| [0102](0102-windows-live-wait-timer.md) | Windows live bridge waits end on a high-resolution timer | Accepted |
| [0103](0103-recording-over-an-item.md) | Recording over an item makes a take of it | Accepted |
| [0104](0104-mono-plugins.md) | Mono plug-ins meet the stereo pair in the host | Accepted |
| [0105](0105-audio-capable-agents.md) | Audio for audio-capable agents | Accepted |
| [0106](0106-selectable-console-summing.md) | Selectable console summing: any Airwindows encode with any decode, level-matched | Accepted |
| [0107](0107-unified-executor-lifecycle.md) | One executor lifecycle, typed executors, Engine state by thread | Accepted |
| [0108](0108-drumlin-acoustic-kit-replacement.md) | Drumlin becomes an acoustic drum kit, replaced in place | Accepted |
| [0109](0109-shared-stock-plugin-build.md) | Shared static build for stock plugins | Accepted |
| [0110](0110-shared-state-live-metadata-and-block-faders.md) | Shared command registries, copy-on-write drafts, unified live-edit classification and block faders | Accepted |
| [0111](0111-bounded-mix-midi-and-recording-publication.md) | Coherent mix controls, bounded MIDI ordering and streaming loop history | Accepted |
| [0112](0112-per-stage-process-fault-containment.md) | Contain processing failures at the plug-in stage | Accepted |
| [0113](0113-shared-player-and-script-reset.md) | Share the Script Player build and generate audio reset routines | Accepted |
| [0114](0114-callback-deadlines-device-timing-and-live-helpers.md) | Callback deadlines, device timing and adaptive live helpers | Accepted |
| [0115](0115-console9-unity-float-path.md) | Polynomial curves and double-precision dither for Console 9 Unity | Accepted |
| [0116](0116-device-transport-smoothing-and-gap-reprime.md) | Device transport smoothing, underrun recovery and monitoring | Accepted |
| [0117](0117-playrate-edit-agreement-and-converter-lookahead.md) | Playrate edit agreement, converter lookahead and continuity at unity | Accepted |
| [0118](0118-priming-launched-audio.md) | Prepare stretched launches before a change of trajectory | Accepted |
| [0119](0119-streaming-stretch.md) | Scheduling pitch-preserving playback across audio blocks | Accepted |
| [0120](0120-hybrid-cpu-scheduling.md) | Hybrid CPU scheduling for live audio | Accepted |
| [0121](0121-music-code.md) | Music code on the timeline | Accepted |
| [0122](0122-music-source-library.md) | A personal library of music programs | Accepted |
| [0123](0123-gesture-audition.md) | Draw automation and hear a draft in the mix | Accepted |
| [0124](0124-inside-a-note.md) | Listen inside a note | Accepted |
| [0125](0125-keeping-a-performance.md) | Keep a player's edits when the score changes | Accepted |
| [0126](0126-a-played-part.md) | Give a score a copy of a played MIDI part | Accepted |
| [0127](0127-controller-lanes.md) | Give the player a whole controller lane | Accepted |
| [0128](0128-portable-instruments.md) | Take the instrument to another song | Accepted |
| [0129](0129-instrument-revisions.md) | Reopen the instrument a player shaped | Accepted |
| [0130](0130-revise-a-playing-voice.md) | Revise one instrument on its track | Accepted |
| [0131](0131-ringing-modes.md) | Let a recording set a tuned body ringing | Accepted |
| [0132](0132-harmonic-bands.md) | Move a band across the harmonics of a note | Accepted |
| [0133](0133-playing-a-turn.md) | Let each strike turn a knob | Accepted |
| [0134](0134-travel.md) | A speed change starts here | Accepted |
| [0135](0135-revising-scores.md) | One change across a song | Accepted |
| [0136](0136-collect-instruments.md) | Take the band to another studio | Accepted |
| [0137](0137-recordings-in-another-studio.md) | A player keeps the same recording in every studio | Accepted |
| [0138](0138-refresh-recording.md) | Keep the recording an answer heard | Accepted |
| [0139](0139-instrument-words.md) | Let a player give names to the sounds of a note | Accepted |
| [0140](0140-trying-a-word.md) | Try a word on a written note before changing the score | Accepted |
| [0141](0141-words-in-the-roll.md) | Play a word on piano-roll notes | Accepted |
| [0142](0142-hear-the-selection.md) | Hear a piano-roll selection on its track | Accepted |
| [0143](0143-wrap.md) | Find a point inside a repeating motion | Accepted |
| [0144](0144-installed-player.md) | Play the instrument in an installed studio | Accepted |
| [0145](0145-changing-a-stage.md) | Change one oscillator or filter from inside a note | Accepted |
| [0146](0146-play-a-cycle.md) | Play a handful of harmonics from a recording | Accepted |
| [0147](0147-draw-harmonics.md) | Shape a harmonic sound by ear | Accepted |
| [0148](0148-finger-pressure.md) | Play a melody without striking another key | Accepted |
| [0149](0149-shared-numerical-kernels.md) | Write each numerical formula once per side of the export boundary | Accepted |
| [0150](0150-music-buffers.md) | Compute with arrays of numbers in a score and hear them | Accepted |
| [0151](0151-prepared-fft-for-scripts.md) | Give DSP scripts a prepared Fourier transform with its own work storage | Accepted |
| [0152](0152-music-components.md) | Write a small processor once and use it in music code | Accepted |
| [0153](0153-music-voice-fingerprint.md) | Name a music voice apart from the script that plays it | Accepted |
| [0154](0154-music-profile-writes.md) | Preserve the execution profile of an editable music take | Accepted |
| [0155](0155-scratch-buffer-reset.md) | Let generated delay memory skip the reset clear | Accepted |
| [0156](0156-linked-rack-captures.md) | Keep a rack capture linked to its rack, refreshed only on request | Accepted |
| [0157](0157-creative-mcp-discovery.md) | Make creative tools discoverable in Core | Accepted |
| [0158](0158-appearance.md) | Switch the whole workspace between four designs | Accepted |
| [0159](0159-transport-position.md) | Keep transport placement independent of the workspace design | Accepted |
| [0160](0160-transport-display.md) | Group the transport readouts in one central display | Accepted |
| [0161](0161-buss-groups.md) | Show the same buss hierarchy in the track panel and mixer | Accepted |
