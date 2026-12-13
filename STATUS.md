# Status

Updated 2026-12-09. A concise picture of the present: what works, active
limits, and open items. Keep this file short and current—history lives in git
and detailed contracts live in `docs/specs/` and `docs/decisions/`.

## Platform & CI

Steppe **0.7.3** builds and passes automated tests on **Linux** (x86_64,
JACK/PipeWire, X11/XWayland), **macOS** (Apple Silicon, CoreAudio/CoreMIDI,
Cocoa/OpenGL; Metal for stock plugin editors and headless DSP preview), and
**Windows** (x86_64, Windows 10 1903+, UTF-8 process code page,
WASAPI/ASIO/WinMM, Win32).

- Full local Linux CI (`tools/ci/run-all.sh`: license, format, `dev`, `release`,
  `gcc`, `asan`, `tsan`, `rtsan`) and on-demand native CI (`build.yml`: Linux,
  macOS arm64, Windows clang-cl, including stock CLAP validation and editor
  embedding probes) pass on `main`. In local CI, `release` runs with
  `SUPPLE_TESTS_FULL=1` (all standalone `plugin.export.source` builds, extended
  clip-rate combinations, and full seeded engine sets); everyday presets and
  native CI run the representative subsets.
- `feat/drumlin-acoustic-kit` replaces Drumlin's drum machine with an acoustic
  stave kit under the same identifiers (ADR-0108, `docs/specs/drumlin.md`),
  including a procedural Weyl-sheet (overlap-add IFFT) and turbulent spectral
  continuum cymbal engine across all ten cymbals (hi-hat through accent bell);
  strokes too short for the sheet (closed hat, chick, the first half-open
  steps) play as band noise in time by a decay-time rule (`sheetMix`), with
  their struck partials as damped lines in the stroke's body; a remappable
  35-articulation MIDI map (`map_*` parameters and `MAP` editor tab) exposed
  via `CLAP_EXT_NOTE_NAME` and surfaced as live `note_names` in `fx.describe`
  and `plugin.describe` (in-process and bridged).
  Drumlin, `clap-host`, engine and sandbox checks pass locally in `dev`,
  `rtsan`, and `gcc` (with `sheet-check` and `cuts` green across
  44.1–192 kHz); full 6-preset local CI and native macOS/Windows CI remain
  due before merge.
- Distribution packages (`package.yml`, ADR-0048/0049) build and smoke-test
  relocatable Linux tarballs (hidden static C++ runtime), macOS arm64 DMG/zip
  (ad-hoc signed), and Windows per-user NSIS/zip. Packages are unsigned.
- Real audio/MIDI hardware trials, mixed-DPI desktop checks, and Finder/desktop
  launcher starts remain manual/opt-in checks rather than CI gates.

## What works

- **Licensing** (ADR-0033, ADR-0062): DAW code is GPL-3.0-or-later; `plugins/`,
  `modules/`, and plugin-linked libraries are MIT. Enforced by `license-check`.
- **Session, history & branching** (`docs/specs/session-model.md`, ADR-0008/0076):
  immutable versioned model (`supple.project/2.24`, migrates 1.x+), per-branch
  undo, object-level diff, merge by command replay with field-level conflicts,
  A/B branch renders, persistent unmerged branches in saves/autosaves, crash
  recovery of unsaved projects and recordings.
- **Command bus, Lua & MCP** (`docs/specs/command-bus.md`, ADR-0007): one typed,
  schema-checked command registry driving GUI, Lua scripting, JSON-RPC socket
  and MCP (live app or headless `steppe-engine`). Bundled `skill/` guides and
  generated command/notation/rack/DSP references. Audio-capable agents
  (ADR-0105): `include_audio` attaches renders as MCP audio content (direct
  and proxy), `render.audition` renders bars soloed or A/B without an edit,
  and render results map bars and markers to file seconds.
- **Engine & mixing** (`docs/specs/engine.md`): deterministic offline renders
  bit-identical to both real-time executors (in-callback and anticipative +
  worker pool + live multiprocessing) and through the bridge; PDC; Airwindows
  console summing (Console 9 by default; any of eight encodes × eight decodes,
  level-matched, ADR-0106); typed channel/buss/master strips up to
  128 channels; sidechains; track groups & VCAs (ADR-0052); track freeze
  (ADR-0054); take FX; automation (envelopes, automation items, touch/latch/
  write); mix/stem/region/A-B/queue rendering (WAV/RF64/FLAC/AIFF/MP3/Ogg).
- **Clip launcher & capture** (ADR-0097, `docs/specs/engine.md` §1.4.2, `docs/specs/gui.md`
  §4.15): scenes and clips in model, engine and GUI pane; quantized clip/scene
  launches with 5 ms crossfades and per-pass audio clip fades; take FX and
  modulation on clips; clip playback under master playrate including
  pitch-keeping stretch with take FX; live performance capture with bit-exact
  `as_heard` rendering and timeline commit (with scene sections and
  `launch.commit.stretched` warning where stretched audio is committed).
