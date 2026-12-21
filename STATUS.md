# Status

Updated 2026-12-21. Present capabilities, active limits, and open items for
Steppe **0.7.3**. History lives in git, and contracts live in `docs/specs/`
and `docs/decisions/`.

## Platform, CI & physical checks

Steppe **0.7.3** targets **Linux** (x86_64,
JACK/PipeWire, X11/XWayland), **macOS** (Apple Silicon, CoreAudio/CoreMIDI,
Cocoa/OpenGL, plus Metal for stock plug-in editors and headless DSP preview),
and **Windows** (x86_64, Windows 10 1903+, UTF-8 process code page,
WASAPI/ASIO/WinMM, Win32).

- MCP discovery, rack inspection and skill changes have targeted local Linux coverage.
  Native Linux, macOS and Windows CI are pending for these changes.
- The music-code branch passed native CI on
  [Linux](https://github.com/nat3cat/steppe/actions/runs/50044198021/job/154273962729)
  (640 checks) and
  [macOS arm64](https://github.com/nat3cat/steppe/actions/runs/50044198021/job/154273962532)
  (581) at `56ecf5a72`.
  [Windows clang-cl](https://github.com/nat3cat/steppe/actions/runs/50047836190/job/154286496791)
  passed 578 checks at `0f111a439` after adding missing test headers.
- All six local Linux presets, license and format checks, and a disconnected
  build from a fresh clone passed. Four GCC groups passed on rerun after
  freeing temporary space. A physical keyboard and audio-device trial remains open.
- Local CI covers license, format, `dev`, `release` (with `SUPPLE_TESTS_FULL=1`
  running all standalone `plugin.export.source` builds, extended clip-rate
  sets, and full seeded engine sets), `gcc`, `asan`, `tsan`, and `rtsan`.
  Native CI runs representative subsets, direct `plugin.framework.*` checks,
  stock CLAP validation, and editor embedding probes. Linux and macOS use
  Clang precompiled headers with `ccache` on large targets.
- Distribution packages (`package.yml`, ADR-0048, ADR-0049) build and
  smoke-test unsigned relocatable Linux tarballs (hidden static C++ runtime),
  macOS arm64 DMG/zip (ad-hoc signed), and Windows per-user NSIS/zip.
- Physical hardware and desktop checks remain manual outside CI, covering
  Linux, macOS, and Windows audio and MIDI interfaces (including hardware B1
  and B2 capacity trials, CoreAudio workgroup join, and WinMM hot-plug
  refresh), mixed-DPI scaling, Hyprland/Cocoa/Windows utility window stacking,
  and Finder or desktop launcher starts.

## What works

- **Licensing** (ADR-0033, ADR-0062). DAW code is GPL-3.0-or-later, and
  `plugins/`, `modules/`, and plugin-linked libraries are MIT, enforced by
  `license-check`.
- **Session, history & branching** (`docs/specs/session-model.md`, ADR-0008,
  ADR-0076, ADR-0110). Immutable versioned model (`supple.project/2.29`,
  migrating 1.x+), copy-on-write session drafts, sparse saved history,
  per-branch undo, diff, merge by command replay with field-level conflicts,
  A/B branch renders, persistent unmerged branches, and crash recovery of
  unsaved projects and recordings.
- **Music code** ([spec](docs/specs/music-code.md), ADR-0121 to ADR-0153). The editor
  and MCP compile Lua scores to stereo audio or editable MIDI, audition a
  phrase or an isolated event, and keep the program on a take. Piano-roll
  notation becomes a list of notes that a score can reshape and play.
  Try the words of **Pane** on the Music keyboard and hold a key for
  up to eight seconds before release. Write `D4:q(oh)` in a
  phrase and carry the instrument's knob turns into the piano roll.
  Try a word on a written note. The editor and `music.preview` check
  exactly which notes would change, including chords and copied bars.
  Apply the change to the draft or keep listening.
  `music.list` finds related scores, adjusted controls and stale copies
  of a MIDI part or recording across the arrangement. `music.revise` checks and
  updates chosen scores and drawings in one undo step. **Music scores**
  finds a passage at the playhead, sets a control across sections or
  updates answers to an edited MIDI part or a new recording from the
  arrangement. New takes of the same kind keep their effects and
  automation. [The Landing](docs/demos/the-landing/) follows a new vocal
  take with sampled echoes, a reed, edited MIDI and a volume curve.
  The session carries all six voices and one step of undo history.
  A score can read the notes, controller changes and pedal timing of a
  MIDI item alongside a recording. A saved answer keeps its own copy.
  Programs can write pedals, controller ramps and MIDI expression.
  A new take can keep piano-roll edits and overdubs and return individual
  controller lanes to the code. The reference voice follows sustain. Check
  the result in the mix and resolve any conflicting notes before writing.
  `music.write {rack}` writes notes for a rack's Notes module, on the
  channel it plays or a new channel routed into it in one undo step, so a
  rack preset plays as an instrument ([spec](docs/specs/music-rack-destination.md)).
  Right-click a note or call `music.trace` to follow a strike from its
  source to the output. Click the time ruler to see a few cycles at
  the same instant on every row. **Wires** follows a signal to its
  inputs, its knobs and every place it goes. Compare taps, bypass a filter or mute
  one input to a sum. **Try wave…** and **Try filter…** play the same strike with
  a different oscillator or filter and redraw the signal path. See which
  instruments share it before keeping the edit in the draft. On a
  **Harmonics** row, draw the levels and hear the whole note. A command
  client can do this with `music.preview` and `swap`. A source patch can
  revise one or more expressions and keep tuned controls. Ctrl+drag a
  digit in the editor to tune it and hear the selected note again.
  [A House on the Water](docs/demos/house-on-the-water/) builds a complete
  example session with both a mix and a one-program arrangement.
  [Porcelain](docs/demos/porcelain/) pairs a MIDI performance and a recording
  in two takes on the same 64 notes. Both sessions reopen, regenerate and
  render under test in a second engine with an empty library. Named voices
  become Script Player instruments with keyboard and piano-roll control,
  on a new channel or as a plugin module in a rack
  ([spec](docs/specs/music-rack-instrument.md); the rack window has no
  install action yet).
  The app includes the player in its private runtime (ADR-0144).
  A portable `.instrument` file holds one independent voice, its knob
  settings and any recording it reads. Drop one on the main window or
  choose **File → Open instrument…** to play the keys. Writing a take from the file
  brings the recording into the project. **File → Project instruments…**
  checks what travels, including whole recordings. `music.collect` carries
  original instruments with the project. `music.bring` installs them for
  all branches, including frozen players, without editing the song.
  `project.collect` checks a whole project across branch heads (instruments,
  rack module sources, DSP scripts, media, other plug-ins), writes only the
  approved copies and lists whatever cannot travel in the folder.
  `project.media.collect` copies the current branch's recordings from outside the
  folder into its media folder and relinks them in one undoable step. The originals
  and other branches are not changed.
  Open a generated instrument
  with its current settings through **Code…** in the FX window or MCP.
  Revise that instance in place with undo, preserving the track's MIDI,
  mix and connected controls. Other instances keep their sound. A new
  score can borrow the installed sample independently of that player.
  Set how touch changes tone and level, then try a key without a phrase.
  Voices can respond to a change in finger pressure while a key is
  held. Try a steady pressure with `music.preview` or `music.trace`.
  Shape one key in **Lanes → Finger pressure** or with the
  `poly_pressure` operations in `midi.edit`. In
  [Nobody Moves](docs/demos/nobody-moves/), hold seven keys and
  trade their pressure curves to hear two different tunes.
  A voice can use stereo signals, pads with
  individual slices and tails, or grains with independent starting times.
  `travel` follows a moving speed through a bend, stop or reversal.
  `wrap` can loop a read or repeat a gesture while the key stays down.
  [The Skater](docs/demos/house-on-the-water/skater.md) bows one piano
  string across a duet, as a written score and a MIDI performance.
  `cycle` measures a short sound as sine and cosine weights. Play them
  with `harmonics` on any key. The portable voice keeps the weights.
  Read each harmonic in `music.trace` and try new levels on the whole
  note. A checked patch can change several written weights together.
  A `music.check`, `music.preview` or `music.write` job can choose the `background` or
  `extended` profile for larger Lua, render and buffer budgets and, with
  `extended`, items of up to 300 s at up to 192 kHz. Revisions keep the saved
  profile (ADR-0154). Whole-score renders add notes in parallel in
  score order, bit for bit the single-thread result.
  [Numerical buffers](skill/guides/music-buffers.md) let scores build
  waveforms, edit spectra, convolve and resample recordings. Capture a
  strike with `buffer.render`, run a processor over the samples and place
  the results with `buffer.mix`. [Afterimage](docs/demos/afterimage/)
  builds a minute of music from 336 strikes this way. A voice
  that reads a buffer with `b:play(t)` renders offline. Other voices in
  the same score can still become playable instruments.
  `component [[...]]` declares a small per-sample processor in a
  straight-line C++ subset ([spec](docs/specs/music-components.md)) and
  uses it like any signal in a voice, with fresh state on every strike.
  `music.module` installs a checked processor as a polyphonic rack module.
  [Ripple Loom](docs/demos/ripple-loom/) plays a voice directly in a rack,
  then answers its captured MIDI and CV with a score. The editor also writes
  MIDI to a rack’s Notes module. [Grains](docs/demos/grains/) exercises
  cubic reads and streamed mixing and spectral synthesis against NumPy.
  [Threadwood](docs/demos/threadwood/) uses fractional delays for a plucked
  string and three open strings that ring in sympathy. The same
  [delay lines](docs/specs/music-delay.md) work in Lua signal expressions,
  processors over buffers and portable instruments.
  Previews and renders run it, portable voices carry it, and
  `music.instrument` writes it into the Script Player voice.
  `music.trace` shows it as a `component` stage with its named inputs,
  state, instruction count and cost. Press `C` on that stage in the
  editor to read the checked source. [Rainbell](docs/demos/rainbell/)
  uses the energy in a struck bell to bend its pitch.
  [A Show of Hands](docs/demos/show-of-hands/) makes a band from a clap.
  Change the clap and fifteen scores can take on its sound in one edit.
  A recording or key strike can excite a resonator with moving pitch and
  damping. **Lintel** sets strings ringing in the project's chords.
  **Mouth** sings the hook from *Glasshouse* with three moving bands
  of harmonics. Hold a key to change the vowel. Each strike can turn
  up to eight knobs by different amounts. The signal path shows the sum.
  A piano-roll copy keeps the turns with each note, including unisons.
  Drag their points below the roll, type an offset or edit them through
  `midi.edit`. `midi.words` reads a player's vocabulary for an item or clip.
  A word edit can retain the player's extra turns. Matching layers can
  each play the same turn. `midi.preview` hears a selection on that
  track with its current turns or a proposed word. `from` and `to`
  isolate a passage in item or clip beats, including the middle
  of a long note with its preceding pressure and effects. In the roll,
  drag across the bar numbers to hear a passage or press `A` to hear
  the selection through any instrument. **Try a word…** in
  the roll compares both sounds and the knob amounts before Apply.
  Voice revisions protect the knobs the notes use.
  A bound recording supplies samples, levels, attacks, spectral peaks and
  pitch estimates. Scores can report their measurements in the editor and MCP.
  The personal library saves a whole program or lends its functions to a new score.
  Right-click a volume, pan or width lane to draw editable automation
  with code. The window and MCP can preview a proposed drawing or take in
  the actual mix without changing media or history. A hand edit protects
  the drawing from regeneration.
- **Command bus, Lua & MCP** (`docs/specs/command-bus.md`, ADR-0007, ADR-0105,
  ADR-0110, ADR-0157). One shared immutable typed command registry drives GUI, Lua,
  JSON-RPC socket, and MCP (live app or headless `steppe-engine`) with
  single-decode dispatch, bundled `skill/` guides, generated references,
  `include_audio` attachments, `render.audition`, and bar or marker time maps.
  The 52 default engine tools include Music Code, modular patching and DSP
  checks. `session_describe` identifies racks and editable scores. `rack_add`
  creates a rack and `rack_get` traces wiring and feedback groups. The optional
  skill maps session objects and signal paths to focused language references.
  Complete Music Code scores and portable examples have a separate index.
  Agents can find plug-ins by feature and try a patch on a temporary
  instance with `plugin.describe` before adding it to the project.
- **Engine, mixing & real-time execution** (`docs/specs/engine.md`, ADR-0019,
  ADR-0052, ADR-0054, ADR-0106, ADR-0110, ADR-0111, ADR-0114, ADR-0115,
  ADR-0116, ADR-0120). Deterministic offline renders match both real-time executors and
  the bridge. Includes PDC, Console 9 and EveryConsole summing, typed
  channel, buss, and master strips up to 128
  channels, sidechains, groups and VCAs, track freeze, take FX, automation,
  and mix, stem, region, A/B, and queue rendering (WAV, RF64, FLAC, AIFF, MP3,
  Ogg). `Engine::tryLiveEdit` keeps the running plan for metadata-only,
  mix-value, patch-only FX, and scalar playrate edits. Mix-value edits publish
  coherently across four banks with generation-tracked hold releases. Host,
  graph, and device MIDI paths share one allocation-free stable time sort with
  per-port validation and drop counters. The device callback reports load
  (`engine.status.deadline`), rejects oversize blocks, and scrubs non-finite
  output. Render-ahead and sync follow device period and latency changes.
  Automatic multiprocessing adapts to graph cost and measured headroom, and
  Automatic hybrid CPU scheduling prefers performance cores for live audio on
  supported Linux and Windows hybrids and honors Core Audio workgroup width on
  macOS (`engine.status.cpu_placement`, with application and per-start
  opt-out).
  Monitoring stays live during pending seeks or pauses.
- **Clip launcher, warp & playrate** (`docs/specs/engine.md` §1.4.2, ADR-0045,
  ADR-0046, ADR-0053, ADR-0097, ADR-0117, ADR-0118, ADR-0119). Quantized
  scene and clip launches with 5 ms crossfades, per-pass fades, clip take FX,
  modulation, live capture, `as_heard` rendering, and timeline commit.
  Non-destructive audio warp (v1 aligned bundles, Signalsmith stretch) and
  master playrate from 0.25x to 4x in tape or streaming pitch-preserving mode.
  Both executors apply speed edits at the same frame. Streaming stretch
  spreads each hop over about 10 ms. The control thread primes predicted
  clip switches so a matching handoff needs no audio-thread priming.
- **Context track & harmonic follow** (`docs/specs/harmony.md`, ADR-0095,
  ADR-0098, ADR-0100). Key changes, chord row (including minor elevenths), lead-sheet text
  (`context.get`, `context.write`), context-aware note spelling, scale and
  chord MIDI ops, and live harmonic follow (`none`, `key`, `chords`) on
  launcher clips and timeline takes with ghosts, degree editing, and
  `take.bake`.
- **Modular racks & universal modulation** (`docs/specs/rack.md`, ADR-0062,
  ADR-0064, ADR-0096, ADR-0161). Per-track and standalone racks with stock DSP, MIDI,
  utility, and hosted CLAP/VST3 modules, rack window, and modulation from rack
  signals, LFOs, envelopes, or sidechains to strip, send, take FX, clip FX,
  and plug-in parameters. A Plugin module with `per_voice` plays each voice
  as its own CLAP note: pitch glides, pressure and per-note cables
  (`docs/specs/music-rack-voices.md`); its pressure inlet works by key
  without it.
  The [stock library](modules/README.md) covers 153 modules in 15 families
  and 26 rack patches. All oversampling is opt-in. The
  [recipes](docs/guides/rack-recipes.md) include a four-part score.
  `rack.capture {link: true}` keeps the printed take, MIDI notes or a port's
  audio/CV samples, linked (ADR-0156): `rack.capture.links` reports stale,
  edited or missing links and what plays or reads each take, and only an
  explicit `rack.capture.refresh` (refusing hand edits unless discarded) or
  `rack.capture.detach` changes one. The rack window offers
  Linked captures… for guarded refresh. A link fingerprints the routes into the
  rack but not the audio upstream of them.
- **Sync, recording & hardware MIDI** (`docs/specs/sync.md`, ADR-0069 to
  ADR-0073, ADR-0080, ADR-0082, ADR-0111). Project timecode, MIDI clock/SPP,
  MTC, and LTC chase I/O, hardware MIDI routing grid, and MIDI learn.
  Crash-recoverable WAV/RF64 and journaled MIDI recording with streaming
  loop-boundary history, input monitoring, loop/punch, takes, comping
  (`take.comp`), and master recording.
- **Plugin hosting, bridge & fault containment** (ADR-0013, ADR-0017, ADR-0018,
  ADR-0036, ADR-0037, ADR-0040, ADR-0081, ADR-0112). Native CLAP and VST3
  hosting, supervised scanner, out-of-process shared and dedicated bridges,
  and native editor embedding (X11, Win32, floating NSWindow on macOS bridge).
  Processing errors and non-finite outputs quarantine only the failing
  instance, keeping other tracks and shared bridge peers running. Failed or
  late bridged effects pass latency-compensated dry audio (ramping wet sound
  back on late recovery), failed instruments and auxiliary outputs stay silent,
  held notes release, and recovery uses `fx.restart`, replacement, or an
  isolation change.
- **Stock plugins & DSP scripting** (ADR-0011, ADR-0032, ADR-0047, ADR-0108,
  ADR-0109, ADR-0113). All 24 stock CLAP plug-ins and `Script Player` build in
  one shared static build (`plugins/stock/`), reusing host libraries where ABI
  and sanitizer flags match and shipping self-contained CLAP binaries with
  unique macOS Objective-C class prefixes. Drumlin is an acoustic stave kit
  under its existing identifiers with a procedural Weyl-sheet and spectral
  cymbal engine and a remappable 35-articulation `CLAP_EXT_NOTE_NAME` MIDI map
  exposed as live `note_names`. Compiler-analyzed audio reset routines restore
  mutable state and zero empty delay buffers without storing empty payloads.
  Generated per-slot music delay memory is not cleared on reset (lane ages
  hide it, ADR-0155); the classic music pool still clears up to 64 MiB.
  Built-in C++20-subset DSP JIT provides crossfaded hot reload, `dsp_test`,
  `dsp_preview` (EGL/Metal/WGL), and `dsp_export` (CLAP binary or standalone
  C++ source for CLAP, VST3, and AU, reusing unchanged framework objects
  across identity changes). A prepared [`Fft`](skill/guides/dsp-language.md#spectral-work-fft)
  gives scripts direct access to samples and complex bins. [Brickwall](plugins/suite/examples/brickwall.cpp)
  uses it to isolate a band or its strongest tone.
- **GUI & local crash diagnostics** (`docs/specs/gui.md`,
  `docs/specs/diagnostics.md`, ADR-0083, ADR-0091). Arrange, clip launcher,
  mixer, piano roll and notation, rack window, routing matrix, history and
  branching, render, audio and sync dialogs, the Slate, Linen, Ion and Ochre
  workspace designs with grouped transport readouts, a project section
  that grows to the track column width and a shared top or bottom setting
  (ADR-0158, ADR-0159), buss grouping and folding with shared
  track order and numbering (ADR-0160), shared callback load readouts and live
  plug-in failure indicators with restart controls across mixer, FX, and
  racks, supervised local crash reports
  (including bridge self-capture), `crash.*` commands, GUI viewer, and
  per-build safe-load plug-in overrides.

## Known limits

### Engine, audio & sync

- **Music code.** Offline scores have a fixed render budget. Drafts live in
  the editor until written or saved separately. Live tracks depend on Script Player and the
  generated library script. A copied MIDI part cannot carry every per-note
  gain, articulation, pan and fine-tuning choice in an audio score.
  Per-strike sample offsets require audio or a mapping to MIDI keys.
  Use a plug-in preset to keep internal modulation routes. A portable
  instrument includes its recording and must fit in 64 MiB. A component
  has no branches, loops or arrays, and a program may declare at most 16
  distinct components from 256 KiB of checked text. One delay can hold
  up to 2 s. A voice has 8 s across all lanes including stereo pairs.
  A component processing a buffer may use 16 s. Large live pools scale
  with the voice count and rate, subject to Script Player’s 1 GiB cap.

- **Paste and merge.** Replaying a versioned paste needs the retained
  clipboard version and its recorded bindings. If the version expired or
  the paste predates these bindings, undo the paste on the source branch
  and copy the items afresh on the destination.

- **Hardware & OS backends.** PortAudio (CoreAudio, WASAPI, ASIO), CoreMIDI
  and WinMM, macOS CoreAudio workgroup join, and mixed-DPI scaling pass
  hermetic and fake-device CI with physical hardware trials still open. There
  is no direct PipeWire or ALSA backend, and WinMM cannot distinguish two
  identical MIDI devices until Windows MIDI Services ships.
- **Hybrid scheduling** (ADR-0120). On one Linux Core Ultra 5 225F (6P+4E,
  no SMT) with a private PipeWire JACK test driver at 48 kHz, six live synths
  played repeated chords at 32 frames. Across two three-minute runs per
  setting, Automatic reduced callback p99 from 243 to 160 µs with no extra
  load. With six competing jobs, p99 went from 134 to 136 µs. At 48 live
  synths and 32 frames, the first callback exceeded its budget in every
  cold-start trial. Physical audio latency and performance on SMT hybrids,
  Apple Silicon and Windows hybrids remain unmeasured.
- **Capacity, RT priority, device changes & bridge.** On one Linux workstation
  with a private virtual JACK driver at 48 kHz and 64 frames, the Marram B1
  session ran 128 playback strips plus one monitored strip for five minutes
  without xruns, render-ahead misses or over-budget callbacks. Two five-minute
  runs at 132 playback strips had zero xruns and misses, with one over-budget
  callback between them. At 136 the renderer fell behind despite zero xruns.
  The B2 reference ran 128 strips clean for five minutes on the same setup.
  Physical audio-interface capacity remains unmeasured in this comparison.
  On Linux, real-time background threads require `RLIMIT_RTPRIO` at least 1,
  unlimited `RLIMIT_RTTIME`, and at least two free CPUs (otherwise they run at
  normal priority with a warning). In separate tests, some callbacks stalled
  during Linux memory compaction even with memory locking enabled.
  The ring buffers allocated at startup cover up to 192 kHz and 8192-frame
  blocks. If the device period outgrows them, audio keeps running and the
  engine warns that it needs a restart. Bridged plug-ins isolate ordinary
  crashes and provide no security sandbox against hostile code running with the
  user's privileges. On live-monitored tracks they pay one IPC round-trip per
  block with no pipelined bridge mode, and macOS bridges do not join the device
  workgroup.
- **Playrate, stretch & launcher edges.**
  - **Cold launch fallback.** An unpredicted stretched launch, relaunch, loop
    change, pending switch, unanchored launch, or prediction mismatch falls
    back to cold priming on the audio path (53 immediate prime calls at 48 kHz,
    plus up to 32 quanta of catch-up on a cold restart), which can overrun a
    small block on live or in-callback paths (ADR-0118, ADR-0119).
  - **Stretched commit & capture bounds.** Under a pitch-keeping playrate,
    `launch.commit` warns `launch.commit.stretched` because committed items do
    not share the live stretch converters' phase (use `render.mix` with
    `performance` set to `"captured"` and `as_heard` set to `true` for
    bit-exact replay). Captures with a failed plug-in cannot promise exact
    `as_heard` replay against a fresh offline pool. Other playrate commits can
    differ within 128 song samples of capture edges or per-period wrap
    switches. A launch boundary inside a new epoch's first render block is
    given up at once, and a loop change on a normal-rate plan has no exact
    frame for a taken-back launch.
  - **Scalar playrate response & recording.** Non-unity playrate refuses audio
    and MIDI recording. Live scalar playrate response time combines the active
    anticipative render horizon when enabled, converter-derived lookahead (zero
    frames on tape or MIDI-only plans, 3392 frames plus launch warm-up on
    48 kHz streaming stretch), and the 150 ms smoothing glide (ADR-0117,
    ADR-0119). A main-thread publication stall can postpone a scalar move by
    placing it past active reservations.
- **Transport smoothing & sync.** Unmonitored device outputs receive 3 ms
  raised-cosine cut smoothing, and outputs reached by monitored input remain
  unshaped so a channel carrying both live monitoring and playback can still
  click at a playback cut (ADR-0116). Following an external sync source runs
  the whole graph in the callback with no render-ahead and stops on reverse
  playback, and recorded takes drift by the chase rate's distance from 1.
  Hardware MIDI output lead adds latency to all audio when a MIDI port is
  slower than audio (capped at 1 s).
- **Racks & modulation.** Racks do not follow a track's playrate map. Rack
  cables modulate CLAP plug-ins only (first voice, up to 16 per plug-in), and
  parallel paths inside a rack are not latency-aligned. Modulation eligibility
  and project-open parameter checks inspect a plug-in's default state.
- **Other engine & session limits.**
  - Coherent four-bank mix publication can delay a mix edit by one block when
    publication races a reader (ADR-0111). Structural, timing, and
    multi-mechanism edits still compile a full replacement plan (ADR-0110).
  - Output recording (`record.mode` set to `output`) is accepted in schema and
    refused at record start (`record.output_unsupported`). Recording recovery
    syncs on a 5 s journal cadence (ADR-0082, with no POSIX parent-directory
    durability on Windows), loop recording across a loop-range change is
    unhandled, ring overflow beyond 4,096 unconsumed loop boundaries stops
    capture with `recording.loop_runs_full`, and sidecar recovery caps at
    256 MiB (ADR-0111). On Windows, a save blocked by another program holding a
    file retries for about 1 s.
  - Offline renders refuse new processing errors, skipped calls, or non-finite
    plug-in outputs (`engine.process_error`), report `engine.fx_failed` on lost
    bridges, and keep already-quarantined bypasses with warnings (ADR-0112).
  - Saved branches keep `main`'s undo history only when saving with `history`
    enabled (ADR-0076).
  - Mono main ports are hosted on the stereo pair (ADR-0104). Main ports wider
    than stereo, or an effect without a main output, pass audio through with an
    `engine.layout` plan warning (not yet shown in the GUI). With no audio
    device running, plug-ins that apply editor edits only inside `process()`
    (such as LSP) lose them on editor close. A master's hardware output carries
    its main stereo pair only. MIDI learn has no OSC.
  - Pan automation does nothing in dual mode, and projects predating ADR-0066
    play louder with no automatic migration.
  - Audio warp v1 supports aligned bundles, linear slopes, and non-looped items
    only. FX containers are unimplemented, `fx.copy` does not copy envelopes or
    key routes, and take FX cannot be keyed. Plug-ins with process-wide state
    are non-deterministic unless isolated in `dedicated` mode. MP3 encodes
    serialize on LAME's tables, and AIFF and Ogg Vorbis are render-only with no
    import. Audition MP3 previews carry encoder delay (bar times are exact only
    with `preview` disabled), the sandbox preview is a 16-bit WAV, and bar
    times under a playrate envelope are approximate.

### GUI, plugins & diagnostics

- **GUI.** Plan compilation, media decode, and some file or Lua operations
  still run on the UI thread. Third-party plug-in factory preset lists (CLAP
  preset discovery, VST3 programs) are not yet shown in the preset menu.
  Plug-ins that mutate state silently without host notification capture live
  state on project, template, chain, and preset saves with no undo step or
  dirty mark.
- **Plugins & DSP scripts.** Scripts require JIT executable memory with no
  RT-safe interpreter fallback, cap `prepare()` buffers at 1 GiB per instance,
  and retain a full-copy reset fallback when compiler reset analysis cannot
  prove mutability (including editable source exports, ADR-0113). Source
  exports do not package external audio files or retain the JIT loop budget.
  Yarrow has no linear-phase mode, and Lichen readouts refresh at 100 ms. A
  project saved with an edited instance of the former Drumlin drum machine
  opens with that instance silent because its saved `padN.*` patch is rejected,
  so remove it and add Drumlin again (ADR-0108).
- **Crash diagnostics.** Rack modules are not announced in the execution table,
  and VST3 and bridged instances carry no host-side `build` ID. Offline symbol
  resolver (`resolve-crash`) is not yet packaged, and release-symbol archiving,
  diagnostics-only hang detection, and signed macOS Mach capture remain open.

## Open items & potential next steps

- **Performance & audio.** Add pipelined bridge mode for live-monitored tracks.
- **GUI polish.** Check stacking and mixed DPI across physical monitors on
  Hyprland, Cocoa and Windows. Some error and status messages still use
  engine wording.
- **Media & scripting.** Add a disk-backed media cache (currently
  memory-backed), plus a Lua script library path and hot reload.
- **Platform & release.** Verify the new player install, MIDI playback and
  CLAP export in native macOS and Windows package CI before merge.
  Run physical audio and MIDI hardware trials across
  Linux (including hardware B1 and B2 capacity checks), macOS, and Windows,
  package `resolve-crash` and release-symbol archives, and add an ASan leg to
  native CI.
- **Tracked minor items.** Drop retired `padN.*` keys when a project with the
  former Drumlin opens (ADR-0108), add `file.*` and `audio.*` command families,
  investigate the X11 plug-in embedding probe flake, add "accept newer minors"
  for preferences, audit command error declarations, and address the
  `began_mid_run` post-capture crossfade edge case and `began_in_note` pre-roll
  in launch sequence tests.
