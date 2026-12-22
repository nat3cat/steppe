# The DAW GUI

The app, its toolkit and what surrounds the views. The views have specs of their
own: [arrange view, clip launcher, mixer and routing](gui-arrange.md), and the
[editors](gui-editors.md) for effects, MIDI, music code and racks. Decisions this
builds on:
ADR-0005 (SDL3 windows, GL3 + NanoVG, own retained toolkit, performance
gates), ADR-0039 (native windowing, scaling and keys), ADR-0007 (command bus), ADR-0008 (versions, branches, undo),
ADR-0019 (typed strips), ADR-0030 (main-thread notifications/deadlines),
[ADR-0158](../decisions/0158-workspace-designs.md) (workspace designs),
and `ARCHITECTURE.md` §3 (threads, event delivery) and §10.

Goal: a complete track can be produced in Steppe without falling back to
another DAW for core tasks. Performance gates (ADR-0005 §5): p95 frame
≤ 8 ms CPU at 1080p with a 64-track session in the arrange view at any zoom;
idle CPU ≈ 0; cold start to an interactive window < 300 ms; no UI work can
stall audio.

## 1. Process and threads

The GUI application is the engine process with a window: one binary
(`<slug>`, from `cmake/Product.cmake`; the headless engine stays
`<slug>-engine`). The UI thread **is** the model thread
(`ARCHITECTURE.md` §3): it runs the command bus, owns the session, services
CLAP main-thread callbacks and hosts plugin GUIs. Consequences:

- **Every change is a command.** Views dispatch typed commands with the GUI's
  origin (`cmd::Origin::gui()`) through the same dispatcher as MCP and Lua.
  The GUI has no private mutation path; a gesture that needs many edits is a
  `batch` (one undo step). Continuous gestures (fader drags, item drags) use
  the bus's coalescing (one version per gesture, intermediate previews as
  coalesced edits; see [gestures](gui-arrange.md#gestures)).
- **One owner.** `Application` (`daw/gui/app/application.h`) makes the engine,
  the windows and the dialogs in order and joins them; `main.cpp` reads the
  command line, and `frame_loop.cpp` runs the passes. A window gets what it
  shares: `UiCommands` (commands and the status line's `Notices`),
  `views::Selection`, and for settings a store. Tests make an `Application`
  too when what they check is the wiring.
- **The UI reads, never waits.** It renders from the current immutable
  session version (structural sharing makes holding a version cheap) and
  from telemetry rings (meters, playhead, scopes). Nothing in the UI calls
  into the audio thread or blocks on workers. Paint and the callbacks it
  asks (`checked`, `enabled`, `shown`, the actions' `context()`) only read:
  they never service the engine (`transport("get")`, `Engine::service`),
  since that runs plug-in timers, and an in-process editor drawing in one
  leaves another GL context current mid-frame. The playhead there is the
  engine's published `Engine::transport()`.
- **Long work leaves the thread.** Peak building, waveform decoding, plugin
  scanning, renders, analysis, file dialogs' I/O and Lua scripts run on
  workers and commit results as commands or post completion events. Budget:
  no synchronous task on the UI thread over 2 ms (`ARCHITECTURE.md` §3),
  measured (§9). As built: the browser's Rescan runs `plugin.scan
  {wait: false}` (every module in its own process, the catalogue
  installed when its job is done); the UI sidecar's coalesced writes go to a
  writer thread (exit and project switches write synchronously, after it);
  waveform lookups of media without a content hash read the file's size and
  mtime at most every two seconds and again on each new session version.
- **Event-driven loop.** `SDL_WaitEventTimeout` with the timeout set by the
  nearest deadline: app service (`engine.md`), local CLAP timers (also
  without editors), ModelLoop timers, pending notation compilation (300 ms),
  dirty render previews (40 ms by default), and armed UI sidecar checks.
  One parked `FdWatcher` borrows native waitables and watches the app relay, local plug-in descriptors and
  ModelLoop's wake source; readiness posts an SDL wake, dispatches on main, and
  stays out of the wait set until consumed/rearmed. Posted worker results also wake SDL.
  Signal shutdown wakes through ModelLoop's pipe even without any deadline.
  The 100 ms service and 10 ms control polls are removed: MIDI batches use the
  relay. Remote instances use only `setMainThreadWake` forwarding; the GUI
  does not poll a remote editor or its bridge descriptors. Playback frames
  run at 16 ms; transport counters refresh at 250 ms only while playing or
  recording, with stopped state/xrun/error changes refreshed on notifications.
  A `record.error` notification immediately shows the failed file and reason
  in the persistent status line, stating that written audio is kept; healthy
  recording targets and playback continue (ADR-0082).
  Visible moving/decaying meters have a 33 ms frame deadline, including their
  1.5 s peak hold; at rest the feed arms/rechecks one audio activity wake at
  its -60 dB display floor. Clip latches alone do not animate. Idle with no
  work or deadlines blocks indefinitely. The frame rate is the display's
  refresh rate divided by the smallest whole number that brings it to
  120 Hz or below (60 fps at 60 Hz, 72 at 144 Hz, 120 at 240 Hz; 60 Hz when
  SDL reports no rate). Only the window that last gained keyboard focus
  swaps with vsync, presenting frames at least `ui::minFrameInterval` (three
  quarters of the frame period) apart. The others swap without waiting, a
  frame period (`ui::frameInterval`) apart. All windows draw on one thread,
  and a window the desktop is not drawing (covered by a maximized window,
  on another workspace) may get no vblank: its vsynced swap would wait for
  the compositor's fallback, about a second under XWayland, and hold up
  every window. A vsynced swap that still takes over 250 ms (the focused
  window's workspace was left) turns vsync off for that window until it
  gains focus again. A frame held back by either interval is a wait
  deadline, so the cap bounds drags and animation without adding a poll.
  The main window of a benchmark run (`--frames`) and snapshots are not
  capped. A window whose swap interval cannot be set logs `no vsync`. FD service failure is reported and
  ends the app loop rather than adding a fallback poll. Offscreen idle
  measurements use the same service/watch/deadline path with a finite end bound.

### 1.1 Observing the model

Views observe the session through the bus's event stream (per-topic
sequence numbers; `event.dropped` → resnapshot, `ARCHITECTURE.md` §3). Each
view keeps a **view model** keyed by stable object ids (`tr_12`, `it_7`…)
and keys its snapshot cache by (project generation, version). Project
replacement forces a full resnapshot, even when ids and versions repeat.
Within a generation, a version change diffs the objects it shows (the model's
`diff(versionA, versionB)` already exists for ADR-0008) and invalidates only
the affected nodes. A view never caches pixels across versions without a
key that includes the object's content revision. The arrange view uses the
version store's change list for adjacent edits and undo within the same
generation; branch jumps compare
shared object identities. Track geometry changes rebuild the rows; other
edits update affected controls, item indexes and old/new item footprints.
Each row draws its items by start time, then by item id for equal starts.
A press picks the last drawn item under the pointer, with comp seams and
take badges keeping their priority.
Unrelated FX parameter edits preserve TCP control/capture identity and do
not rebuild or repaint the arrange view. The mixer retains its last displayed
shared `Session` snapshot and skips unchanged strips by identity ([mixer](gui-arrange.md#mixer)).
Envelope glyphs stay within their lane or take's item.

### 1.2 UI state is not session state

Zoom, scroll, selection, window layout, open editors, FX/routing window
placements, plug-in editor placements, docking and
screensets live in a separate per-project UI file (`<name>.ui.json`,
canonical JSON, never in the project's diff) plus per-user settings
(keymaps, toolbars, appearance) under the user config directory
(`<paths::config()>/<slug>/`). Selection is exposed read-only to agents
(`gui.selection` query) because "the selected items" is useful context;
agents never depend on it for correctness.

Before project replacement, the old project's sidecar is flushed. The new
project's sections reset to their registered defaults before loading its
sidecar; absent files or sections retain those defaults. Sidecars use
`supple.ui/1.0`; a file without a `schema` reads as 1.x, and a different
schema major is treated as absent and its file is left untouched. Save As preserves the current layout and copies it to
the new sidecar, subject to the same schema protection.
Filesystem lookup or read errors likewise leave the sidecar untouched and use
the default layout on project replacement, without throwing from the GUI loop.
User-setting loaders (keymaps, mouse maps, menus, preferences, MIDI controls and
plug-in favourites) return file errors for failed lookups; only genuinely absent
files select defaults.

Any input event (including editor geometry) or command processed on main arms
one compare/write check about a second later. Continued input coalesces into
that earliest check, so long gestures still persist; unchanged idle UI has no
periodic check. Internal wake events do not arm writes. Writer completion/failure
posts to main; failures arm a bounded one-second retry. Project switches and
exit retain explicit flushes.

The `windows` section stores one placement for each floating panel kind:
`{"fx": {"x": ..., "y": ..., "width": ..., "height": ...}, "routing": {...}}`.
Desktop positions use SDL screen coordinates; sizes use design units. Geometry
is retained on close and restored on reopen, regardless of the FX track/take.
Missing sections preserve first-open defaults. Invalid fields are ignored,
sizes clamp to the panel minimum and 8192 units, and a position with no visible
48-unit corner on a current display is discarded. Open panels adopt the new
project's placement on project replacement. Screensets continue to store the
mixer dock, the side panel (§4.14) and the arrange layout; floating panels are not screenset entries.
The arrange layout a screenset stores leaves out the scene menu's two checks
(`arrange.clips.follow_song`, `write_context`, [clip launcher](gui-arrange.md#clip-launcher)): they are a choice
about what laying a scene does, not layout, so a screenset neither stores
them nor changes them when recalled (`ArrangeView::saveScreenLayout`,
`loadScreenLayout`).

Screenset names trim leading and trailing spaces and tabs. Import skips
empty names and silently keeps the first entry when trimmed names collide.

## 2. Toolkit (`daw/gui/ui`)

A small retained-mode toolkit of our own (ADR-0005): a tree of nodes with an id, a
role, bounds and children. It has what the DAW needs and nothing more. Views with
much data (the lanes, the piano roll, a rack) are one node each, with their own hit
test and only the visible part drawn.

- **Roles are semantic.** They decide what keys do, and tests find a node by its id or
  role and press it as a user would. Two nodes on screen never share an id.
- **Layout** is rows and columns of fixed, fractional and content sizes, in design
  units. The display's scale is one factor applied at the end. A change lays out the
  whole tree in one pass; a view that moves its content without changing its size
  arranges itself alone.
- **Drawing is by damage.** A node that changed invalidates itself, and a frame
  redraws only those rectangles. Meters, the playhead, ghosts and selections are on
  layers of their own, so a running transport or a drag repaints no content. Nothing
  is drawn while nothing changes.
- **Waveforms, notes and item bodies are plain GL** with persistent buffers. Everything
  else (controls, text, curves, meters) is NanoVG, which is too slow for bulk data.
- **Animation** is short, can be interrupted, and follows only what the user did.

**Input.**

- A press captures the pointer until its release. A press of another button cancels
  the drag in hand and does nothing else. Hiding or removing a node takes its focus,
  hover and capture away with a `Cancel` (`Root::releaseWithin`), so a hidden control
  never keeps the keys. A removed node lives until the event is over.
- **The cursor** says what a press would do or what the drag is doing: the node under
  the pointer answers (`Node::cursorAt`), then its parents. A thing carried to a drop
  sets it on the root instead (`Root::setDragCursor`), since the node its events go to
  cannot know where it may land: "not allowed" over a place that refuses it, the move
  cursor elsewhere, its own place included.
- **A control says its name** in the status line while the pointer is on it
  (`Node::hint`). There are no tooltips. One that runs an action takes the action's
  name.
- **Text fields undo their own text**, never the project. Typing without a pause is one
  step.
- **A press outside the popups** closes those above the one it lands in and reaches
  nothing else. A closed popup gives focus back only to a node that is still in the
  tree, visible and enabled. Tab stays inside the topmost one.
- **Continuous controls are coalesced** (ADR-0060). While a fader, pan, slider or knob
  holds the pointer, only the latest motion is kept and delivered once a frame, just
  before it is drawn. Any other input delivers it first. Item and envelope drags take
  every motion. A control in hand ignores what the model reads back.

**Text.** Inter for the interface, IBM Plex Mono for values and code, Fraunces for
display. Both are bundled as subsets, and a character that is missing would be a gap:
a test checks the interface's strings against them. Numbers that change have figures
of equal width.

**Tests** render into an offscreen framebuffer and compare with the pictures in
`daw/gui/tests/golden/`. A picture that is missing fails.

## 4. Views

Each view lists the commands it needs. A missing command is added to the
engine (with tests and generated docs) before the GUI uses it; the GUI
never works around the bus.

### 4.1 Main window

**Names, not ids.** No model id (`tr_3`, `it_4`, …) reaches the user. Where
an object is drawn in its own place (an item on its lane, a clip in its
cell) an unnamed one draws no name: its place says what it is. Where it is
referred to from elsewhere (window and inspector titles, lists, menus,
messages, the status line, a file name offered for an export) it is called
by `views::objectName`: its name, else words that say where it is, the same
everywhere:

| Object | Unnamed |
|---|---|
| Track | its label (`model::trackLabel`: "Track 3", "Bus 2") |
| Scene | "Scene *N*", by its place in the launcher pane |
| Clip | "*track*'s clip in *scene*" |
| Item | "*track*'s item at bar *N*", with ", beat *B*" when another item of the track starts in that bar (named by its take or file) |
| Take | as its item or clip; a name another take of its item or clip shares (a copy keeps it) adds its place, "Stabs, take 2", there and in `views::takeLabel` |
| Envelope | "*track or take*'s *param* automation" ("the *param* automation" on a route or module) |
| Automation item | "*envelope* item at bar *N*" |
| Section or range | "the section (range) at bar *N*" |
| Marker | "the marker at bar *N*" |
| Tempo, meter, key or chord point | "the tempo change (meter change, key, chord) at bar *N*" |
| Plug-in | its plug-in's name; a take's (named or not) then "on" its item or clip, "Filter on Bass's item at bar 9", or "Filter on Take 2 of Riff" when it has several takes (ADR-0096 M5), so a copy's reads apart from the original's |
| Send | "the send from *track* to *track*" |
| Group | "Group *N*", by its place among the groups: also on the mixer's group tab (the number alone, "2", when the tab is too narrow for "Group 2"; a named group's tab elides), the VCA strip, a group envelope's lane title and MIDI learn ("Group 2 VCA"); the rename field starts empty |
| Rack, module | its rack's label; its plug-in's or type's name |
| Cable, modulation route | "the cable from *module* to *module*"; "the modulation of *parameter*" |
| Media file | its file name |

One that is gone is "a removed …". Each status line (the main window's,
the FX window's, the event list's, the render dialog's, the rack window's)
says each whole id in what it shows by `views::objectNames`, so a
command's refusal names what it is about; the rest of its words are kept.
A message that already gives the name with the id in parentheses ("Bass
(tr_2) is frozen") says the name once ("Bass is frozen"): the name must stand
whole, at the start, after '(', ',', ':', ';' or '"' (a space between
allowed), or after a lower-case word ("track Bass"). A different name before
it stays ("Old (Bass)", and "Sub Bass (Bass)", "Sub-Bass (Bass)" for a track
now named Bass). Accepted residue: an all-lower-case name ending in the id's
current name ("sub bass (tr_2)" with tr_2 renamed "bass") reads "sub bass".
Commands, their errors and what agents see keep their ids; the command log
(§4.10) shows commands as they ran.

**Workspace.** The menu row (`chrome`) starts with the first menu. The
default toolbar holds undo, redo and the actions list. View > Appearance…
opens the design chooser (§7). Trailing menus and tools move to **…** when
they no longer fit. The sidebar button (§4.14) and engine warnings take
priority over the device format. Clicking the audio readout opens the
device settings.

**Transport.** Edit > Preferences… > Workspace > Transport bar places
the 66-unit bar below the menu (**Top**, the default) or immediately
above the status line (**Bottom**). A change takes effect with the dialog
open, preserving the size and state of the arrangement, sidebar and docks.
The choice is independent of the design, project and screenset.

Every design keeps the following controls in order on one line at widths
of 480 units and above. Go to start, play/stop, record, loop, punch,
metronome, count-in and follow precede one display containing bars,
elapsed time, time signature and tempo. The display is centred on the
window where space permits. At narrower widths it stays between the keys
and playrate without splitting the four fields.
Below 570 units only the rate readout folds under its dial.
The readout reserves space for all four decimal places at any width.
At 730 units the horizontal stereo master meter appears. At 948 units
the project, branch and file controls appear on the left. Their section
grows from 166 units to the track column width of 276 units at 1238.
Space for the names takes priority over centring the grouped readouts.
At 1030 units Render appears at the right.

Follow's frame and line show the [mode](gui-arrange.md#time-zoom-and-follow). Playing uses the meter
colour, recording uses red, and loop, punch, metronome, count-in and a
non-default follow mode use the accent. The follow button keeps a state
word as its value text ("follow page", "follow off", "follow smooth").

The upper right of the menu row holds the engine readout
(`engineReadout`, `Chrome::setEngineReadout`). Quiet format text
(`chrome.engine`) shows rate and buffer size, such as "48 kHz · 256 samples"
(using the device period when available, or the engine block size). Eight
units before it (`chrome.engine.gap`, hidden unless both parts appear), bold
`meter-hot` text (`chrome.engine.problems`) shows "Audio stopped" while
stopped or nonzero fault counts since start for dropouts (device xruns plus
late bridged cycles), render gaps (anticipation misses) and processing errors
(`processErrors`, covering start, processing or signal faults).
`TransportBar::sync` reads `EngineHost::device()` on each event pass
while stopped and at 4 Hz while playing, recording or synced, forwarding it
through `TransportBar::onEngineReadout` and `Shell::onEngineReadout`. The top
bar keeps the text across rebuilds (`setMenuSource`) and skips unchanged text.
Full telemetry lives in `engine.status`.

The central workspace holds tracks, the timeline and the editor and mixer
docks. The right panel (§4.14) shares their height. Dock stacking reserves
176 units for tracks and the minimum height of each open dock. A shortage
above that minimum reduces each dock in proportion to its flexible height.
When the minimums do not fit, a 34-unit tab bar switches between the open
docks. If even one dock would crowd out the timeline, Arrange joins the
tabs and the selected view uses the available height. The last opened or
requested view comes to the front. A hidden page keeps its panel open, its
preferred size and its selection. While a page is hidden, its playhead,
selection outlines and drag previews disappear and input goes to the
visible page. Re-expanding restores the stack and its overlays.

The status line at the window's foot gives quick access to the Inspector,
Browser, History and zoom. It shows the track count ("7 tracks"), scene
count when present and the session version. The count is of channels and busses
(`views::countTracks`): a master is not counted, and an automation lane is
a row of its track (the track panel's header shows no count). Then a note: "Preparing audio…", a preparation error, or the last
message a window reported (`Notices`): what an edit did, or why one was
refused. Every command a window runs goes through `UiCommands`, which says a
refusal once, named after what was asked for ("Tempo: …") and in the GUI's
words, with its code, path and hint on stderr. A settings file that cannot be
saved says so there too. The message stays until the next one, for at most 8
seconds (`StatusNote::kLife`), and goes at once when another project is opened
or made (a note said while it opens, such as a safe-load's, stays).
While the pointer rests on a control that has a name (§2, Names), the name
takes the note's place: "7 tracks  version 12 · Mute", and with the keys
bound to the control's action after it, every binding, as the actions list
shows them: "Transport: play/stop (Space)", "Transport: go to start (Home,
W)". An action with no key shows its name alone; a control whose action
this build does not have shows nothing. The note comes back when the
pointer leaves the control. A note that arrives while the pointer rests
there (the press's own error) shows at once and stays until the pointer is
over something else. Only names and keys are said, no instructions.

FX, routing, racks and the music editor are resizable utility windows owned by the main window, using
the same SDL utility/parent mechanism as plugin editors (ADR-0005/0039).
Each has its own GL context, bundled fonts, retained root, focus, damage cache
and popup stack. Resources are created on first open and retained while
hidden. Each view fills its client area. The FX and routing titles match
their visible headers, including
"Routing", "FX: <track>", or the take FX header ("Take FX: <track> / <take>",
the take as the inspector's take list says it (`views::takeLabel`): its name,
else "Take *N*" by its place in an item of several takes, else its file or
clip; "Take FX: Bass's item at bar 2" when its words already say the track;
never an id); switching tracks/takes or
renaming the track updates the FX title in place. Close or an unhandled Escape
hides only that panel; Escape first closes a nested popup or cancels a widget
gesture. Events are routed by SDL window identity before the main window's
quit handling. Unused keys reach the app keymap with the floating root's typing
context. Opening a popup activates its owning visible OS window only when
another window of this app has keyboard focus, including main-window dialogs
opened by shortcuts forwarded from FX/routing. Background popups do not request
foreground activation; hidden snapshot/test windows stay hidden. An already-key owner is not raised, keeping
normal-level Cocoa bridge editors above it when opening a menu. Explicitly
reopening a floating panel still raises that panel, including when it is key
or the app is in the background; that path follows an explicit user action.
X11 supplements the activation request with
an input-focus handoff only when SDL and the X server agree that one of this
app's windows already owns focus; Cocoa/Windows use SDL's native activation.
A design switch schedules layout and repaint of all host roots. Each visible root paints only on
damage/animation, with its context forcibly rebound after plugin editor calls, and again (with
the pass's framebuffer) before each NanoVG flush of a frame, so a paint callback that switched
contexts cannot leave the cleared damage blank. Hidden roots do not paint.
For each open floating panel, `--snapshot out.png` also writes its own
GL readback as `out.fx.png`, `out.routing.png`, `out.rack.png` or
`out.music.png`.

The transport tempo button opens a BPM field (1..1000) with Tap, Set and
Cancel. Tap estimates BPM from the mean interval between the latest eight
taps, starting with the second tap, and fills the field with at most one
decimal place. A gap longer than two seconds starts a new sequence, leaving
the field unchanged until the second new tap. Estimates are clamped to the
field's range. The toolkit has no input timestamps, so taps use a steady
clock at button activation. Tap returns focus to the field; Set or Enter
applies the value through `tempo.set`, preserving the other tempo points
and ramps. Cancel discards it; reopening starts a fresh tap sequence.
A right click on the tempo button opens the sync menu (§4.13).

The transport's time-map controls appear as meter, tempo, a small playrate
knob and a two-line Rate readout (ADR-0045). Unity is at the knob's top/center
in all display ranges: logarithmic travel on either side maps 0.25..4.0
(default), 0.5..2.0, 0.75..1.5 or 0.9..1.1 to its endpoints. Double-click
resets to 1.0. Drag moves use `transport.playrate.set` with one origin gesture
per drag, hence one undo step; model/effective readback cannot take over
while dragging. With an active nonempty master playrate envelope, readback
uses `TransportControl::playrate().effectiveRate` from consumption telemetry;
otherwise it shows that accessor's `requestedRate`. It does not display the
accessor's distinct `envelopeValue`, which describes the latest authored curve
at the consumed position and may differ from the audible rate. The engine owns
the cached curve; the transport keeps no local envelope cache. Readback executes
no commands and adds nothing to the command log.

Right-click either the knob or readout for reset, semitone up/down
(multiply/divide by `2^(1/12)`), ten cents up/down (`2^(1/120)`), Apply playrate
to current BPM, the preserve-pitch toggle, and checked display ranges (the
first is labeled `Playrate range: 0.25-4.0 (default)`).
Pitch steps are bounded to the model's 0.25..4.0 range. Reset, the four pitch
steps and preserve toggle also appear as key-bindable transport actions;
the menu runs those same actions. Tempo bake uses
`transport.playrate.apply-to-tempo`; command errors reach the normal status
message. Display range is per-project UI state in section `transport`, key
`playrate_range` (strings `0.25-4.0`, `0.5-2.0`, `0.75-1.5`, `0.9-1.1`);
unknown/missing choices use the default. Changing range never edits/clamps
the saved or automated rate: knob geometry saturates while the readout keeps
the actual value.
The action **Transport: playrate (MIDI CC)** (`control.transport.playrate`)
lets a MIDI knob or fader drive the rate along the same travel, in the chosen
display range; CC 64 of 0..127 (a centre detent) gives exactly 1.0. An encoder
moves the rate ten cents a step. Like the on-screen knob it runs
`transport.playrate.set`, one undo step per movement.

### 4.8 Render dialog

A front end to `render.*` (`render.md`, ADR-0055). Every control maps to a
render-settings field ([render](render.md)). Nothing is GUI-only except the
"ask" choice for existing files (below) and "Open folder when done" (a
preference). On open, the dialog reads `render.settings` and shows the
effective values. A value that comes from the user default rather than the
project is drawn in the quiet ink, with "from your default" on hover.

**Layout.** The dialog fits within 1210 × 706 units. At 1160 units of
content width the source and destination sit side by side. They stack on
smaller displays. Within a column narrower than 550 units, paired fields
stack with their labels. The range strip marks the part of the timeline
to be written. The body scrolls, keeping the bottom actions in reach.

- **Header:** a Preset dropdown (factory presets, then the user's, each
  loaded into the dialog only, written to the project only on Render),
  **Save preset…** (asks for a name), **Delete preset**, Close.
- **Source:** a segmented control: Master mix | Stems | Regions.
  - **Plays** (render.md, ADR-0097): Arrangement | Last capture |
    Launcher (`RenderPerformance::Plays`), for Master mix and Stems. It is a
    one-off selector: never written to the project's settings or a preset,
    kept while the app runs, and back on Arrangement when the capture it
    chose is gone, also while the dialog is open. Under Regions,
    Arrangement is what is lit (the choice comes back with Master mix or
    Stems). File > Mix always plays the arrangement.
    - **Last capture** renders `performance: "captured"`, the capture
      `LaunchCaptures::current()` returns (also after an engine stop), on
      the version it played on: the Version dropdown gives way to "As
      played (vN)", and no `version` is sent. It is off while there is no
      capture with running time (hint "No capture") or the capture ran at
      another device rate than the project's (hint "Captured at 44100 Hz;
      the project runs at 48000 Hz. Commit it in the launcher, then render
      the arrangement.").
    - **Launcher** renders `{from: "launcher", start_beat, end_beat}`:
      Start and End fields in bars, typed as the transport writes them,
      checked as one range on every edit (an End not after Start is an error
      on the field just typed, gone from both once the pair is in order; a
      pair out of order after a Plays switch or a preset starts again from
      the default, so it never reaches the engine);
      Start defaults to the playhead's bar, End to Start plus the longest
      clip playing, in whole bars (four bars when none plays, which renders
      the arrangement over that range).
    - Under either, the Range row gives way to the performance's own range
      (Last capture: a read-only line, "Bars 1.1.000 – 3.1.000 · 0:04.000",
      the dry run's `range` once it answers, "so far" while the capture
      runs, the preview asked again once a second meanwhile; the time is the
      running length, the file's length in the preview, and a capture that
      wrapped a loop (begun before the loop's end and run past it, the
      engine's rule; one begun past it covers its own bars) says so: "Bars 1.1.000 – 2.1.000, looped · 0:03.000",
      the bars the song span it covers, the time longer by its wraps), and no
      `bounds` or `regions` is sent; `seamless_loop: false` is, since the
      engine refuses a seamless loop with a performance even when only the
      project's saved settings turn it on (a saved range is ignored). The
      Regions toggle and the seamless loop are off, with hints saying why,
      the loop shown unchecked, and under Regions the Plays toggles are off
      ("Regions render the arrangement").
    - The file name gets " performance" after the current source's pattern,
      so it follows Master mix or Stems (stems keep their `{track}`);
      editable and one-off (`pattern` in the call; the project's pattern
      stays), and a name typed is kept across sources, never overwritten.
    - Last capture follows the capture while the dialog is open: replaced,
      begun, stopped or gone (`RenderDialog::followCapture`, once a second
      from `tick()`), its version, range, as-heard line and file preview are
      the capture Render would play.
    - **As heard** (Last capture): the dry run's `as_heard` shows under the
      range, "As heard" or "Not as heard: " and the reasons in the dialog's
      words (the capture began while playing; a note was already sounding
      where it began (the render leaves that note out), `began_in_note`,
      always after the first; the session or a clip it
      played changed during it, an edit or a clip's return to the
      arrangement; the playback rate changed during it; live input was heard;
      audio dropped out during it; a plug-in failed before or during it; a
      launch was lost from the log before or during it (a new capture after
      Restart audio in Edit > Audio device starts clean: every engine stop
      drops the engine that holds the loss, and a capture kept across it
      keeps the reason), `launch_unlogged`; whether a launch was heard
      was not known in time (let the transport settle, then capture
      again), `launch_unsettled`: read just after a stop or seek, before
      the engine knows whether a launch was heard (once it does, the
      capture's facts change and the line follows), or a verdict that came
      late, which only a new capture clears; the engine
      stopped, or the audio device restarted, during it, from the capture's
      `endedBy`; an unknown reason as its code in words). A test reads
      render.md's table of reasons, so a new one fails until it has words.
      After a render
      the results start with the same line, from the render's own result,
      and the status line adds ", as heard" or ", not as heard". The dialog
      never sends `as_heard: true`.
    - Every refusal the dialog shows (the preview, Render, a failed job, the
      Ask check, Add to queue, Add to the project, presets, settings,
      Branch from this version, a field's own error) is shown once, on the
      red line under the sections; the status line keeps to what an action
      did and a job's progress. The files go only when the render they
      describe is refused (the preview, Render, the Ask check, a field's
      error), and that refusal stays until a preview succeeds, since Render
      is still refused. An action's refusal leaves the files as they were
      and shows over the preview's; an action that succeeds clears it, and
      the preview's refusal, if any, comes back. A job's progress or its end
      never clears a refusal. Render or Run queue while a job runs is
      refused there too: "A render is already running: wait for it to
      finish." It reads in the dialog's words from the action refused, its
      code and its path together (one code can have several causes; a file
      that cannot be read or written is the render's file and the renders
      folder for a render, the preset file and your presets folder for a
      preset, the rendered file and the project's media for Add to the
      project, where a file that cannot be read as audio is the reader's
      case and any other code reads the action's own sentence; under every
      action, the render default's file read (a file that cannot be opened
      or read, is too large, or is not JSON or not a preset) at
      `/args/default` is "Your saved render default cannot be read. Save
      your settings as the default again.", and any code at
      `/args/default/settings/…` that it "has a setting that cannot be
      used", while a code answered at `/args/default` that is not its read
      (a presets folder that cannot be written to, no default saved) keeps
      its own words; a preset whose file cannot be read, chosen in the
      dropdown, is "That preset cannot be read. Delete it, or save a preset
      under its name to replace it.", or for a member that it "has a
      setting that cannot be used", while a preset name refused or not
      found keeps its own words), never the engine's
      message, its hint, a path or a command name
      (`gui::refusalWords`, the audio device dialog's rule), and
      says what plays ("A clip the launcher plays …", "A clip the capture
      played …"). For a performance: no capture; another sample rate; a
      looped capture under a master playback rate; more than 100,000
      launches; launches out of order; a launch that names no clip; a clip
      not on its track; a track or clip not in this version; a frozen track;
      a clip that cannot play at the master playback rate; a clip over the
      memory budget; the launcher's End not after its Start; a capture with
      no running time. Nothing to render says why: nothing in the range, no
      loop set, no track to render as a stem, no checked region. The
      render's own codes (the file name or the renders folder, a file that
      exists, normalization, the format, the frame budget, presets, the
      queue, a missing, changed or unreadable media file, a failed or
      missing plug-in, a file that could not be written, an unsupported
      format, a cancelled render, the sources a render prepares) have
      theirs. A test walks the codes every
      `render.*` command declares in the registry, each under the action it
      serves (the preset commands as a preset, the rest as a render), a
      family such as `json.parse.*` as one sentence for every member; the
      dialog's other commands (item.add, branch.create, …) keep their
      action's own sentence. A preset the settings refuse is
      not loaded: its refusal stands, with the settings before it. The Preset
      dropdown lists the presets as they are after a save, a load, a delete,
      Save as default or a refused choice, and shows the preset in use, the
      one Delete preset acts on; "—" (or a preset in use that is no longer
      listed) means none, and Delete preset then deletes nothing. A user
      preset whose file cannot be read (`render.preset.list`'s `damaged`)
      is offered as "name (damaged)"; choosing it is refused with the
      sentence above and leaves it chosen, with the settings before it, so
      Delete preset removes it and Save preset… offers its name. When the
      presets cannot be listed (a render default that cannot be read), it
      offers "—" only and the red line says why; Save as default, which
      that sentence advises, lists them again, and a preview the default
      refused asks again.
      One it does not know reads "The render could not be made." (or the
      action's own sentence: the preset, the settings, the queue), and the
      whole error goes to the log (stderr).
    - Add to queue labels the entry "mix · last capture as played (v3),
      bars 1–2" or "mix · launcher, bars 3–4", from the capture the call
      pins (read as it is added); the engine stores the resolved
      performance.
  - While Arrangement plays and a clip holds any track
    (`EngineApp::launchState()` says a track plays something other than the
    arrangement), a quiet caption under it says "The clips playing now are
    not in this render." (ADR-0097; `render.clips.note`). The dialog's frame
    pass reads the launch state, so the caption comes and goes with launches
    while the dialog is open.
  - Master mix, when the project has more than one master, shows a checklist
    of the masters (All / None; the main master alone by default) that edits
    `masters`: each checked master renders its own file (ADR-0056). Unchecking
    every master returns to the main master.
  - Stems shows a checklist of top-level tracks (All / None), plus Mode
    (Isolated / Through master) and Tap (Post-fader / Pre-fader / Pre-FX)
    dropdowns and a "Skip silent stems" checkbox.
  - Regions shows a checklist of regions, Handles (an editable dropdown in
    seconds: 0, 0.5, 1, 2) and **Matrix…**, a grid of regions × tracks and
    masters that edits `matrix`. The grid creates cells only in view.
    Row and column headers stay visible while either axis scrolls.
    Arrow keys move one cell, Page Up/Down move a page of regions and
    Home/End move to the first/last track. Space or Enter flips a cell.
  - Version: a dropdown with Current, each other branch's head, and "Earlier
    version…", which picks from `history.list`. The choice applies to this
    render only and is never saved.
- **Range:** a dropdown with Entire project | Time selection | Custom.
  - Time selection is the loop range drawn on the ruler (`bounds: loop`),
    whether or not looping is on; it is disabled while there is none.
  - Start, End and Length are shown in the ruler's format: Start and End
    as bar, beat and thousandths (`inspectorBarsText`, the transport's
    "3.1.000") with the time beside each (m:ss.mmm, the transport's), and
    Length in beats and time. Under Custom the two fields are editable and
    read what they show (`inspectorParseBars`: "3", "3.2" and "3.2.500"
    too); one that is not a position says how to write one, and End must
    be after bar 1.
  - Tail: a checkbox and an editable dropdown in seconds (0.5, 1, 2, 5, 10),
    with "Cut silence at the end" (`trim.end`).
- **Output:**
  - **Folder (all projects)**: the path (`~` for home), **Choose folder…**
    (the system dialog; the `render_directory` preference) and **Open**,
    which shows it in the file manager via SDL's URL opener.
  - **File name**: the pattern field, with **Tokens ▾**, a menu that inserts
    §7.3 tokens at the cursor.
  - **If the file exists**: a dropdown with Overwrite / Add a number / Skip
    / Ask. Ask runs a dry run first, then asks with the list of existing
    files and continues as Overwrite or Skip.
- **Format**: one tab per output (Primary; "+ Output" adds one, up to four;
  each added tab has a remove ×):
  - **Format** dropdown: WAV, AIFF, FLAC, MP3, Ogg Vorbis.
  - **Bit depth** dropdown, listing only the format's depths: "32-bit float"
    for WAV.
  - **Dither** dropdown (Off / TPDF / Noise-shaped), shown only for 16 and
    24 bits.
  - **Sample rate**: an editable dropdown with "Project (N)", 44100, 48000,
    88200, 96000, 176400, 192000; any typed integer from 8000 to 384000.
    Later tabs add "Same as primary".
  - **Channels** (primary tab, applies to all outputs): Stereo / Mono, plus
    "Mono tracks as mono" for stems.
  - MP3: Mode (Constant / Variable), Bitrate (the CBR list) or Quality (V0–V9).
  - Vorbis: Quality (−1 to 10).
  - Later tabs: Suffix.
- **Loudness** (folded unless set; the fold line summarises, e.g. "−14 LUFS,
  −1 dBTP"):
  - Normalize dropdown: Off / Integrated loudness (LUFS-I) / Loudest 3 s
    (LUFS-S) / Loudest 400 ms (LUFS-M) / Sample peak / True peak / RMS.
  - Target: an editable dropdown whose list and unit follow the mode. LUFS:
    −14 (Spotify, YouTube), −16 (Apple Music, podcasts), −23 (EBU R128), −24
    (ATSC A/85). Peaks: −1, −0.1. RMS: −20, −16.
  - "Only turn down".
  - For stems: "Same gain for every stem (from the master mix)".
  - "Limit true peak to" a checkbox and an editable dropdown (−1, −0.5, −0.1,
    −2), usable with Normalize off.
  - "Write a loudness report".
- **Processing** (folded unless set): Trim start / Trim end and their
  threshold (−60, −70, −50 dBFS, editable), and "Seamless loop (fold the tail
  into the start)".
- **Metadata** (folded unless set): Title, Artist, Album, Track number, Date,
  Genre, ISRC, Comment (tokens allowed), Cover (a file chooser that starts in
  the project folder), "Write BWF timecode and loudness (WAV)" and "Embed
  markers and regions (WAV, AIFF)". Formats that cannot hold a field say so
  beside it.
- **After render:** "Add to project" and "Open folder when done" (a
  preference).
- **Preview:** the live dry-run list (re-run on every edit, coalesced per
  frame): each file's name, duration and outputs, "exists" where it does,
  and a count, in a fixed-height list that scrolls (stems and regions can
  list many files). An invalid field blocks the preview, queue insertion and
  rendering with a field diagnostic that names the field.
- **Footer.** Queue (n), Add to queue, **Save as default** and
  **Render N files** stay visible. Save and Queue use icons when space
  runs short. **Queue** opens a list with the job details and total file
  count. Each job has a Remove control. **Clear queue** and **Render all**
  affect the whole list.
- **Results** (after a job): for each file, its outputs, LUFS and dBTP, the
  checks as "ok" or "FAIL" with the measured value (the UI fonts have no check
  marks), and the skipped files with their reason, in a scrolling list like
  the preview's. Below it, a file picker and **File actions…**, whose menu
  offers Open folder, Add to project, and "Branch from this version", which
  runs `branch.create {version}`.

**Writing the settings.** Render and Add to queue compare the dialog's
settings with `project.render`, canonically. If they differ, they write them
first with one `project.set`, labelled "Render settings" in history, then
render. The one-off Version choice and "Ask" are never written.

The dialog tracks one render or queue job at a time; a second launch is
refused with a status message while it tracks that job. Cancelled jobs remain
labelled cancelled and retain any partial result files returned by the
engine.

**File → Mix** (the action `ui.render.mix`; a menus file that still lists
`render.mix` runs the command directly) runs `render.mix` as a job with no
other arguments, so it follows the project's settings, then the user default. Its menu
label is plain "Mix" (a label naming the file and format made the File menu far wider).
Progress shows in the status bar, then the path of the file written
(the status bar holds text only); "Open folder when done" (§4.11) opens the
folder.

### 4.9 Recording

Arm, input and monitor in TCP and mixer; Punch and Loop in the transport
(ADR-0014/0015).

### 4.10 Command log and history

The side panel's History tab (§4.14; `ui.history`, Ctrl+H, opens the panel
on it and closes the panel when it is in view), showing the command log
(every command with origin — GUI, agent,
Lua, MCP — arguments, result/error) and the version history per branch
(undo/redo, jump to version, branch list). Agent commands are visibly
attributed.
The history panel refreshes on changes to the project generation, head
version, branch list or current branch name, including branch changes that
leave the head version unchanged.

### 4.11 Project files, folders and templates

`UnsavedWork::setMusicDraft` supplies a revision token independent of project
dirtiness. A nonempty token adds an unwritten-code warning to actions that
would leave the project, including Quit, Open, New, template load and
recovery. Identify unwritten automation separately. While a take, drawing
or instrument is being written the token also identifies
the job, even when the source is unchanged. Offer Cancel to wait for it.
Revalidate the token after dialogs and before discarding work. A new
revision requires a new choice. Project saves include completed edits only.

File > New, Open…, Save, Save as… and Import… use the system's file
dialogs (asynchronous; results run on the UI thread), and ask Save / Don't
save / Cancel before unsaved changes are lost. Before New, Open or Quit checks
for unsaved changes, active recording is stopped through `transport.stop`:
recorded takes become an undoable version, then the normal prompt runs. If
Stop fails, the error is shown and the requested action does not continue.
The launcher's capture is finalized the same way, before the same checks
(`CaptureControl::finalize`, the one place a question could replace the
commit): a running or ending capture ends now and its take is committed,
one undo step, as turning Capture off does; so is a take the app kept
across an engine stop or a device restart. The normal prompt then covers
it. When that commit is refused, the take is kept and the prompt asks even
for a clean project, naming it in the GUI's own words: "The launcher take
(bars 1–2, 1 launch) could not be committed: the item at bar 1 on Drums is
locked. It will be lost." With nothing else unsaved there is nothing to
save, so the buttons are the action's own verb (the title's first word:
Quit, Open, Start, Recover) and Cancel, Cancel focused; with unsaved changes
too, the line ends "It will be lost; Save saves the project without it." and
the buttons are Save / Don't save / Cancel. Cancel keeps the take, so the
user can fix what the refusal names. The refusal is worded from its code
and path and the model, never its message or hint
(`CaptureControl::refusalWords`). Each refusal's path names the launch it
met (`/performance/launches/N`): `item.locked` names the one locked item
under the take on that launch's track; when the last launch on that track
in the take is an audio clip with a fade-out, the search reaches one period
of it past the take's end, the most the commit clears under a fade-out
still sounding there (it does not check that the clip still sounds, so a
harmless item there can only make the words general, never wrong), and
reads "a locked item on Drums is in the way" when there are several; `launch.commit` at a launch's `/track` or
`/clip` says the track is gone or no longer a channel, or the clip is gone
or changed; `launch.commit.fade` and `clip.unsupported` name the launch's
clip and track ("a piece of Kit A on Drums would start or end inside its
own fade"; "Kit A on Drums loops only part of its content, which an item
cannot"); any other refusal reads "could not be written to the
arrangement". A take whose commit the user
undid is declined: neither committed nor counted. The decision also
records the kept take (`CaptureControl::takeKey`), and a different one
asks again.
**Save with undo history** (`ui.file.save_history`, after Save as…) saves
with `project.save {history: true}` (ADR-0076): in place, or, for a project
without a file, where the save dialog says. A refusal shows the command's
message in the status line. Import… (`ui.file.import`, Ctrl+I) takes audio files (WAV, FLAC, MP3) and
Standard MIDI Files (`.mid`, `.midi`) through `item.add` (`audio_file` or
`midi_file`), at the playhead in one undo step: one file onto the selected
track, else each onto a new track named after it. Files dropped on the
arrange view are told apart the same way. An imported MIDI item plays through
its channel's instrument, so a new track needs one before it is heard.
File > Quit, its shortcut (Cmd+Q on macOS), SDL quit and main-window close
all dispatch the same `ui.quit` action. An open popup only gates interactive
Quit when recording, a lit or kept capture, or unsaved changes require a
decision; a clean, idle project can quit immediately. Hidden/finite runs
still stop recording and commit the capture, even though they suppress the
prompt and ignore the popup gate.
Discard decisions belong to the project generation that opened the prompt.
Every button, including Cancel, checks that generation before stopping recording,
saving or continuing. If the project was replaced, the old request is cancelled
with the same short notice as a stale native dialog result.
Discard decisions also capture the session version and branch. Save, Don't save,
Save As completion and the final continuation recheck recording and that
revision. A recording started while the prompt/dialog was open is stopped;
a Stop error aborts. If recording was stopped or the version/branch changed,
a fresh prompt replaces the old decision before saving or continuing, even
if an intervening save made the new revision clean.
Native file/folder results capture the project generation and are dropped with
a short notice if the project was replaced before delivery. Open rechecks the
session version and branch after the dialog; changes require a fresh discard
decision. Recording started meanwhile is stopped before that decision too,
and so is a launcher capture: one lit when the file is chosen, or a kept take
other than the one the first decision covered (`CaptureControl::takeKey`),
is finalized and asked about again before `project.open`. Open is the only
native dialog before a project is replaced; templates, recovery and the
newer autosave ask at the click. The safe-load question for a crash-suspect
plug-in (Open, recovery, the newer autosave, a template) is a later window
of the same kind: when it is answered, a changed version or branch, a
recording, a lit capture or another kept take asks the discard decision
again (which finalizes) instead of loading (`FileActions::checkPlugins`). The
load that did not happen sets back the overrides its answers made
("separate process", "not loaded"), and the new decision is asked on the
next pass, never from inside the answer, so a load after it always starts
from the plug-in's normal load. After the new decision the load runs its
check again: a plug-in answered "separate process" or "not loaded" is asked
about again (by design); one answered "normally" is not, because that answer
settled its crash reports before the load (they stay, but no longer make it
a suspect).
A save (or project template)
that comes back with warnings (a plug-in whose state could not be read keeps
its earlier state) opens a popup listing them. Open and Save as start in the
project's own file, else in the media folder `~/Documents/<slug>-media`
(created on demand); any other folder can be browsed to. Renders go to the
same media folder unless the render dialog chose another (§4.8); the render
folder is one for all projects (ADR-0055). Under `--workdir` (tests) they go
to `<workdir>/renders`.

**Each project has a folder of its own**: Save as of `<folder>/<name>` saves
`<folder>/<name>/<name>.json`, with the project's `media/` beside it, unless
the chosen folder already is `<name>`; a new name chosen from inside the
current project's folder goes beside that folder, not inside it. Saving as
onto another existing project is refused with a message. With **Copy
imported audio into project** on (Preferences, the default), imports keep
their own copy in the project's media folder ([media](session-model.md#media)).

**Project templates** are whole projects kept by name in
`<config>/<slug>/templates/<name>/` with a copy of their audio
(project.template.*): File > Save template… asks for a name (a name in use
asks once more, then replaces it); File > Load template… lists them, a click
starts a new, unsaved project from one (after the unsaved-changes question)
with its own copy of the template's audio, and a right click offers
Delete.

**Recover unsaved work** (ADR-0078). File > Recover unsaved work…
(`ui.file.recover`) opens a popup (`file.recover`). First come the open
project's own leftovers, when there are any: an autosave newer than its file
(`file.recover.autosave`, Open autosave `file.recover.autosave.open`:
the unsaved-changes question, then `project.recover {autosave: true,
autosave_file}` naming the autosave the popup offered, so choosing Save in
that question does not make it unopenable; the project stays unsaved; the
offer belongs to the project it was made for: opening another project from
the GUI closes the popup; after an agent opens one the popup may stay, but
its button loads nothing and says so) and recordings left out of it
(`file.recover.recordings`, Put back `file.recover.recordings.open`:
`project.recover`). Then the unsaved projects earlier runs left behind
(`project.recoverable` sessions), newest first, at most six (a line says how many older ones are not shown). Each row
(`file.recover.session.N`) shows the project name (or "Untitled project"),
when its run started, its newest autosave's time and track count (or "no
autosave"), branches and leftover recordings if any, and its size on disk,
with Recover (`file.recover.open.N`) and Delete (`file.recover.delete.N`).
Recover goes through the unsaved-changes question, then `project.recover`;
a notice (`file.recovered`) says where it came from, what was put back,
any warnings, and that it is not saved yet. Delete asks once more
(`file.recover.confirm`, naming the size; Delete / Cancel) and returns to
the list. Later (`file.recover.later`) closes the popup and loads nothing.
At start without a project argument the app runs the same action when an
unsaved project was left behind; at start with one, and after File > Open,
when that project has a newer autosave or leftover recordings. Nothing is ever opened unasked.

**Track templates** keep one strip — its settings and both FX chains, not
its items or routing — by name in `<config>/<slug>/track-templates/`
(track.template.*): Track > Save as template… asks for a name for the first
selected channel or buss, as above; Track > Add from template… lists them, a
click adds that strip last under the master and selects it, and a right click
offers Delete.

### 4.13 Project timecode and sync (ADR-0071)

**Project > Timecode…** (`ui.project.timecode`) opens a small dialog
(`timecode`): **Frame rate** (`timecode.rate.set`, a dropdown: 23.976,
24, 25, 29.97 drop-frame, 29.97 non-drop, 30 fps) and **Start**
(`timecode.start.set`, a text field, `HH:MM:SS:FF`, `;` before the frames
in drop-frame), the timecode at project time 0. A rate choice, and a start
on Enter or when the field loses focus, is one `project.set {timecode}`
each (undoable). A refused value shows its message and hint on the
dialog's status line (`timecode.status`) and changes nothing; the controls
follow the project (an undo, an agent's edit) while the dialog is open.

**The tempo button's right click** (`transport.sync.menu`): **External
sync: Off**, **MIDI clock**, **MTC** and **LTC** (the current source
checked; each the action `sync.source:off|midi_clock|mtc|ltc`, one
`sync.set {source}`), a separator, and **Sync
settings…** (`ui.sync.settings`, also in the Transport menu, which the
defaults list after its seek entries; layouts saved before it get it).
While a source is on, **EXT** replaces the **BPM** caption above the tempo
so the number stays visible down to tenths at the minimum window width.
The accessible value keeps both parts, for example `EXT 120.0`. The number
is the master's tempo for MIDI clock or the project's tempo at the playhead
times the playrate heard for timecode. It is green (`meter`) when locked and
running, the accent colour while acquiring the signal and red (`armed`) when
no signal arrives. The transport bar refreshes at 4 Hz while stopped too.

**Sync settings…** (`sync`): **Follow** (`sync.source.set`: Off, MIDI
clock, MIDI Time Code (MTC), SMPTE LTC (audio)); for MIDI clock and MTC
**MIDI input** (`sync.midi.set`: the engine's ports, or the saved name
marked not connected); for LTC **LTC input** (`sync.ltc_input.set`: the
device's input channels); for MIDI clock **Tempo** (`sync.follow.set`, a
checkbox: follow the master's tempo, pitch preserved); with any source
**Offset (ms)** (`sync.offset.set`, a field committed on Enter or blur)
and **When the signal stops** (`sync.loss.set`: Stop, or keep playing for
10, 25, 50 or 100 frames); **LTC output** (`sync.ltc_out.set` Send LTC,
the channel `sync.ltc_out.channel`, the level `sync.ltc_out.level` −24 to
−6 dBFS; a saved channel the device lacks reads "Output N (not on this
device: LTC uses output M)", M the device's last, which the engine uses
meanwhile); **Project timecode** (the rate and start, and Change…, which
opens Project > Timecode…); three status lines (`sync.status.*`: waiting
for a signal on its input, or running/locked with the master's tempo or
timecode, the chase rate and the error; LTC output on; the warnings). Each
control is one `sync.set`; rows follow the source. Every change, an agent's
`sync.set` included, is saved as `preferences.json`'s `sync` (1.7), which
the app applies at start. The MIDI outputs' clock and MTC settings
(ADR-0073) are members of the MIDI port records, which the engine keeps in
`midi_ports.json` ([devices](devices.md#settings-of-a-port)).

### 4.14 Side panel and inspector

A dock at the window's right edge (`SidePanel`, node `side`) spans the
height of the central workspace. The transport and status line keep the
full width of the window. The three tabs are
**Inspector** (`side.tab.inspector`), **Browser** (`side.tab.browser`) and
**History** (`side.tab.history`, §4.10). Only the active tab shows its contents.
Tabs drop symbols before shortening their names. A click
on a tab shows it. **Close** (`side.close`, a quiet button at the bar's right)
closes the panel.

The **sidebar button** (`chrome.sidebar`) sits at the top bar's far right,
whatever the toolbar holds: a window frame with a pane at its right, in quiet
ink, the pane filled and the ink in the accent while the panel is open. It
and `ui.sidebar` (View > Sidebar, Alt+S) close the open panel, and otherwise
open it on the tab last in view, or on History when the panel has never been
open (`SidePanel::toggleLast`). The bar shows the button only where `ui.sidebar`
is registered. The engine readout (§4.1) sits just left of it.

The panel is **closed until asked** and never opens by itself, a selection
included. `ui.inspector` (View > Inspector, key I), `ui.browser` (View >
Browser, key B) and `ui.history` (View > History and command log, Ctrl+H)
each open the panel on their tab, swap to it when another tab is in view,
and close the panel when their tab is in view. A tab that is not in view
reads nothing: the history reloads, the inspector reads the selection and
the browser reads the scan cache and the favourites file when they come
into view.

Its left edge (`side.grip`) drags to set the width, 240 to 560 units, 340 by
default; a double-click restores the default. Whether the panel is open,
which tab is in view (remembered while closed) and the width are UI state:
`panels.side` in the sidecar, `{"visible", "tab", "width", "opened", "browser"}` (`opened`: shown at least once, for the
sidebar button's first-open tab)
(`browser`: the Browser tab's kind, "plugins", "chains", "files" or "media"), and so
part of a screenset. A field of the wrong type or a tab the panel does not have is
ignored. `panels.history` is still written (true while the History tab is
in view); a sidecar from before the side panel, with `panels.history` and
no `panels.side`, opens the panel on History when it was true.

**Browser** (`SideBrowser`, node `side.browser`). A row of kinds
(`side.browser.kinds`: **Plug-ins**, **Chains**, **Files** and **Media**, the one shown raised; a
click picks one, and with the row focused Left and Right do) over one page
per kind. It opens on Plug-ins, or on the kind `panels.side.browser`
names (a kind it does not have is ignored). A page
that leaves view gives up the keyboard, and the page shown reads its list
again when the tab or the kind comes into view. `ui.browser` puts the
keyboard in the shown page's search field; a panel restored on this tab
does not take it.

*Plug-ins* is the [plug-in browser](gui-editors.md#fx-window) as a panel's content
(`PluginBrowser::buildEmbedded`, node ids under `side.browser.plugins`):
the same search (`.search`), list (`.results`), favourites (`.fav`), rescan
(`.rescan`) and ordering, over the same scan cache and favourites file. It
has no title and no Close of its own. A row is the plugin's name with what
a stock plugin is, and at the right "stock", the vendor or "shadowed",
followed by "· VST3" for a VST3 plugin (the popup's id column tells the
formats apart; a panel's row has no room for it); the line under the list
(`.detail`) gives the selected plugin's id, as `fx.add` takes it. Enter in
the search, a double-click on a row or **Add** (`.add`) adds the plugin to
every selected track: one `fx.add` each, inside one transaction for
several ("Add FX"), so one undo step. The browser stays open with its
search as typed, and its status line (`.status`) says what happened:
"Added to *track*", "Added to *N* tracks", "Select a track first" when no
track is selected, or the command's message. **Add waits for a chosen
row** on every page: a page opens with no row chosen and its Add
disabled, so that a stray click cannot put the list's first row on every
selected track. A click on a row or the arrow keys choose one; a search
chooses its first hit, so typing and Enter still adds; with the search
empty Enter does nothing. The popup browser of a
strip's "+" is for one track and is unchanged (it opens on its first
row); it may be open at the same time.

*Chains* lists the saved FX chain presets (`fx.chain.list`; node ids under
`side.browser.chains`), by name with their size at the right ("1 effect",
"3 effects"), and a search by name (`.search`). Enter in the search, a
double-click or **Add** (`.add`) appends the chain to every selected
track's main chain: one `fx.chain.load {track, path}` each, inside one
transaction for several ("Load chain"), so one undo step and all of them
or none. The status line (`.status`) says "Loaded onto *track*", "Loaded
onto *N* tracks", "Select a track first" or the command's message. With
nothing saved the list's place says where chains come from (`.empty`: "No
saved chains yet. Save one with Save chain… in a track's FX window, and it
is listed here."); a search that finds nothing says "No chain matches."
Replacing a chain, deleting a preset and the input and take chains stay
with the FX window.

*Files* lists one folder (node ids under `side.browser.files`): its
folders first, in bold, then the files File > Import takes (`.wav`,
`.flac`, `.mp3`, `.mid`, `.midi`, whatever the case) with their type at
the right, each by name without regard to case. Hidden entries (a leading
dot) and other files are left out. Above the list are **Up** (`.up`, to
the folder above) and the folder's name (`.folder`); under it the status
line and the folder's path (`.path`), which loses its start, at a
separator, when it does not fit ("…/Loops/Drums"): the last folders stay
readable. The page starts in the
project's folder, or the user's home folder for a project not saved yet,
and stays where the user went; a folder that has gone falls back the same
way. The search (`.search`) narrows this folder and is cleared on entering
another. Enter, a double-click or **Add** (`.add`) on a folder goes into
it; on a file it imports the file as File > Import does (`item.add` on the
selected track, or on a new track named after the file when none is
selected, at the playhead; one undo step) and the status line says "Added
*file*" or the error. An empty folder says "No folders and no audio or
MIDI files here."; a folder that cannot be read says why and the listing
stays. Up from a root lists the roots as folders under the name
"Computer" where there are several (the drives on Windows); elsewhere Up
is disabled at the root. **Play** (below) hears an audio file first.

A file **drags into the arrangement** (`BrowserDrag::toPlace`): the chip
carries its name, and the place it would land is outlined, the lane of a
row that holds items or the empty space under the last row
(`Shell::fileTargetAt`; not the control panel, a buss or an automation
lane). The release there drops it as a file dragged in from outside the
app (`item.add` at the pointer's snapped position on that row, or on
a new track under the rows); a release anywhere else does nothing. A
folder does not drag.

*Media* lists the audio the project holds (node ids under
`side.browser.media`): one row for each of the session's media sources
, by its file's name without regard to case, with the
format and the length at the right ("WAV · 0:12"; "1:02:03" from an hour),
or "missing" when the file is not where the source says (looked for when
the list is read). MIDI sources are not files and are not listed. The page
reads the session when it comes into view and, while in view, at the
loop's next pass after the project's sources or its media folder change,
or another project opens (`SideBrowser::sync`). An edit that leaves the
sources as they were reads nothing and looks for no file: most edits are
of that kind, and a look is a file system call for each source. So a file
deleted or put back on disk shows in its row when the page next comes
into view or the project's sources next change, not before. A list that
comes out the same is left alone, and the chosen row stays chosen while
its source is listed; another project's list starts with no row chosen,
whatever its sources' ids. The search (`.search`) narrows it by name.
Enter in the search, a double-click or **Add** (`.add`) puts the media on
a track as the Files page does a file, through the same hook with the
source's file (`item.add` on the selected track, or on a new one, at the
playhead; one undo step): `item.add` finds the source by the file's hash,
so the project gains an item and no second source or copy. A row drags
into the arrangement as a file does. The status line (`.status`) says
"Added *file*" or the error. An empty list says nothing.

**Play** (`side.browser.files.play`, `side.browser.media.play`), beside
Add on the Files and Media pages, lets the chosen audio file be heard
before it is added: `audition.play` with the file's path (realtime.md,
ADR-0094), on the device's outputs 1/2, outside the project,
whether the transport is stopped or playing. It is disabled with no row
chosen, on a folder and on a MIDI file (there is no instrument to play it
on). While the file plays the button reads **Stop**, and the page's status
line says "Reading *file*…" until the file has been read and sounds, then
"Playing *file*"; for a file longer than the engine's cap (a number of
frames: ten minutes at 48 kHz, less at higher rates), "the first *m:ss* of
*file*" with the length the engine says it plays ("the first 10:00 of
*file*" at 48 kHz). Nothing plays on selection alone.

- The Browser stops it (`audition.stop`) at a second press; when another
  row is chosen or none is (a click, the arrow keys, a search, another
  folder); when the file is added or dropped into the arrangement; when
  another kind is shown; and when the Browser goes out of view (another
  tab, the panel closed).
- It ends by itself at the file's end, when the engine stops and when
  another project is opened. The Browser reads the engine's state once per
  pass of the loop (`SideBrowser::sync`, `AuditionPlayer::status`): the
  button reads Play again at the pass after the end, and the status line
  stops saying it plays.
- A file that something else plays in its place (an agent's
  `audition.play`) is not the Browser's: the button reads Play again and
  the other file is left playing.
- An error is said in the status line: the command's (`engine.stopped`,
  `audition.file`), or the engine's `audition.error` event for a file that
  could not be read after all.
- Play keeps its width as Stop, and Add beside it is as wide.

A row of the Plug-ins and Chains pages **drags onto a track**. A left press on a row that
moves more than four units (`ui::List::onDrag`, `List::kDragSlop`) starts
the drag (`BrowserDrag`): a chip with the plugin's or the chain's name
follows the pointer on the overlay layer (`browser.drag`), and the track
under it is outlined in the focus colour. A track is under the pointer on
its row of the arrange view, the control panel and the lane together
(`Shell::trackTargetAt`; not an automation lane or the ruler), or on its strip while the mixer is shown
(`Mixer::trackTargetAt`), the strip first. The release runs one `fx.add
{track, plugin}` or one `fx.chain.load {track, path}` on that track only,
whatever is selected: one undo step, and the page's status line says
"Added to *track*", "Loaded onto *track*" or the command's message. A
release anywhere else, and a cancelled gesture, do nothing. What is
dragged is the row the drag began on, even when the list changes under it
(a search, a rescan that finishes). Rack patches and the project's own
media are not in the Browser.

**Inspector.** What is selected, read from the selection and the session
each pass (`inspectorSubject`), and for one item the fields that edit it.
It executes a command only when a field is changed. A header:
a bar in the thing's colour (an item's as the arrange view draws it;
a track's own; none without one), its name in the title size
(`inspector.title`) and a line under it (`inspector.detail`):

| Selection | Title | Line |
|---|---|---|
| One item | Its name as the arrange view shows it, else "*track*'s item at bar *N*" (§4.1) | "Audio item on *track*", "MIDI item on *track*" or "Empty item on *track*" |
| Several items | "*N* items" | "On *track*", or "On *M* tracks" |
| One track | Its label | "Channel", "Buss" or "Master" |
| Several tracks | "*N* tracks" | "Selected together" |
| Nothing | "Nothing selected" | none: no hint text in an empty panel |

Tracks are shown when they were selected last or no item is selected, else
items. Ids the session no longer holds are left out.

**Item fields** (`inspector.item`, shown for one or several selected
items). Each change is one `item.set` per item and one undo step; the
inspector adds no command:

| Field (node) | Shows | Accepts | `item.set` |
|---|---|---|---|
| Name (`inspector.name`) | The active take's name; unnamed, the file's name as a placeholder | Any text | `name` |
| Start (`inspector.start`) | "3.1.000": bar, beat of that bar's meter, thousandths of the beat, each from 1 | "3", "3.2" or "3.2.500"; the third part is the digits after the beat's decimal point, up to three, so "3.2.5" is "3.2.500" and "3.2.005" five thousandths (`inspectorParseBars`) | `position` (beats) |
| Length (`inspector.length`) | "32 beats" | A number, with or without "beats" | `length` |
| Timebase (`inspector.timebase`) | Its track's setting, Beats, Time, or Beats, start only | A choice | `timebase` |
| Gain (`inspector.gain_db`) | "-3.0 dB" | A number, with or without "dB" | `gain_db` |
| Fade in, Fade out (`inspector.fade_in`, `inspector.fade_out`) | "0.400 s"; for a comp piece only at the comp's outer ends (its first piece's fade in, its last's fade out) | A number, with or without "s" | `fade_in`, `fade_out` |
| Crossfade (`inspector.crossfade`, `inspector.crossfade_shape`) | One selected piece of a comp with a seam between takes ([comps](session-model.md#comps)): the comp's crossfade, "0.010 s" (`views::compCrossfade`), and its shape, Equal power or Linear | A number, with or without "s" (0: a hard cut), or a choice | `take.comp` with the comp's spans (`views::compSpans`) and the new length or shape, for every seam; one undo step |
| Group (`inspector.group`) | One selected comp piece on a track grouped for edits whose comp the engine reads as differing from the group's (`views::compDiffersFrom`): "Differs from Close", the group's first track; no row when it is in step | read only | (the crossfade handle or the Crossfade field on the group brings it back in step; other comp gestures leave a differing seam as it is) |
| Mute, Loop, Lock (`inspector.mute`, `.loop`, `.locked`) | Cells, lit when on | A click | `mute`, `loop`, `locked` |
| File (`inspector.file`) | An audio item's file path, then its rate, channels and length | Read only | |
| Modulation (`inspector.item.modulation`), one item only, and only while a route reaches an FX of its heard take (ADR-0096 M5; `gui::modRoutesOfTake`) | As a track's Modulation row: a line per route ("Cutoff · Hickory (take)" and "~ LFO"), "N routes" past four | A click shows the route's source (§2) | — |
| Follow (`inspector.follow`), Bake (`inspector.bake`) | One item whose heard take is MIDI (ADR-0098 amended): None, Key or Chords, and a Bake cell, enabled while it follows. Key and Chords say why when they cannot be chosen: "(no key in the song here)" for a take with no context over a song with no key, "(needs a key in its context)" for one whose first key is unreadable | A choice: `take.set {follow}`, on a take with no context together with `context`, the song's key and chords under the item (`gui::takeFollowArgs`). Bake: `take.bake`, one undo step, and the status line says what it wrote | |
| Written in (`inspector.written_in`) | One item whose heard MIDI take has a context (ADR-0098 amended): the take's own key where its content starts, "D major" ("no key" when that point is unreadable), and the changes of key the item plays counted, "E minor, 2 changes": over the context beats its notes read, from its content start for its length × playrate with repeats unrolled, so points a split part or a left trim keeps outside that span are not counted (the roll's take row names them) | Read only | |

When the heard take plays audio, its speed and pitch follow
(`inspector.take`), each one `take.set` on that take:

| Field (node) | Shows | Accepts | `take.set` |
|---|---|---|---|
| Speed (`inspector.playrate`) | "1.000 x" | A number, with or without "x" | `playrate` |
| Pitch (`inspector.pitch`) | "0.00 st" | A number, with or without "st" | `pitch` |
| Keep pitch (`inspector.preserve_pitch`) | A cell, lit when on | A click | `preserve_pitch` |

An item with several takes lists them in its order (`inspector.takes`,
at most six rows before it scrolls), a take without a name as "Take *n*";
the heard take has an accent dot and bold ink. A click on another row is
`take.activate` and one undo step; the fields then show that take.

A text field applies on Enter and when it is left (a click elsewhere, a
change of selection, the tab or the panel going out of view): to the item
it showed, never to the next. Escape restores it, and unchanged text runs
nothing. Text that cannot be meant ("soon" for a start) and an edit the
command refuses (a gain above +24 dB) are reported through the status line
with the command's hint, and the field shows the session's value again.
Edits made elsewhere, an agent's included, show at the next pass, except
in the field being typed in. A locked item's fields are disabled, all but
Lock, under a line that says so. An item with no take cannot be named.

**Several items** show the fields they can share: Timebase, Gain, the
fades and the three cells. Name, Start, Length, the take settings, the
take list and the file are for one item only. A field shows the value all
of them have, and is empty with the placeholder "mixed" when they differ;
a cell is lit when all have the state on. An edit runs `item.set` on each
inside one transaction (`Dispatcher::transact`, labelled "Item gain" and
so on): one undo step, and all of them or none when the command refuses
one. With any of them locked the fields are disabled; Lock then locks the
ones that are not (a locked item refuses to be locked again), and a second
click unlocks them all.

**Track fields** (`inspector.track`, shown for one or several selected
tracks), each one `track.set` per track, several in one transaction:

| Field (node) | Shows | Accepts | `track.set` |
|---|---|---|---|
| Name (`inspector.track.name`), one track only | The stored name; unnamed, its label as a placeholder | Any text | `name` |
| Colour (`inspector.track.color`) | The eight track colours as swatches and an empty square for none; the colour all of them have is ringed | A click; or, with the row focused (Tab), Left and Right (Home, End) to move a focus ring that starts on the tracks' colour, and Enter or Space to pick | `color` |
| Volume (`inspector.track.volume_db`) | "-6.0 dB", or empty and "mixed" | A number, with or without "dB" | `volume_db` |
| Pan (`inspector.track.pan`) | "-30 %" (negative is left), or empty and "mixed" | A number, with or without "%" | `pan` |
| Modulation (`inspector.track.modulation`), one track only, and only while a route moves something of it (its controls, its effects' parameters, its sends'; `gui::modRoutesOfTrack`) | A line per route, boxed as a field: the parameter as its lane names it and, after it in `signal-cv`, "~ LFO" (its source, `gui::modSourceName`; "(off)" after a disabled one, whose mark is dimmed in `ink-faint`, as "N routes"'s is when all are off). Past four routes, one line, "5 routes" | A click on a line shows its source in the rack window (§2, `ui.modulation.source`); on "N routes", a menu of them, each doing the same | — |
| Notes (`inspector.track.notes`), one track only | The track's notes, five lines in view, under its label and as wide as the panel, with a rule around it | Any text over several lines (a `TextArea` without line numbers: Enter is a new line, long lines scroll, they do not wrap). Ctrl+Enter or leaving the field applies it; Escape puts back the track's | `notes` |

Inputs, outputs, sends and record settings stay where they are (the track
row, the mixer strip and the routing matrix).


## 5. Agent panel (removed)

The app has no built-in agent (ADR-0043). Agents drive it from an external
harness through the MCP server ([command-bus.md](command-bus.md#mcp)), with the same commands,
origins, undo history and branches. UI files that still carry `panels.agent`
load; the key is ignored.

## 6. Actions, keys, toolbars, menus

On macOS every Ctrl shortcut and pointer gesture below uses Command; labels
show Cmd, and Option is Alt. The portable `kCtrl` bit means this primary
modifier, while physical Control uses `kSuper` on macOS. Keymap documents
accept Ctrl and Cmd as primary aliases; Super retains the secondary bit.
Cmd-Q and application-menu Quit use the normal clean shutdown path. Linux and
Windows retain Control shortcuts. No custom native menu hierarchy is supplied.

- **Actions** = a command plus bound arguments (and optional argument
  prompts), named and searchable. The registry's commands generate the base set.
  Context-dependent arguments such as "selected tracks" resolve at invocation.
- **Actions list** (`?`): fuzzy search over names, descriptions and
  commands; shows every key bound to an action (menus show only the
  first); runs, binds (Ctrl+B, then the chord), adds to
  toolbar/menu (Ctrl+T, Ctrl+M), and learns a MIDI control for it (Ctrl+L:
  the [learn dialog](gui-editors.md#fx-window) with the CC mode and input choice, and soft
  takeover for a "(MIDI CC)" action that sets a value from a knob's
  position: the selected tracks' volume and pan, the master's volume and the
  playrate; with it, an absolute knob moves each value only once it reaches
  it, per track). The list shows
  a bound control after the keys. A press (note on, CC above 0, program
  change, an encoder step) runs the action once; the "(MIDI CC)" actions
  follow the value instead — the selected tracks' volume (the fader's
  travel) and pan (an encoder step is 1 %), the master's volume, a beat
  jog of the play cursor, the master playrate (§4.1), the **last touched
  send** (the level or pan the routing matrix moved last; soft
  takeover per send), and the **last touched
  parameter** (the plug-in parameter edited last in the FX window or a
  plug-in's own editor; a knob takes over softly, an encoder at once; the FX
  window's tab row names it) — one undo step per movement. Other actions,
  the registry's commands among them, receive no value: when the learn
  dialog hears a knob or fader (an absolute CC or pitch bend sending more
  than two values) for one of them, it warns that the position is not passed
  on and names the "(MIDI CC)" action that follows it, if there is one
  (`transport.playrate.set` → Transport: playrate (MIDI CC)). A control drives one
  action (learning it for another moves it); the bindings are user settings
  in `controls.json` (`supple.controls/1.0`: `{bindings: [{action, midi,
  mode, soft_takeover}]}`, beside the keymap; `soft_takeover` is written only
  when true). Its keys work with the focus on the search
  field or on the list (after a click on a row), where typing goes on
  searching. A new binding goes to `global`; an `arrange` binding on the same
  keys gives way (the arrange view looks there first), and the hint names
  the action that had them. **Reset keys…** (also the action
  `ui.keys.reset`) asks first, then restores every default binding and saves
  a keymap file without changes. Selected-item actions cover the take
  features: explode onto tracks or in sequence, render with FX as a new take,
  in place or in place deleting the FX (`item.apply-fx:delete-fx`), delete the
  heard take, show all takes (`ui.item.takes`).
- **Keymaps:** per context section (global, arrange, MIDI editor, mixer,
  FX window, text field), chords allowed, conflicts shown in the editor. A
  key looks in `text` while a text field has focus, in `midi`, `mixer` or
  `fx` while the pointer is over that panel (else while the focus is inside
  it: the pointer is over the bars or outside the window), then in `arrange` (its defaults
  edit the shared selection) and `global`, innermost first
  (`gui::keySections`). So a key acts on what is under the pointer: Delete
  over the arrange view removes the selected items even while the MIDI
  editor has the focus. Stored as
  canonical JSON in user config; defaults close to REAPER's common keys
  where they are not proprietary assets (key choices are not copyrightable
  expression; no REAPER files are copied). Among the defaults: Space
  play/stop, R record (also Ctrl+R), L loop, Delete or Alt+C deletes the
  selection (items, tracks or points; notes over the MIDI editor), Ctrl+M or
  Alt+D the mixer, Alt+S the side panel,
  Alt+E the MIDI editor on the item it had last (else the clip picked in the
  launcher, an audio clip included, else the selected or first MIDI item;
  nothing without one). Space is never a button's: buttons and
  toggles take Enter, so Space after a click still plays or stops, and a
  rename that ends gives the keys back to the shortcuts.
- **Prompts:** an action run from a menu, the toolbar or a key that still
  needs typed arguments the selection does not supply opens the same form
  as the actions list.
- **Toolbars and menus:** built from actions; customizable; stored in user
  config (`menus.json`, supple.menus/1.0). Edited in the app: Ctrl+T in the
  actions list puts the selected action on the toolbar (or takes it off),
  Ctrl+M adds it to a menu or removes it; a toolbar button's right-click menu
  moves or removes it, or resets menus and toolbar. The default top-level
  menus end with Project, then Help. Loading an older `menus.json` appends
  Help if absent; existing custom menus, toolbar and explicit Help edits remain.
  A saved file lists the default actions it has seen (`known`); on loading,
  a default action added since takes its default place in its menu and the
  toolbar (after the nearest default before it that the list holds), and one
  the user removed stays removed. A file from before `known` is taken to
  know every default but those added since (View → Racks, `ui.rack`; the
  Project menu's pan law entries and **Timecode…**; the sync settings).
  The default toolbar is undo, redo and the actions list: adding a track
  (`track.add:channel`, still in the Track menu) and the racks (`ui.rack`,
  still in View) moved to the track panel's header. So a file from
  before `known` gains Racks in View only; a saved toolbar that still
  matches a previous default moves to the new default, while any customized
  toolbar keeps what it lists (Add channel or Racks included) until the user
  removes them or resets menus and toolbar.
  An action may carry an `enabled` predicate over the selection context; its
  menu entry is greyed while that is false (the predicate is checked when the
  menu opens). It may also carry a `checked` predicate, which ticks its entry
  (checked when the menu opens). The Project menu's defaults are the three
  item timebases (`project.timebase:*`, the project's ticked), a separator,
  the project's pan law (`project.pan_law:0`, `:-2.5`, `:-3`, `:-4.5`, `:-6`,
  the current one ticked; each keeps the boost) and **Gain compensation
  (boost pans)** (`project.pan_law.boost`, a toggle), each one
  `project.set {pan_law}` (ADR-0066), then a separator and **Timecode…**
  (`ui.project.timecode`): the project timecode dialog (§4.13). The Item menu's entries are built when it opens
  (`itemBarMenu`, § Menus under arrange items); action ids a user adds to it
  follow them after a separator. Loading a `menus.json` drops the item ids
  older defaults listed there (and `ui.midi.new`) from its Item list, as the
  two item menus now hold them, and the track edits from its Track list
  ([track panel](gui-arrange.md#track-panel)).
  **Mix to new track** (`ui.item.mix-to-track`, `item.mix-to-track` on the
  selected items, engine.md) is greyed without selected items; progress and the result show in the status line as for
  Consolidate items, and only one such background item job runs at a time.
- **Help** provides five app-local actions (not engine command-registry entries):
  `ui.help.crash_reports` (first, the crash report viewer below), `ui.help.skill`,
  `ui.help.skill_link`, `ui.help.mcp`, `ui.help.agent`.
  **Download skill…** and **Download skill link…** open the native folder
  picker directly, with no preset destination or intermediate panel. The chosen
  folder receives `<slug>/SKILL.md` and the rest of the bundled `host::skillDir()`.
  Copies are independent; links follow this installation's updates (a directory
  symlink on Linux/macOS, a native directory junction on Windows, requiring no
  administrator or developer mode). Skill links from temporary macOS App
  Translocation paths are refused until the app is moved and restarted;
  independent skill copies remain available. Existing skill folders or links
  require an explicit Replace click. Files and folders without SKILL.md are
  refused, as are destinations within, identical to, or containing the source
  skill.
  Preparation happens on a worker before replacement; a failed publication
  restores the previous target. Cleanup explicitly removes symlinks and Windows
  reparse points as links, including links inside temporary or previous exports;
  it never relies on recursive removal following platform-specific link rules.
  Success and actionable failure appear in a compact result dialog.
  **MCP server…** displays copyable absolute commands for this running copy's
  adjacent `<slug>-mcp` and `<slug>-engine --mcp`, with build-tree fallback
  (`mcp/` and `host/engine/`). A development `.app` under `daw/gui/` uses
  the same fallback when the inferred build root contains `CMakeCache.txt`;
  adjacent helpers always take precedence. It includes common `mcpServers`
  JSON, stdio instructions, app-first startup, automatic reconnect and
  `--instance NAME`.
  **Connect an agent…** offers Claude Code, Codex, Hermes, Antigravity
  (`help.agent.antigravity`, the `agy` CLI) and Pi (`help.agent.pi`, the `pi`
  CLI), with a copyable registration
  command and Connect. Claude Code uses user scope; all use the current MCP
  executable. Antigravity runs `agy mcp add <slug> -- <mcp>`, which adds or
  updates the entry, so no list check precedes it. Pi runs its built-in
  `pi mcp add <slug> -- <mcp>`, which writes the global
  `<pi agent folder>/mcp.json` and silently replaces a same-named entry, so
  Connect first reads that file and reports an existing `mcpServers.<slug>`
  instead of running the command (a missing or unparsable file goes to Pi,
  which reports a bad file itself). Pi's agent folder is
  `$PI_CODING_AGENT_DIR` (a leading `~` expanded as Pi does), else
  `~/.pi/agent` (`%USERPROFILE%\.pi\agent` on Windows); Connect also looks for
  Pi's installer launcher in its `bin` folder. Connect searches PATH, common user install
  folders, and the login shell on POSIX (including Finder launches). Windows
  searches `.exe`, `.cmd` and `.bat`; npm shims run through a temporary batch
  file with percent expansion escaped and delayed expansion disabled. The
  copied Windows command is for PowerShell. Child processes run off the UI
  thread with captured stdout/stderr, a 30-second deadline, bounded output,
  cancellation on shutdown and owned process-tree cleanup. Hermes receives a
  single blank response to enable discovered tools, but declines overwrites.
  Codex checks its structural `mcp list --json` result for an existing
  registration before its add command can replace it.
  Temporary macOS App Translocation paths block MCP/agent command copying and
  Connect. The panels explain how to move the app to Applications and restart.
  JSON preserves its copied indentation; command tokens are quoted only when
  the platform shell needs it.
  Connect also links the bundled skill as `<slug>` in the harness's user skill
  folder, shown in the dialog before Connect: Claude Code
  `<$CLAUDE_CONFIG_DIR or ~/.claude>/skills`; Codex `~/.agents/skills`, also
  checking its deprecated `<$CODEX_HOME or ~/.codex>/skills`; Hermes
  `<$HERMES_HOME or ~/.hermes>/skills`, `%LOCALAPPDATA%\hermes\skills` on
  Windows; Antigravity `~/.gemini/config/skills`
  (`%USERPROFILE%\.gemini\config\skills` on Windows); Pi
  `<pi agent folder>/skills`, also checking the shared `~/.agents/skills` it
  scans. The variables come from
  the app's own environment (a Finder or
  desktop launch may not see ones set only in a shell profile); relative values
  are ignored. The folder is created when missing. An existing `<slug>` entry
  in any of those folders is never replaced: a link to this copy's skill
  reports "Skill already installed"; another skill or link, or a non-skill
  entry, is reported and left in place (Download skill link replaces it). The
  link is made like Download skill link's and is attempted whatever the
  registration outcome, but not when the harness CLI is missing. Help
  paragraphs measure at the panel's inner width, so wrapped lines keep the
  buttons inside the panel.
  Panels fit their contents; longer operation output scrolls. The dialog reports
  exit status, the skill outcome and an output excerpt, including
  existing-registration outcomes; a missing harness leaves the command
  available to copy. Other clients get the skill through the two Download
  actions.
- **Mouse modifiers:** a map per context — item drag
  (move, copy, slip; each also off the grid), item edge (trim, stretch), item
  click (select, toggle, extend), automation item edge (stretch, loop), fade
  handle, the top of a comp's seam included (drag, cycle shape), empty-lane drag (select, add), automation lane
  (edit, toggle, delete), ruler markers/regions
  (move, remove), tempo points (toggle ramp), and the wheel over the TCP
  (`tcp.wheel`) and the arrangement's lanes and ruler (`arrange.wheel`):
  scroll the tracks, scroll in time, zoom in time, resize all track heights;
  and over the MIDI editor (`midi.wheel`: scroll the pitches, scroll in time,
  zoom in time, zoom the keys and rows) —
  from each modifier combination to a behaviour. The defaults are the built-in gestures;
  `mouse.json` (supple.mouse/1.0, only what differs) overrides them, and
  Edit > Mouse modifiers edits the live map. The wheel's zoom anchor is not
  here but goes with the [follow mode](gui-arrange.md#time-zoom-and-follow); a saved `wheel.zoom` context
  (its former single setting) is ignored on load.
  TCP wheel defaults are plain scroll, and Ctrl and Alt resize all; over the
  lanes Alt resizes too, so Alt+wheel resizes every track wherever the pointer
  is over the arrange view. Each modifier combination can be rebound.
  Saved `zoom_height` bindings are ignored on load, retaining current defaults
  and unrelated customizations without changing the mouse file schema.
- **Settings files:** the keymap, controls, menus, mouse modifiers, favourites,
  appearance and preferences are read with `json::loadConfig` (core-json.md, "Settings files"): an entry
  the app cannot use is skipped and the rest applies; a file that is damaged or
  from a newer version leaves the defaults. Each such file is kept as
  `<file>.bak`. At start the status line and a line above the settings in
  Preferences (`prefs.file.note`) name the files and the first problem of each
  (`Notices::settingsNotice`); the log has every problem.
- **Preferences** (Edit > Preferences…): app-wide settings, never project
  state, in `preferences.json` (supple.preferences/1.12). `PreferencesStore`
  holds them while the app runs: `change` saves the edited values, then applies
  what changed to the engine; a value out of range or a failed save changes
  nothing. The default monitoring of new channels (off, on — the default — or
  auto; it sets `EngineApp::defaultMonitor`, so the agents' track.add follows it
  too), and
  a way into the mouse modifiers.
  The dialog is in sections, each a heading over a rule
  (`prefs.section.<name>.title`). **Workspace** offers **Top** and **Bottom**
  for the transport bar (§4.1). The host stores this with appearance (§7).
  Next come **Audio** (the audio device), **Recording
  and import** (Input monitoring on new tracks, Record over an item, Copy
  imported audio),
  **Plug-ins** (Third-party plug-ins run), **Editing** (Mouse modifiers) and
  **Advanced** (Audio processing threads, Hybrid CPU scheduling, Lock memory, Keep
  CPUs out of deep idle). Advanced (`prefs.advanced`) is closed until its **Show** is clicked
  (`prefs.advanced.toggle`, then **Hide**); the dialog grows to hold it,
  up to what the window leaves a popup (its height less 16 units): past
  that the settings scroll under the heading and its Close, which stay in
  place (`prefs.scroll`, a `ui::ScrollView` whose height follows its content
  up to `layout.maxHeight`, set by the dialog's column from the room it is
  given; the wheel or its bar). A window resized while the dialog is open
  is followed. It
  stays as it was left while the app runs, and opens by itself when one of
  its four settings is not at its default, so that a setting in force is
  never out of sight. Whether it is open is not saved. Lock memory and
  Keep CPUs out of deep idle act on Linux only: there their notes give the
  caution and how to allow each. On macOS and Windows each row is hidden
  while its setting is off (`PreferencesDialog::showsLinuxOnly`); a setting
  that is on shows its row, so that it can be turned off, with one line in
  the notes' place: "Linux only: on this system it has no effect."
  (`memoryNotes`, `idleNotes`).
  **Audio processing threads** is an advanced live/background
  override: Automatic (default) or a limit per pool including its submitting
  thread; Limit 1 is serial. The menu
  offers 1, 2, 4, 8, 16, 32 and 64; `audio_threads` accepts any integer 1..64,
  with 0 meaning Automatic. Automatic uses the capacity derived from the CPUs
  the process may run on, graph-aware participation and adaptive live-helper
  sizing (realtime.md, ADR-0023, ADR-0024, ADR-0114). A note, shared with the
  row under it, says it applies on the next engine start; changing it never restarts playback immediately.
  The limit applies independently to each pool, not total process threads;
  offline export keeps its separate thread setting. Version 1.0 files remain readable; missing `audio_threads`
  means 0. Saves use the current preferences schema. Invalid types/ranges return
  `preferences.audio_threads` at `/audio_threads` with a corrective hint;
  a failed save leaves the effective and displayed thread setting unchanged.
  **Hybrid CPU scheduling** (`prefs.hybrid.set`) sits directly under it, with a
  menu (`prefs.hybrid.menu`) of **Automatic (where supported)**, the default,
  and **Leave to the operating system**. Automatic prefers performance cores
  for live work on supported Linux and Windows hybrids. On macOS, it uses
  the device workgroup's recommended width for automatic live processing.
  Both choices preserve the audio thread priority policy and the user's
  explicit thread limit. The row shows the saved choice on every platform.
  While audio runs, the note
  below the row identifies which policy is active. It also explains when
  changes to the two thread settings take effect. The optional boolean
  `hybrid_scheduling` in `preferences.json` (realtime.md, ADR-0120)
  defaults to true for older files. The dialog calls `EngineHost::setHybridScheduling` at
  start-up and on each choice. It takes effect on the next engine start and
  never restarts playback. Other types return `preferences.hybrid_scheduling`
  at `/hybrid_scheduling` with a corrective hint, and a failed save leaves the
  effective and displayed choice unchanged.
  **Lock memory (mlockall)** is off by default, saved as the boolean
  `lock_memory`. Both 1.0 and 1.1 files remain readable; an absent field means
  false. Other types return `preferences.lock_memory`, `/lock_memory`, and
  "use true or false". The option applies on successful engine start or
  immediately when toggled while running. A failed save preserves the previous
  choice, following the existing audio-thread setter. A failed OS application
  keeps the saved/requested choice On with a failed effective note and errno
  plus a corrective hint. The row uses the same small grey left-column label
  and wide right-column On/Off button as the other preferences. Its two short
  caution lines explain RAM pressure, sample-library/stack failure, host-only
  scope and that turning it off also drops plug-in locks (realtime.md, "What
  the process asks of the system"); a third says how to grant the permission it needs
  (unlimited memlock for the user or group in `/etc/security/limits.d/*.conf`).
  The status note appears only for pending intent
  ("Applies when the engine starts"), effective locking ("Locked") or failure;
  Off has no duplicate note or reserved space. Notes refresh on opening/toggling
  and model/service notifications; the dialog height follows visible
  content. Canonical saves
  preserve existing monitoring/thread values; no project format changes.
  **Keep CPUs out of deep idle** is separately off by
  default, persisted as boolean `prevent_deep_idle` in the same canonical
  file. Missing fields (including in 1.0/1.1 files) mean false; invalid
  types report `preferences.prevent_deep_idle` at `/prevent_deep_idle` with
  "use true or false". It uses the same save/intent/effective-state pattern
  as memory locking. The active note says "Requested: 20 µs", or "Held while a
  bridged plug-in plays live: 20 µs" when the request is held without the
  option (ADR-0086, Linux); failures show
  errno and a corrective hint; Off has no status note. This row uses the same
  label/button columns as the others. Its single small caution line says the
  request affects system idle while the engine runs and may increase power,
  heat and fan noise; a second says how to grant write access to
  `/dev/cpu_dma_latency` (a udev rule granting read/write access to the
  user or the audio group). Disable or
  engine stop releases only the owned request; transport stop retains it.
  Notes refresh through the existing GUI service flow. No preference test
  opens the actual latency device for writing.
  **Render folder** (1.3): the render dialog's folder choice (§4.8), an
  absolute path saved as the optional string `render_directory` and applied
  to `EngineApp::setRendersDir` at once and on every start. Absent (and in
  1.0–1.2 files) it means the default media folder; anything other than an
  absolute path reports `preferences.render_directory` at
  `/render_directory`. It is app-wide by design (ADR-0055): no command or
  project field sets it.
  **Open render folder when done** (1.6): the boolean `render_open_folder`
  (absent, and in older files, false; other types report
  `preferences.render_open_folder`), set from the render dialog's After
  render section.
  **Record over an item** (1.11, ADR-0103; `prefs.stack.set`): **New take**
  (the default: a pass that starts inside an item is a take of it, heard where
  it was recorded) or **Layer on top** (laid as a new item), from a menu
  (`prefs.stack.menu`); saved as the boolean `stack_recorded_takes` (absent,
  and in older files, true; other types report
  `preferences.stack_recorded_takes`) and applied to
  `EngineApp::setStackRecordedTakes` (what `record.set {stack_takes}` sets)
  when the dialog is made at start-up and on each choice. The engine keeps
  it only while it runs, so the GUI is its keeper. The row shows the engine's
  setting: an agent's `record.set` appears there and is not saved.
  Every warning of a recording's commit (`record.stack_skipped`,
  `record.stack_group`, `record.take_beyond_item`, and any other the engine
  sends as a `record.warning` event, ADR-0103) goes on the status line,
  whatever ended the recording: a key or button, an agent, a MIDI controller
  or the engine halting. The app hands each batch of engine events to
  `gui::recordingNote`, which joins the messages of its `record.warning`
  events, each once, by "; " (`StatusNote`). A `record.error` in the
  same batch comes first ("Recording failed: …"), and the warnings follow it
  after "; ": they never replace it. While audio is being prepared the line
  says so first, then the note.
  **Copy imported audio** (1.4): On by default, saved as the
  boolean `copy_imported_media` (absent, and in older files, means true;
  other types report `preferences.copy_imported_media`) and applied to
  `EngineApp::setCopyImportedMedia` at once. A note says the project then
  keeps working if the original file moves or is deleted.
  **Third-party plug-ins run** (1.9, ADR-0081): In the app (default), In a
  shared bridge process, or Each in its own process; saved as
  `plugin_isolation` (`in_process`, `shared_bridge` or `dedicated`; absent,
  and in older files, means `in_process`; other values report
  `preferences.plugin_isolation`) and applied to
  `EngineApp::setPluginIsolation` at once. It places a plug-in left on
  `inherit` as its instance is made (adding it, opening a project,
  `fx.restart`): one already running stays where it is. Stock plug-ins stay
  in the app, and a plug-in's own isolation wins. A note says so.
  **Remembered load choices**: `plugin_overrides`, written by the safe-load question
  (below, "Safe-load question") and read back by it. The last section of the dialog is its list, "Plug-in choices": a heading
  in bold `small` over a rule with the count in quiet `caption` after it and a quiet **Forget all** at
  its right (only with rows), then one row of 24 to a choice on the form's grid: the plug-in in bold
  `ink` with its maker and version after it in `ink-quiet` on one line ("Unknown plug-in" when no
  name was recorded), what was chosen in `ink` where the other rows' controls start ("In a
  separate process", "Disabled", "Normally"), and a quiet **Forget** at the right edge. With none,
  one quiet sentence says nothing is remembered. More than six rows scroll. Forgetting is
  saved at once (`PreferencesStore::change`) and takes effect the next time a project
  opens: the plug-in is asked about again if a report still points at it.
  **Audio device** (1.5): the row shows the audio system, output device,
  rate and buffer, and opens the audio device dialog (also Edit > Audio
  device…, action `ui.audio.device`). Saved as the `audio` object:
  `backend` (`jack`, `portaudio` or `dummy`; absent: JACK on Linux, the
  native device elsewhere), `host_api` (absent: WASAPI where it lists
  devices, else PortAudio's first), `output_device`, `input_device`
  (exact names; absent: the host API's defaults), boolean `record`, `rate`
  (0: the device's or graph's own; up to 768000), integer `block` (16..4096)
  and boolean `force_graph`. Absent (and in older files) it means the
  defaults; a wrong value reports `preferences.audio` at `/audio/<field>`
  with a hint. The dialog's rows are menus: **Audio system** (JACK (PipeWire)
  on Linux; each PortAudio host API that lists devices — Core Audio, Windows
  WASAPI, ASIO — on macOS/Windows; and Dummy (no device)), **Output device**
  and **Input device** (native only: System default or an exact device; the
  input also None (playback only); ASIO uses the output device both ways),
  **Sample rate** (the device's or graph's own rate, or 44.1–192 kHz),
  **Buffer size** (32–2048 frames, with milliseconds) and, for JACK,
  **PipeWire graph** (Request, shared with other apps, or Force). A short note
  explains what the choices mean on that system. Status lines read
  `EngineHost::device()` to show the running backend, rate, block, device
  period and output latency, a needed restart ("The device changed or went away.
  Restart audio."), or why audio is stopped. MIDI devices plugged in or taken out
  while audio runs are used from its next start (`midi_devices_changed`): the
  status line says so once a run ("MIDI devices changed. Restart audio to use
  them (Edit > Audio device…)."), and the dialog's status as long as it holds. While running cleanly, the status
  appends `Callback load (99th percentile)` since engine start, either
  "pending." before any quantum runs or the rounded percentage of buffer time
  (saturating at "200% or more") and the count of callbacks over budget. Both
  figures compare callback duration against the frame budget and track overruns
  independently from audible dropouts. Restart audio and Stop audio buttons
  follow. For the native device the
  heading has **Refresh** (`AudioDeviceDialog::rescan`), which lists the
  devices again: PortAudio sees a device plugged in since only when nothing
  holds it, so a running engine is stopped (`engine.stop`), the devices
  listed (`engine.devices`) and the engine started again (`engine.start`)
  the way it last started: one that came up on the defaults because the
  saved device was refused at app start falls back again, and runs on the
  saved device once that is back;
  audio stops for a moment, which its hover hint says. A stopped engine is
  only listed for. While recording it is disabled, its hint "Refresh is off
  while recording", and refused (`audio.recording`); likewise while a
  launcher capture is armed or running, which the stop would cut short
  ("Refresh is off while the launcher captures", `audio.capture`,
  `CaptureControl::lit`). A kept take does not hold it: the stop keeps the
  take, and the pane commits it. The hint is said in the status
  line on hover. A refused start shows
  why in the dialog's status and the status line, the
  engine left stopped and the dialog open with the fresh list. Every error
  the dialog shows (a refused start, a choice, Restart audio, Refresh, the
  native device list) is in the dialog's own words, by the table of audio
  device errors below: what went wrong, and what to do next where that alone
  gives no step, chosen by the audio system and the error's code and path.
  An error with no row shows the engine's message alone, as a sentence. A
  command name or the engine's hint, written for command callers, never
  shows; the full error with its hint goes to the log (stderr). The status lines wrap at plain spaces only; a number and
  its unit are joined by a no-break space ("48000 Hz", "0.0 ms"). Each choice is saved, then a
  running engine (or one whose start failed) restarts with it at once; a
  stopped one stays stopped. A restart keeps the fallback the last start had:
  after the app came up on the defaults, a choice the device refuses (the
  saved device still missing, a rate it refuses) runs on the defaults again,
  so audio is not stopped by a change of rate or buffer. The dialog's status
  and the status line say it in the dialog's own words, as sentences, never
  with a command name or an agent's hint: "The output device "Interface" was
  not found. Audio is running on the default device. The choice is kept for
  when it returns." (a case of the table says its cause there; any other
  refusal: "The saved choice was refused: <message>."). The defaults leave the rate to the device: when
  the engine runs at another rate than the one chosen, the note names the
  engine's rate, "… on the default device at 48000 Hz.", and the chosen rate
  stays saved for when the device returns. The rows show the saved choice;
  the row a missing device's error points at reads "Interface (not found)"
  ("System default (not found)" for a missing default; an ASIO driver's
  input error marks the output row, its one device) until a start finds it.
  With both named devices missing, the input is reported: it opens first. The native input opens all its channels up to
  32. At app start a refused saved choice retries the backend's defaults; the
  saved choice is kept. A failed start, or that fallback, opens the dialog,
  whose status says why (stderr is not seen from Finder or a desktop entry). engine.start receives the mapping
  (`engineStartArgs`): an explicit rate, or for the native device the output
  device's own rate; for JACK, `force_graph` only when forcing.

**Audio device errors** (`errorWords`, audio_device.cpp). The words key on
the engine's error code, which carries the cause
([devices](devices.md#when-it-doesnt-start)), and the audio system; the error's path only says which device.
No message text is compared. The audio systems are JACK (Linux, through
PipeWire), Core Audio (macOS), WASAPI in shared mode and ASIO (Windows), and
Dummy, which opens no device and has no rows; no ALSA and no WASAPI exclusive
mode are built. "Choose another audio system" is said only when the Audio
system menu lists another one with devices, never for Dummy alone. *X* is the
device asked for: an ASIO driver is one device for input and output; an
unnamed device is "the default input (output) device", "No ASIO device" on
ASIO, never `""`. The row the error points at is marked: "(not found)" on
the device's row (an ASIO driver's: the output row), "(no inputs)" on the
input row.

| Cause (code) | Audio system | The dialog says |
|---|---|---|
| `backend.unavailable` | JACK | The JACK library is missing or incomplete. Install PipeWire's JACK support (pipewire-jack) or JACK, then Restart audio. |
| `backend.driver` | JACK | The JACK server did not answer. Start PipeWire with its JACK support (pipewire-jack), or a JACK server, then Restart audio. |
| `backend.open` | JACK | The engine's message (a port or the activation refused), then: Restart audio; if it fails again, restart PipeWire or the JACK server. |
| `backend.driver` | ASIO | The ASIO driver did not start. If another app is using it, close that app; check that the interface is connected; then Restart audio. |
| `backend.device.not_found` | Core Audio, WASAPI | The output (input) device "*X*" was not found, or: The default output (input) device was not found. Choose another device, or Refresh once it is connected. |
| `backend.device.not_found` | ASIO | The device "*X*" was not found, or: No ASIO device was found. Choose another device, or Refresh once it is connected. |
| `backend.device.no_inputs` | Core Audio, WASAPI, ASIO | The input device "*X*" has no inputs (ASIO: The device "*X*" has no inputs). Choose another input device, or None (playback only). |
| `backend.device.ambiguous` | Core Audio, WASAPI, ASIO | More than one device is named "*X*". Rename one in the system's sound settings, or choose another device. |
| `backend.device.channels` | Core Audio, WASAPI, ASIO | The input (output) device has too few channels. Choose another input device, or None (playback only) / Choose another output device. |
| `backend.device.invalid` | WASAPI | The device could not be opened. Another app may be using it in exclusive mode, or it was disconnected: close that app or reconnect it, then Restart audio. |
| `backend.device.invalid` | Core Audio, ASIO | The device could not be opened. It may have been disconnected: reconnect it or choose another device, then Restart audio. |
| `backend.host_api.not_found` | Core Audio, WASAPI, ASIO | The audio system "*X*" was not found. (Choose another audio system., when another is listed) |
| `backend.rate` | Core Audio, WASAPI | The device does not run at *N* Hz. Choose another sample rate, or the device's own rate. (No rate chosen: The device refused the sample rate.) |
| `backend.rate` | ASIO | The device does not run at *N* Hz. Choose another sample rate, or check that the interface is connected. (No rate chosen: The device refused the sample rate. Check that the interface is connected.) An absent interface reads as a refused rate on ASIO. |
| `backend.busy` | Core Audio | The device is in use. Another app has taken it over: close that app, then Restart audio. |
| `backend.busy` | ASIO | The ASIO driver is already open in this app. Restart audio. |
| anything else (`backend.open` off JACK, `backend.config`, `backend.unsupported`, `engine.*`, `backend.driver` off JACK and ASIO, `backend.busy` on WASAPI, which never reports it) | any | The message alone, as a sentence. |

A test walks engine.start's registered `backend.*` codes: each has words for at
least one audio system, or is listed as the message alone (`backend.config`,
`backend.unsupported`), so a new or renamed code without words fails.

## 7. Visual identity

[ADR-0158](../decisions/0158-workspace-designs.md) defines four built-in designs
and one transport bar in every design. Four rising mint blades on graphite identify the
desktop icon. `tools/gui/mockups.py` builds a project over MCP and runs the
native application offscreen to show the same work in each design.
To reproduce the four live mix previews linked from the manual, build the dev preset and
run `tools/gui/mockups.py --out build/gallery --view playback --size 1600x1080`.
Meters and play position are live, so the last frame can vary by run.
Omit `--view` to capture the other panels and editors too. Add
`--transport bottom` to place the transport below the work area.
The capture tool uses its own profile inside the output directory.

The README uses the same demo projects. Its opening image shows Nocturne
with the mixer and plug-in browser open in Slate. The Ochre image arranges
the native music and rack window captures over Instruments with the launcher
open. The four-way comparison joins matching slices of the same Glass arp
MIDI edit in Slate, Linen, Ochre and Ion.

| Design | Surface and type | Transport and material |
|---|---|---|
| Slate | Graphite, mint, Inter | Raised keys, inset counter, solid clips and contrasting waveforms |
| Linen | Cream paper, blue ink, Fraunces headings | Ruled counters, square keys and lightly tinted clips |
| Ion | Midnight violet, lime, monospaced headings | Round keys, outlined clips and bright notes on dark surfaces |
| Ochre | Walnut, parchment, burnt orange | Bevelled keys, calibrated dials, copper faders and tape labels |

**Switching.** View > Appearance… (`ui.theme`) opens the chooser. Its
miniatures show the current transport placement in all four designs.
Initial focus is on the current design. Arrow keys move between choices.
Enter or a click applies the choice and closes the chooser. Escape cancels.
The main window and open FX, routing, rack and music editors update in place. The
parameter panel, generic rack controls and host frames follow the design.
Plug-in editors and module programs keep their own drawing code.

**Settings.** `<config>/<slug>/appearance.json` stores two independent
preferences. Selecting Linen and placing the transport at the bottom
produces this canonical JSON.

```json
{"design":"linen","schema":"supple.appearance/2.1","transport":"bottom"}
```

Valid designs are `slate`, `linen`, `ion` and `ochre`. Transport placement
is `top` or `bottom`. Missing or invalid fields default independently to
Slate and Top. Palette settings (1.0) and files that cannot be used (§6,
Settings files) use both defaults.
The app saves atomically after an explicit change in an interactive
window. `--theme NAME` overrides the starting design for one launch.
Moving the bar during that launch preserves the saved design.
Offscreen runs never save appearance.
Custom theme paths and `--accent` are retired. A saved menu converts the
first old `ui.theme.mode`, `ui.theme.palette` or `ui.theme.accent` entry
to `ui.theme` and removes duplicates.

- **Words:** what the user reads calls them **tracks**. **Channel**,
  **buss** and **master** are the types of track and are named only where
  the type matters: the add menu, the inspector's
  kind, the routing matrix, and actions that make or need one type ("Add
  channel", a rack "on the selected channel"). "Strip" is this spec's and
  the code's word for a track's column in the mixer and for the model's
  type (`StripType`, ADR-0019); it appears in no label, message or tooltip
  (a test scans the GUI's string literals for it). Command, action and
  node ids keep their names.
- **Strip types as marks:** on a track's row and its mixer strip the type
  is a small line mark before the name, in quiet ink, and only where it is
  not the usual one: none for a channel, lines joining into one for a buss,
  the same ending at a bar for a master. No box, bar or colour says
  the type there: colour on a row or a strip is the track's own. The type
  colours (Channel blue, Buss amber, Master red, whatever the accent) remain
  on the routing matrix's marks, where masters carry a heavier spine, and
  as the colour of an uncoloured track's items. In the mixer a master alone
  stands apart: pinned at the right on the raised surface, its header tinted
  with the accent until it has a colour of its own. (Busses' double rule
  from the proposal is not drawn.)
- **Selection underline.** A two-unit accent spans the bottom edge of the
  selected track row and its mixer strip. The other edges retain their
  normal track colours and separators.
- **Track colours, for organizing:** a small set (red, orange, yellow, green,
  teal, blue, violet, grey; `track.set {color}` also takes "#rrggbb") drawn as
  a stripe down the TCP row's left edge, a bar across the mixer strip's top, and
  as the colour of the track's items in the arrange view. A new
  channel or buss comes with one: `track.add` gives it the palette colour
  the fewest tracks carry (session-model.md), whoever adds it, so a session
  is told apart by colour from its first track on. "None" in the colour
  menu takes it away.
  Picked from the track's right-click menu (Rename, Color…, Duplicate,
  Delete; the same in the TCP and the mixer) or the `ui.track.color` action.
  A pick colours every selected track when the track is one of them (the
  action always works on the selection), as one undo step.
- **Signal kinds, for patching:** jacks and cables in the rack window are
  coloured by what they carry: audio amber, pitch blue, gate red, CV violet,
  unipolar green, phase teal (`signal-*` tokens, deepened in the light
  theme). Hues apart and weights alike, so no kind shouts, and none is a
  state colour. Module faces have their own tokens (`module`,
  `module-title`, `module-well`, `jack-hole`).
- **State.** The shape and treatment of a button show its interaction
  state. A lit cell uses the active state colour and contrasting ink.
  A focus ring remains visible with either state. Record and overload
  retain distinct warning roles in every design. `playing` follows the
  meter colour. The audio readout marks a fault separately from the format.
  All meter designs use the same peak, RMS, hold and clip data.

## 8. Commands and UI state

Every GUI action is a command or a UI action in the actions list
(`app_actions.h`); the GUI never edits the session any other way. A panel
keeps only the keys of a gesture in progress or a focused control (Escape
cancels a drag, Enter confirms a dialog, a list's arrows move its
selection); every other key is a keymap binding of an action, so it shows
in the actions list and can be rebound. State that
is not the session's (selection, zoom and scroll, panel sizes, screensets,
plug-in editor placements) lives in the UI sidecar (§1.2); `gui.selection`
exposes the selection to agents.

## 9. Performance and benchmarks

- `<slug> --offscreen --no-socket --audio none --size 1920x1080 --workdir DIR
  --generate 64 --script --frames 600 --idle 10 --bench` opens a generated
  64-track session and runs scripted interactions offscreen. The benchmark
  reports per-frame CPU time (p50/p95/max), UI-thread
  task durations over 2 ms (each bus pump with its sidecar and editor
  service, each panels' sync pass, each input event; frames are counted on
  their own), idle CPU over 10 s and cold start to first
  interactive frame. macOS reads the kernel process start timestamp through
  `proc_pidinfo`; unavailable timing still reports `-1`. Frame, CPU and idle
  measurements remain supported. Results in
  `docs/benchmarks.md`; the gates of
  ADR-0005 §5 are acceptance criteria.

## 10. Testing

`gui-app.tests` stages its agent skill tree, MCP helper and, when stock plugins
are enabled, eight stock modules covering the named FX/browser fixtures and
editor-capability checks as explicit build dependencies. Building this test
target alone supplies those prerequisites.

Unit tests cover layout, input routing, damage, appearance round trips,
foreground contrast and the peak pyramid. A populated project switches
through all four designs in one window and checks a reference image for
each. Other checks include golden images for widgets and each view in fixed states (offscreen,
tolerance-aware); scripted UI tests that drive views by node id and assert
on the resulting session (through the bus) — the same commands the agent
uses, so a UI test can also be an agent workflow test. The `asan` and
`tsan` presets build the GUI and run these tests under AddressSanitizer
with UBSan (leak checks off where a test opens GL: the driver's
allocations outlive the process) and under ThreadSanitizer, which covers
the worker/UI handoffs. Every GUI test, in every preset, renders with
Mesa's software renderer on the calling thread and without its shader
cache thread (`LIBGL_ALWAYS_SOFTWARE=1`, `LP_NUM_THREADS=0`,
`MESA_SHADER_CACHE_DISABLE=true` in the tests' environment,
`daw/gui/CMakeLists.txt`): the pictures do not depend on the machine's GPU
driver, and ThreadSanitizer sees no driver threads, which are not built
with it. The `tsan` test preset sets the same three for every other test
that draws an editor, and leaves out the Linux/Windows on-screen
embedding probes (`plugin.<name>.embedding`, labelled `tsan-skip`). Those
probes open a window on the screen, so outside native CI (which sets
`SUPPLE_EDITOR_PROBE_TEST=1`) they report as skipped unless that variable is
exactly `1`; `SUPPLE_GUI_DISPLAY_TEST` is a different switch and CI leaves it
off.
`tools/ci/tsan-gui.supp` suppresses the lock-order reports of libdbus,
which SDL opens. The variables mean nothing on macOS and Windows. `rtsan`
builds without the GUI, which adds nothing to the audio path. Stock plugin and
`Script Player` embedding probes (`plugin.<name>.embedding`, including
`plugin.player.embedding`) run via `plugins/editor_probes.py` on
`RESOURCE_LOCK plugin-editor-screen`: opt-in via `SUPPLE_EDITOR_PROBE_TEST=1`
(exit 77 otherwise) on Linux and Windows, and always on in the ordinary macOS
suite (single-run `--reopen --resize` with live audio/note and realized Cocoa
size checks by default, or the full matrix on `gain`, `yarrow`, `larch`,
custom `Layer.cpp` plugins including `drumlin` and `player`, or all under
`SUPPLE_TESTS_FULL=1`). See `plugins/README.md#editor-probes` for the full
platform matrix.

## Platform directory roots (ADR-0035)

Configuration, data and peak-cache defaults share core-base's paths helper.
Linux retains its XDG/HOME locations. macOS uses Library/Application Support and
Library/Caches; Windows APPDATA and LOCALAPPDATA. User Documents/media defaults
use paths::home(). Product slugs and explicit file overrides remain caller-owned.
Windowing portability is specified in ADR-0039; native
plugin-editor embedding is integrated through ADR-0040. Editor integration tests
build on all platforms; actual editor display tests still require the exact
SUPPLE_GUI_DISPLAY_TEST=1 opt-in.

The app accepts `--audio jack|portaudio|dummy|none`, a backend with its
defaults. Without it, interactive runs start the audio device saved in
Preferences (§6, **Audio device**): JACK on Linux and the native device on
macOS/Windows by default (ADR-0050); finite/offscreen runs default to none.
Tests use dummy/none and never enable hardware opt-ins.

SDL drivers are forced to X11/Cocoa/Windows respectively. Layout uses design
units; SDL pixel density and Windows per-monitor display scale determine the
framebuffer ratio. Pointer, file-drop and IME-caret coordinates use that same
mapping. PNG snapshots contain framebuffer pixels (design size times ratio)
and are opaque (`gui::opaque`): the alpha that blending leaves in the
framebuffer is not written, so a snapshot shows the colours the screen shows.
Snapshots encode top-to-bottom RGBA8 rows with filter 0 and system zlib through
the shared private `libs/rgba-png` library (`supple::rgba-png`, also used by
`dsp.preview`) and write atomic files.
Native `--offscreen` uses hidden desktop windows; Linux retains the EGL
offscreen driver. Offscreen and finite-frame runs close without an interactive
discard prompt, completing normal cleanup and any requested final snapshot.
Golden comparisons and reference updates are Linux-only;
native renders require GL and check content/size, with smoke images in CI.
macOS bulk rectangles align their edges to whole framebuffer pixels: Apple's
software rasterizer can otherwise cover half-pixel edges differently under
partial scissor clipping. Incremental/full repaint checks remain byte-exact.

**Native fixtures:** socket-agent and screenset Python
integration tests run on Linux, macOS and Windows. The socket test uses the
existing portable AF_UNIX endpoint and bounded stdio pipe readiness. It saves
its private project before native window-close on Windows (TerminateProcess
cannot run shutdown/snapshot cleanup); POSIX retains SIGTERM. Final snapshots
must match the window's design aspect ratio at its framebuffer density. All
fixtures use dummy/no audio and private work/config directories.


### Distributed application startup

See `distribution.md` and ADR-0048. The Windows GUI uses a windowed subsystem
with SDL3's UTF-8 argument startup and parent-console output where available;
CLI redirection and offscreen snapshot flags remain supported. Other helper
programs remain console executables. The Apple Silicon app bundle declares
high DPI and microphone use and retains a build-tree command symlink. Every
window's fonts load from the `fonts` folder beside the installed skill, or the
build tree's copy (`host::fontsDir()`).
The application ID is the product slug, matching Linux desktop StartupWMClass.
Startup never depends on the launch directory: without a project or
`--workdir`, the engine's work directory (the base of relative command paths)
is the data folder `<data>/<slug>`. Finder starts apps in the read-only `/`,
which made the app exit at once; desktop and Start-menu launchers start in the
home or installation folder, which collected a stray `renders/`.
Linux/Windows windows use the embedded 256px application icon; Windows also
embeds the multi-size ICO resource for Explorer and Start-menu shortcuts.

## Crash reports and safe startup (ADR-0083)

**Restart notice.** When an earlier run ended unexpectedly and the user has
not yet seen it, a banner (`crash.notice`) sits under the transport, above the arrangement: two
sentences of text (`crash.notice.text`) and the buttons (`crash.notice.show`, when there is a
report and a viewer to open it, and `crash.notice.dismiss`). It is not modal, takes
no focus and blocks nothing; recovery (ADR-0078) is its own offer and may show at the same time.
The text is the diagnostics library's `lastRunNotice` ([diagnostics](diagnostics.md#reports)): that the
last run closed unexpectedly, naming the plug-in a report points at when it points at one
(`fault_in_image` or `active_token` only), or saying that no report was written. The first sentence is in full ink, with the plug-in's name in bold;
what follows is quiet ink and short: for a report only "A report was saved on this computer." (what the report says
and that nothing is sent is the viewer's), for a run with no report why that can be. How many earlier closes the same Dismiss covers is the viewer's to tell: the banner
shows it only as the count on the viewer's button, "Show reports (3)" (one incident: "Show
report"). The band is a `raised` strip with a 3-unit `meter-hot` bar at its left edge, a `rule`
under it and 12 by 8 padding; the text takes the width the buttons leave, and the band is as tall
as its lines (one at 1280 units for a report). "Show report" is the boxed button and Dismiss goes quiet; with no
report to show (an unreported run), or with no viewer, Dismiss is alone and boxed. The banner is for GUI runs
only (`lastRunNotice` with `Role::Gui`): an incident of the headless engine is that service's to
announce, and Dismiss acknowledges only the incidents the banner covered and hides it; nothing is
deleted. The banner reads the folder once, at start. It is hidden, not built, when there is nothing to say, and under `--workdir`
it reads `<workdir>/diagnostics`.

The paragraph is `ui::RichText`: runs of words that differ in weight or ink, broken at spaces
across runs.

**Crash report viewer.** Help > Crash reports… (`ui.help.crash_reports`; the
banner's "Show report" opens it on the incident it names) is a popup, `crash.viewer`, 12 units of
padding and 16 between groups, at most 980 units wide and as tall as its content up to the window (the
list and the report each scroll in a `ui::ScrollView` past that). Its header is the title and Close. Under
it is one quiet line saying that reports stay on this computer and nothing in them is ever sent (it is
also where the message about an action shows) with Open folder and Delete all… at its right; then a
list at the left (240 units), a 1-unit `rule` with 16 on each side, and the shown report. The list is every
report and every run of which none could be made (`listReports`), newest first, each a row 40
high of two lines: when it was written (local time) in `small`, then what it was in `caption`, `ink-quiet` (Crash,
Unexpected exit, Plug-in process stopped, Other report, or "No report was written"), with the plug-in's name
when the report's attribution names one (`fault_in_image`, `active_token`, `bridge_exit`). Unread is the date in bold `ink`
with a 6-unit `accent` dot at the row's left (the amber of the banner is the warning, not this); seen is the
date regular and `ink-quiet`. The shown row is filled with `selection` (the focus outline when it has the focus),
and Up and Down move through the rows. A kind this version does not know is listed as "Other report" and shown
as far as it can be read, never hidden.

The shown report starts with one plain sentence (the headline, a plug-in's name in bold), then when it
was saved, by which build, on what, and in which app; then Copy summary (the boxed button), Save a copy… and Mark as
seen (quiet), and Delete (quiet, at the far end); then the sentences: what stopped it (a signal or Windows exception in
words, `std::terminate`, `abort()`, or an exit status), what the report points at and how far to
trust it ("a clue, not proof"), and that nothing was sent: the first sentence in `small` `ink`, the rest under
it in `caption`, `ink-quiet`. For a separate process that stopped and wrote down where it stopped itself (the
report's `capture` is `bridge`) the page says that, after "kept running": "The process wrote down where it
stopped itself: inside *the plug-in's* code. A plug-in runs in that process and could have written that account too, so
it points at the plug-in but does not prove it" (`fault_in_image`; for `active_token`, "a clue, not proof"; with no plug-in
named, "It names no plug-in"), and the threads' note adds that the process wrote them itself and could read only the thread
that stopped; the headline names the plug-in as for any report of that kind. The technical detail is below, every
section folded: a heading with the title in bold over a `rule`, its count quiet after it and Show or Hide at
the right (the whole row takes the click), and a body that starts at the heading's left edge, with the data (plug-ins,
frames, commands) in the mono face and full `ink` on an inset in the `well` colour, and the explanations as `caption` lines: the plug-ins the program had loaded (by their own names, one
in a separate process with that process's number; a frame in a plug-in's file is named by the plug-in), the
threads by role with module-relative frames (no function names), the recent commands (names and
origin only, "running" for one that had not finished) and what is missing: every line of the
report's `unavailable` and every `dropped` counter that is not zero. A report that lacks a section
shows no such section; one with little in it reads as one that holds little. The text is
`crash_report_text.{h,cpp}` (`describeReport`), which reads the report's JSON tolerantly (an unknown
key is ignored, an unknown thread role or reason is shown as written). Copy summary puts the whole
page as plain text on the clipboard, every line of every section (the viewer shows at most 40 lines of
a section and says so). Save a copy… (P3; reports only, not a run that left none) writes the report file as it is to a place the
user picks in the system's save dialog, suggesting `<slug>-crash-<first 8 of the incident>.json`; it is the only
way a report leaves the folder and nothing is uploaded. The copy is written with `writeFileAtomic`, so a file the user
chose to replace stays whole when the write fails (a full disk) and the status line says it could not save. Mark as seen is `acknowledge` (the viewer never acknowledges by being
opened). Delete and Delete all… ask twice: the first click changes the button's text to "Click
again…" and says what it will do (the report, or every report and every record of a run without
one), the second does it; choosing another row cancels the first. Open folder reveals the
diagnostics folder in the file manager.

**Safe-load question (`safe_load.{h,cpp}`).** Before the app's own File > Open
(a project file), the recovery actions (a session, an autosave) and a project template load, it asks
the engine `project.plugins {path | session | autosave | template}` (never scanning, loading
nothing) and, for each plug-in the check names as a suspect and that still loads normally this run,
asks how to load it this time; then it loads with `project.open {expect_hash}` (or the recover
command), so the bytes asked about are the bytes loaded. The engine itself never prompts: an agent
or a script opening a project gets the `project.suspect_plugin` warning and its own choice
(`plugin.override`). A check that cannot be made (a bad file, no engine answer) never stops the
load: it goes on and reports its own error.

The question is a popup on `raised`, 520 wide, 16 padding, opened over the window's centre. A bold
`body` title, "<plug-in> was running when <product> closed unexpectedly" (one line at that width; a
long name wraps to a second); one `small` `ink` question ("This project uses it. How should it load
this time?"). Then a radio list: a 12-unit ring at the left of each option, filled for the chosen
one, a bold `small` label with one `caption` `ink-quiet` line under it, no box, 8 units between
them: **Run it in a separate process**, **Disable it this time** (its line says that audio passes
through and the project keeps the plug-in) and **Load it normally**. The recommended option is
chosen at open and holds the focus: the separate process where there can be one, else disabling. A
stock plug-in (it comes with the app, so the fault is the app's: the question says "looks like a
fault in <product>") has the last two; a plug-in with no bridge executable behind it has no
separate-process option. A click or Space chooses an option and acts on nothing; Up and Down move
the choice and the focus; Enter goes on with it. Under the options one `caption` `ink-quiet` caveat
("A report cannot prove the plug-in was the cause", longer when the check matched the version only or
could not read the file, and saying so when a separate process is not possible here). The last line
holds a `ui::Checkbox` "Remember my choice for <name> <version>" at the left, its box outlined in
`ink-faint` (`Checkbox::outline`) so that it reads on the panel in every design, and at the right a
quiet **Cancel** and the one boxed **Continue**. The checkbox is not shown when the choice cannot be
kept for an exact build (the report recorded no build id, as for every VST3 and every
`active_token` attribution, or the check matched the version only). Continue acts on the chosen
option. Closing the dialog any other way, Cancel or Escape, cancels the open: nothing loads and no
choice applies. Several suspects are asked one after another before anything is applied, on every
path that asks (open, the two recoveries, a template).

A choice is applied through `plugin.override` (separate process: `bridge`; "Disable it this time": `disable`);
nothing is written to the project (a project saved while it holds is byte-for-byte the one saved
without). Choosing **Load it normally** settles the reports the suspicion rests on (`crash.settle`,
engine.md "Load overrides"; the reports stay in the viewer), so the next open does not ask again
unless a newer run ends badly. A choice that cannot be applied (`plugin.override_unavailable`) is
said in the status line and the open does not happen halfway.

*Nothing reaches the engine until the open is about to happen.* The check only reads and
asks; every remembered choice and every answer is collected, and only when the last question is
answered do they act, in this order: (1) the overrides, remembered ones first, as a whole: one that
fails sets back to the normal load the ones this open changed (the suspects asked about were on
it; `plugin.override` says `changed`, and one it did not change, because an earlier open's
remembered choice already holds, stays as it is: an override holds until the app quits, and
setting it back would restart that plug-in in the project that stays open) and ends there, with nothing settled, nothing saved and no open; (2) the settling of what was
answered **Load it normally**, before the open so that the open does not warn of a plug-in the
person has just cleared; (3) the open itself (File > Open passes the check's `hash` as
`expect_hash`; a file that changed since the check is refused and the project is unchanged). An open
that then fails sets back the overrides it changed (and only those) and keeps no choice: no remembered rule is written or
dropped. What stays after a failed open, and why: the reports settled by a **Load it normally**
answer (the person's word that it loads stands, and nothing can unsettle them), and, when the
override was set back, the restart that setting it made of that plug-in's instances in the project
that stayed open (the engine restarts them for any change of mode). Cancel at any question changes
nothing, in the engine or on disk.

*Two known limits of the check.* (1) It reads the head of every branch, not the
history steps behind them (`project.plugins`' description says so): a plug-in that only an older step
names loads without the question when the person undoes or restores to that step. (2) A project
template is checked at its path but loaded by name, and `project.template.load` takes no hash: a
template file that changes between the check and the load is loaded as it then is, unchecked. File >
Open and the two recoveries are bound to the checked bytes (`expect_hash`, `autosave_file`); templates
are not. Closing (2) means `project.template.load` taking the path or a hash; closing (1) means
checking the steps too.

*Remembering* is a preference, opt-in per question: `plugin_overrides` in `preferences.json`
(absent means none) is an array of `{format, id, build_id,
mode, remembered_ms}` with the plug-in's `name`, `vendor` and `version` for the list in Settings;
`mode` is `normal`, `bridge` or `disable`, and an entry missing a key or with another mode is
`preferences.plugin_overrides` at `/plugin_overrides/<n>`. The key is the exact build: an entry
applies only while `project.plugins` says the installed build is the report's (`suspect.build` is
`same`), so a rebuilt plug-in is asked about again. A remembered `bridge` or `disable` is applied
through `plugin.override` without a question (with the answers, see above) and said once in the
status line, once the open has happened ("<plug-in>: loaded in a separate process, as you chose
before. Edit > Preferences lists it."); one that cannot hold here
(a separate process where none is possible) is asked about instead. A remembered `normal` is
evidence the plug-in was fine, so a new report for that build makes the question be asked again,
and the entry is removed once it is answered (a cancelled question changes nothing on disk). Remembering is rewritten by `Preferences::save`; the GUI
is its only writer.

**Disabled and failed plug-ins are marked.** Disabled
plug-ins (`plugin.override` mode `disable`, listed in
`engine.status.disabled_fx`) share one label ("disabled"), one accent colour
(`meter-hot`) and **Enable** as their recovery action. Failed plug-ins (bridge
failures, refused reactivations, quarantined processing errors or non-finite
faults under ADR-0112) share `meter-clip`. A disabled override takes precedence
over a failed state everywhere, including while an earlier failure report
remains, and both take precedence over offline and bypassed in the mixer.

`EngineApp::tick()` maintains `EngineApp::reportedFailures()` with each failed
instance's reason and optional crash report ID (matching `fx.failed` and
`engine.status.failed_errors`). The mixer, track list, FX window and rack
window each hold an `FxAttention` that compares `EngineApp::reportedFailures()`
and `PluginLibrary::overridesVersion()` on its regular tick or sync pass and
refreshes whenever either changes.

*Mixer and track list.* Each 18-unit mixer slot keeps its size across four
states with matching `valueText` suffixes (" (bypassed)", " (offline)",
" (disabled)", " (failed)"). Bypassed dims and strikes through the name in a
solid outline, offline dims it in a dashed outline, disabled dims it in
`ink-quiet` with a solid outline and a 2-unit `meter-hot` inner left bar, and
failed uses the same layout with a `meter-clip` bar. Clicking a disabled slot
prints "<name> is disabled for this run and not loaded. Right-click it to
enable it." in the status line, and its context menu starts with **Enable**.
Clicking a failed slot prints the name, the failure reason when present and
"Restart it in the FX window." and keeps the editor closed. One rule
(`FxAttention::chainNeeds`, via `TcpCallbacks::fxNeedsAttention`) turns the
track's "fx" button (`mixer.fxadd.<track>` on `mixer.fxrow.<track>` and the
track list's "fx") amber whenever the main or input chain holds a disabled or
failed plug-in.

*FX window.* A disabled row shows its name in `ink-quiet`, a 2-unit `meter-hot`
left bar, "disabled after an unexpected close · audio passes through" where the
isolation badge sits, boxed **Enable**, quiet Remove and disabled bypass,
offline, UI, params and presets controls. Double-clicking the row prints the
disabled notice and enable instruction in the status line. A failed row shows
`· failed` in `meter-clip` beside its isolation mode, offers **Restart** and
**Show report** (when a crash report ID is present), and double-clicking it or
pressing **UI** prints the failure reason and restart instruction while keeping
the editor closed.

*Racks.* A disabled plug-in module shows a 2-unit `meter-hot` left bar, its
title and jack rings in `ink-faint` (carrying silence), "disabled" in
`ink-quiet` on the vendor line, and **Enable** first in its right-click menu. A
failed plug-in module shows a 2-unit left bar and "failed" on the vendor
line, both in `meter-clip`. Its jacks keep
their signal colour because a failed effect passes latency-compensated dry
audio. Clicking a failed module prints its name, failure reason when present
and "Right-click the module and choose Restart." in the rack status bar and
keeps the editor closed. Right-clicking a failed module offers **Restart**
(`fx.restart`) and omits **Open editor**.

**Enable** runs `ui.fx.enable` (`plugin.override` mode `normal` for that
plug-in and settles the crash reports behind its suspicion).

Recovery (ADR-0078) stays its own offer. Nothing is uploaded and no OS-wide reporting setting changes; see
`docs/specs/diagnostics.md`.