- **Context track & harmonic follow** (ADR-0095/0098/0100, `docs/specs/harmony.md`):
  key changes, chord row, lead-sheet text (`context.get`/`context.write`),
  context-aware note spelling in `midi.get`/MIDI editor/`rack.probe`, scale/chord
  MIDI ops, and live harmonic follow (`none`/`key`/`chords`) on launcher clips
  and timeline takes with sounding-note ghosts, degree editing and `take.bake`.
- **Modular racks & universal modulation** (ADR-0062/0064/0096, `docs/specs/rack.md`):
  per-track and standalone racks with stock DSP/MIDI/utility modules and hosted
  CLAP/VST3 plugin modules, rack window, and modulation routes from rack
  signals, LFOs, envelopes or audio sidechains to strip, send, take FX, clip FX
  and plugin parameters.
- **Sync & hardware MIDI** (ADR-0069/0070/0071/0072/0073, `docs/specs/sync.md`):
  project timecode; MIDI clock/SPP, MTC and LTC chase input and output;
  hardware MIDI input/output routing grid and MIDI learn.
- **Recording, editing, warp & playrate** (ADR-0045/0046/0053/0057/0080/0082/
  0103): crash-recoverable WAV/RF64 and journaled MIDI recording with input
  monitoring, loop/punch, takes, comping (`take.comp`), and master recording;
  non-destructive audio warp (v1 aligned bundles, Signalsmith stretch); master
  playrate 0.25×–4× with live scalar glide and tape or pitch-preserving modes.
- **Plugin hosting & bridge** (ADR-0013/0017/0018/0036/0037/0040): native CLAP
  and VST3 hosting, supervised scanner, out-of-process shared/dedicated bridge
  (Linux memfd/futex, macOS Mach/shm, Windows mapping/events), native editor
  embedding (X11/Win32; floating NSWindow on macOS bridge).
- **Stock plugins & DSP scripting** (ADR-0011/0032/0047/0109): 24 stock CLAP
  plugins built together in one shared static build (`plugins/stock/`), verified
  through the Python response harness (`plugins/stock/response/`), with
  physical-unit semantic parameters and JSON patches; built-in C++20-subset
  DSP JIT with crossfaded hot reload, `dsp_test`, `dsp_preview` (EGL/Metal/WGL),
  and `dsp_export` (CLAP binary or C++ source for CLAP/VST3/AU).
- **GUI & local crash diagnostics** (`docs/specs/gui.md`, `docs/specs/diagnostics.md`,
  ADR-0083/0091): arrange, clip launcher, mixer, piano roll + notation, rack
  window, routing matrix, history/branching, render/audio/sync dialogs, warm &
  ink dark/light themes; supervised local crash reports (including bridge
  self-capture), `crash.*` commands, GUI viewer, and per-build safe-load
  plugin isolation overrides.

## Known limits

### Engine, audio & sync
- **Hardware & OS validation**: PortAudio (CoreAudio/WASAPI/ASIO), CoreMIDI/WinMM
  (including clock/MTC output and hot-plug Refresh), macOS CoreAudio workgroup
  join, and mixed-DPI editor scaling pass hermetic/fake-device CI but remain
  untested on physical macOS/Windows hardware. No direct PipeWire/ALSA backend.
  WinMM cannot distinguish two identical MIDI devices until Windows MIDI
  Services ships.
- **Anticipative capacity, RT priority & bridge**: REAPER sustains ~10% more
  tracks than Steppe in B2 (anticipative renderer is the bottleneck). On Linux,
  real-time background threads require `RLIMIT_RTPRIO` ≥ 1, unlimited
  `RLIMIT_RTTIME`, and at least two free CPUs (otherwise they run at normal
  priority with a warning). Bridged plugins isolate ordinary crashes, not
  hostile plugins with the user's privileges; on live-monitored tracks they pay
  one IPC round-trip per block (no pipelined bridge mode) and macOS bridges do
  not join the device workgroup.
- **Playrate & launcher edges**:
  - Under a pitch-keeping playrate, `launch.commit` warns `launch.commit.stretched`
    because committed items do not share the live stretch converters' phase
    (use `render.mix {performance: "captured", as_heard: true}` for bit-exact
    replay). Other playrate commits can differ within 128 song samples of
    capture edges or per-period wrap switches.
  - A compiled trajectory change under pitch-keeping playrate primes the new
    stretch reading in the switch block (45 primes at 48 kHz per active audio
    track), which can overrun a small device block in in-callback or live mode.
  - A launch boundary inside a new epoch's first render block is given up at
    once; a loop change on a normal-rate plan has no exact frame for a
    taken-back launch.
  - Non-unity playrate refuses audio/MIDI recording; live scalar playrate moves
    become audible after ~350–400 ms (render horizon + lookahead + 150 ms glide).
- **Sync**: Following an external sync source runs the whole graph in the
  callback (no render-ahead) and stops on reverse playback; recorded takes
  drift by the chase rate's distance from 1. Hardware MIDI output lead adds
  latency to all audio when a MIDI port is slower than audio (capped at 1 s).
- **Racks & modulation**: Racks do not follow a track's playrate map; rack
  cables modulate CLAP plugins only (first voice, up to 16 per plugin);
  parallel paths inside a rack are not latency-aligned. Modulation eligibility
  and project-open parameter checks inspect a plugin's default state rather
  than its loaded state.
- **Other engine & session limits**:
  - `record.mode: output` is accepted in schema but refused at record start
    (`record.output_unsupported`). Recording recovery syncs at a 5 s journal
    cadence (ADR-0082; Windows has no POSIX parent-directory durability); loop
    recording across a loop-range change is not handled. On Windows, a save
    blocked by another program holding a file retries for ~1 s.
  - Saved branches keep `main`'s undo history only with `project.save
    {history: true}` (ADR-0076).
  - Mono main ports are hosted on the stereo pair (ADR-0104); main ports wider
    than stereo, or an effect without a main output, pass audio through with an
    `engine.layout` plan warning (not yet shown in the GUI). With no audio
    device running, plugins that apply editor edits only inside `process()`
    (such as LSP) lose them on editor close. A master's hardware output carries
    its main stereo pair only. MIDI learn has no OSC.
  - Pan automation does nothing in dual mode; projects predating ADR-0066 play
    louder with no automatic migration.
  - Audio warp v1 supports aligned bundles, linear slopes and non-looped items
    only. FX containers are not implemented; `fx.copy` does not copy envelopes
    or key routes; take FX cannot be keyed. Plugins with process-wide state are
    non-deterministic unless isolated (`isolation: "dedicated"`). MP3 encodes
    serialize on LAME's tables; AIFF/Ogg Vorbis are render-only (no import).
    Audition MP3 previews carry encoder delay (bar times are exact only with
    `preview: false`); the sandbox preview is a 16-bit WAV (no LGPL encoder);
    bar times under a playrate envelope are approximate.
    Only level/pan/wet/bypass/mute/solo/patch-only edits skip full plan
    compilation.

### GUI, plugins & diagnostics
- **GUI**: Plan compilation, media decode and some file/Lua ops still run on
  the UI thread. Third-party plugin factory preset lists (CLAP preset
  discovery, VST3 programs) are not yet shown in the preset menu. Plugins that
  mutate state silently without host notification capture live state on project,
  project-template, FX-chain, track-template, plugin-preset and rack-preset
  saves (no undo step or dirty mark).
  FX/routing utility window stacking on Hyprland/Cocoa/Windows needs manual
  desktop checks.
- **Plugins & DSP scripts**: Scripts require JIT executable memory (no RT-safe
  interpreter fallback), cap `prepare()` buffers at 1 GiB per instance, and
  source exports do not package external audio files or retain the JIT loop
  budget. Yarrow has no linear-phase mode; Lichen readouts refresh at 100 ms.
  A project saved with an edited instance of the former Drumlin drum machine
  opens with that instance silent (its saved `padN.*` patch is rejected);
  remove it and add Drumlin again (ADR-0108).
- **Crash diagnostics**: Rack modules are not announced in the execution table;
  VST3 and bridged instances carry no host-side `build` ID. Offline symbol
  resolver (`resolve-crash`) is not yet packaged, and release-symbol archiving,
  diagnostics-only hang detection, and signed macOS Mach capture remain open.

## Open items & potential next steps

- **Performance**: Profile the 64-frame worst case; add pipelined bridge mode;
  close the ~10% anticipative-renderer capacity gap vs. REAPER (B2).
- **GUI polish**: Replace remaining raw engine error/status strings in the GUI
  with plain UI wording; manual Hyprland/Cocoa/Windows stacking & mixed-DPI
  checks.
- **Media & scripting**: Disk-backed media cache (currently memory-backed);
  Lua script library path and hot reload.
- **Platform & release**: Physical audio/MIDI hardware trials on macOS and
  Windows; package `resolve-crash` and release-symbol archives; add ASan leg to
  native CI; speed up `plugin.export.source` on Windows.
- **Tracked minor items**: dropping retired `padN.*` keys when a project with
  the former Drumlin opens (ADR-0108); `file.*` and `audio.*` command families; X11 plugin
  embedding probe flake; "accept newer minors" for preferences; command error
  declarations audit; `began_mid_run` post-capture crossfade edge case and
  `began_in_note` pre-roll in launch sequence tests.
