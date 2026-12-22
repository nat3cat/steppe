# The DAW GUI

This spec describes the GUI as built and is updated with it. Decisions it
builds on:
ADR-0005 (SDL3 windows, GL3 + NanoVG, own retained toolkit, performance
gates), ADR-0039 (native windowing, scaling and keys), ADR-0007 (command bus), ADR-0008 (versions, branches, undo),
ADR-0019 (typed strips), ADR-0030 (main-thread notifications/deadlines),
[ADR-0158](../decisions/0158-appearance.md) (workspace designs),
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

- **Every change is a command.** Views dispatch typed commands with
  `Origin::Gui` through the same dispatcher as MCP and Lua.
  The GUI has no private mutation path; a gesture that needs many edits is a
  `batch` (one undo step). Continuous gestures (fader drags, item drags) use
  the bus's coalescing (one version per gesture, intermediate previews as
  coalesced edits — see §4.3).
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
  {wait: false}` (every module in the supervised scanner, the catalogue
  installed when its job is done); the UI sidecar's coalesced writes go to a
  writer thread (exit and project switches write synchronously, after it);
  waveform lookups of media without a content hash read the file's size and
  mtime at most every two seconds and again on each new session version.
- **Event-driven loop.** `SDL_WaitEventTimeout` with the timeout set by the
  nearest deadline: app service (`engine.md` §6), local CLAP timers (also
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
shared `Session` snapshot and skips unchanged strips by identity (§4.4).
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
(`arrange.clips.follow_song`, `write_context`, §4.15): they are a choice
about what laying a scene does, not layout, so a screenset neither stores
them nor changes them when recalled (`ArrangeView::saveScreenLayout`,
`loadScreenLayout`).

Screenset names trim leading and trailing spaces and tabs. Import skips
empty names and silently keeps the first entry when trimmed names collide.

## 2. Toolkit (`daw/gui/ui`)

A small retained-mode toolkit, ours (ADR-0005 §4). Not a general framework:
only what the DAW needs, designed for virtualized, data-heavy views.

- **Nodes.** A tree of `Node`s (id, role, bounds, children, flags). Roles
  (`button`, `slider`, `list`, `row`, `track`, `item`, `text-field`…) are
  semantic: they drive keyboard behaviour, UI tests and, later, AT-SPI
  accessibility. Custom-drawn views (arrange, piano roll) are one
  node each with their own hit testing and internal virtualization.
- **Layout.** Row/column stacks with fixed / fraction / content sizing, gaps,
  padding, min/max; absolute placement inside timeline-like views. Layout is
  pure (inputs → rectangles), cached per node, recomputed only when size or
  content revision changes. All layout in *design units*; the window's
  display scale (SDL) maps them to pixels, so fractional scaling is a single
  factor.
- **Input.** Hit testing front-to-back, pointer capture during drags,
  hover, wheel with precision (trackpad deltas), modifiers, double-click.
  **Cursors**: the pointer's shape says what a press would do, or what the
  drag in hand is doing. After every pointer event the root asks the node
  the events go to (the one under the pointer, or the one holding a drag),
  then its parents, for `Node::cursorAt`; the first answer other than the
  arrow is shown (`Root::cursor`, `gui::Window::setCursor`, SDL's system
  cursors, so each desktop draws its own; one pointer for all the app's
  windows; nothing under the offscreen driver). The shapes are the arrow,
  the I-beam, the horizontal and vertical resize arrows, the four-way move
  and "not allowed". A disabled node has no cursor of its own. Where they
  apply: a text field or text area (I-beam); the docks' top edges, a track
  row's lower edge (vertical) and the side panel's edge (horizontal); an
  item's ends and fade corners, unless it is locked, and an automation
  item's end; the ends of the loop and punch ranges in the ruler; a note's
  ends in the piano roll. A press on an item, a note, a range, a region or
  a marker keeps the arrow until it moves, then shows the move cursor; a
  trim, slip, fade or warp in hand keeps the horizontal arrows wherever
  the pointer goes. In the rack window a module in hand and a pan of the
  space show the move cursor. In the routing matrix a cell that cannot be
  connected (`MatrixModel::blocked`, drawn struck through) shows "not
  allowed".
  **A thing carried to a drop** says what a release would do: the move
  cursor where it would land and over its own place (where a release
  changes nothing, as at the start of every such drag: the strip, row or
  slot it is in, or the browser it is picked from), "not allowed"
  over a place that refuses it: a pinned master for a channel, a track an
  output cannot go to, a track row with no sibling to
  change places with, somewhere that takes no plug-in. The carrier sets
  it on the root
  (`Root::setDragCursor`), since the node its events go to cannot know
  where the thing may land; while set it replaces the nodes' answer, the
  carrier clears it when the drag ends or is given up, and a new press
  clears one left behind. It applies to a plug-in, a chain preset or a
  file out of the side panel's browser (`PluginDrag`), a strip, a plug-in
  or an output dragged in the mixer, a module type out of the rack's
  browser, and a track row dragged to a new place (the row answers that
  one itself). Files dragged in from the desktop keep the desktop's own
  cursor.
  **Names**: a control can say what it is called (`Node::hint`, a
  `ui::Hint`: a name, and the id of the action a press runs when it runs
  one). `Root::hint()` asks the node the pointer's events go to, then its
  parents, for `Node::hintAt`, and gives the first that is not empty;
  nothing before the first pointer event, once the pointer has left the
  window, or while a drag carries a thing (`Root::setDragCursor`). A
  pressed control keeps its name while it holds the pointer. The main
  window's status line shows it (§4.1). Named: a track's controls, the same
  words on its row and on its mixer strip (`views/control_names.h`: Mute,
  Solo, Invert polarity, Mono, Volume, Pan, Record input, Automation
  lanes, Plug-in chain, Add a plug-in, Output routing; a master's
  Hardware output, and "Mute the master's own items" on its lane); the
  arm ("Arm for recording") and the monitor button, which says its mode
  ("Monitor the input: auto"); an automation lane's mode, on and hide; a
  VCA strip's controls; the track panel header's "Add track" ("Add a
  track"); the transport bar's punch, metronome, count-in, time
  signature, tempo and playrate. A button that runs an action and has no
  name of its own takes the action's (the toolbar's buttons, the
  transport's start, play, record, loop and follow, the track panel
  header's Mixer, Racks, Chords and Clips).
  Keyboard: focus chain, Tab navigation, shortcuts resolved by the actions
  system (§6) with context sections (arrange, MIDI editor, mixer, text
  field). Key releases reach the focused node and its parents
  (`Node::onKeyUp`), for keys held as a gesture's modifier (Space-drag
  pans the rack window); key presses say whether they repeat. Text input through SDL3 text-input events (IME composition shown
  inline). Replacing multiline editor text preserves the caret's line and
  code-point column (clamped to the new text); diagnostic columns remain byte
  offsets. The multiline editor's line-number gutter can be left out
  (`TextArea::lineNumbers`) where it holds prose (a track's notes, §4.14). Hiding a dock or panel releases focus and pointer capture within
  its subtree (`Root::releaseWithin`), sending `Cancel` to the captured
  control. Continuous edits end as one undo step; uncommitted drag previews
  and pending button clicks are discarded. Focus and capture outside the
  subtree are preserved. A `List` reports a row dragged out of it
  (`onDrag`: Begin once a left press has moved more than `kDragSlop`, 4
  units, then Move, then End at the release or Cancel) for its owner to
  draw and to take the drop; with no listener a press only selects. A press outside the topmost popup closes every
  popup above the one it lands in (all of them when it lands in none) and
  reaches nothing else, so a dialog's menu button, or any other spot in the
  dialog, closes the open menu rather than opening a second one. A closing
  popup restores focus only to a node
  still in the tree, visible through all ancestors and enabled through all
  ancestors; otherwise it restores no focus.
  Normalized round knobs share slider gesture/default, wheel and keyboard
  behavior. Their relative vertical drag spans 150 design units, with Shift
  for fine adjustment; double-click resets to the configured default. Model
  readback is ignored while a knob is being dragged. Every drag reports
  Begin/Move/End and each one-shot change reports Set.
  Faders, pan controls, sliders and knobs coalesce their drags (ADR-0060):
  while one holds the pointer capture, window motion events are kept, the
  latest only, and reach it once per frame, so a drag's edits go out at the
  frame rate rather than the pointer's event rate (125–1000 a second). Any
  other input, such as the release, first delivers the kept motion; hiding the
  control mid-drag drops it. The main loop delivers it as input just before a
  frame, then services the model. `Root::pointer` (tests, scripts) delivers
  every motion at once, as does a capture that does not coalesce (item and
  envelope drags, drawing tools).
  A fader, slider, knob or pan bar can show modulation (ADR-0096,
  `ui::ModulationView`): the offsets its routes can add (the span) and add now
  (the live value), in the control's unit: dB on a fader, the 0..1 travel on a
  slider or knob, percent on a pan bar. `ui::modulationSpan` sums the routes,
  each over its signal's range: depth × −1..1, or depth × 0..1 for a unipolar,
  gate or phase source, so a span need not be centred on the value. It is drawn
  in `signal-cv` as the rack knob's ring is (§4.12): the span faint, the live
  value bright from the value to a dot. Faders, sliders and pan bars draw it as
  a 3-unit bar beside the track (right of a vertical fader, under the others),
  over the cap so the live value shows under the hand. Knobs draw it as an arc
  on the travel. A drag that starts on a modulated control's bar changes the
  depth of the route the view names and reports Begin/Move/End through
  `onDepth`, leaving the value alone. No modifier is needed, as with the rack
  knob's ring. The bar's grab zone is 8 units across, centred on the 3-unit
  bar, so it can be grabbed (`depthZone()`). A knob's zone is its ring, from
  1 to 7 units outside its face, as the rack ring's. A zone may reach a little
  past the control's bounds (its `hitTest` claims it). On a fader or slider the
  cap keeps its own presses. On a pan bar the zone takes the lower 2.5 units
  of the bar's track. The drag spans the same travel as a value drag: 72 dB
  per fader length, the full 0..1 on a slider or 150 units on a knob, and 200%
  per pan bar. Shift is fine, and the depth clamps to ADR-0096's ranges
  (±48 dB, ±1, ±200%). Alt keeps its meaning on a modulated fader or pan:
  "this member alone" (§ Track groups). The views that set it:
  - the mixer's and the track panel's fader (a track's volume) and pan bars
    (pan, and width in width mode; a dual pan's bars take none);
  - the FX window's slider for a parameter `fx.describe` marks
    `modulatable` or `modulatable_by_envelope` (ADR-0096 M4: reached
    through its envelope's lane), whose travel is its CLAP range for a
    float, so a depth (a fraction of that range) is a share of the travel.
  Each shows the enabled routes on its target (`views::controlModulation`),
  with the engine's live offset for it while it plays
  (`EngineApp::modulationOffsets`, read each pass; a control redraws only
  when it moves). An inert route (`modulation.list`'s `inert`: nothing
  cabled into its source, the envelope that carries it off or gone, a
  target that cannot take it, a latency change, or a take FX whose take
  the plan does not play) draws idle, its span
  without a live value, on the rings, bars and lanes alike
  (`gui::LiveModulation` leaves its offset out; `modulation.list` runs only
  while something plays, and again when the model, the project or the
  reported routes change); the parameter menu under Modulate names the
  reason in a greyed row ("Modulation idle: nothing is cabled into its
  source"). For `take` (ADR-0096 M5) the reason is the engine's and the
  model only chooses the words (`gui::takeIdleWords`): "its item is muted"
  when the item's heard take is the route's, else "another take of its
  item plays" (or "… of its clip plays"). The FX window's menu on a take's
  FX (`FxWindow::openTake`) takes the track of the take's item or clip as
  the plug-in's: the Follower list leaves that track out, and its freeze
  greys Modulate (`model::trackOfTakeFx`). A drag on its bar edits the depth of the first
  enabled one through
  `modulation.set`, one undo step per drag (Origin gesture). The FX window
  holds its rows still while a bar is dragged (`Slider::depthDragging`) and
  redraws that slider's bar from each new depth.
- **The modulation mark.** "~" (`views::kModMark`, spelled once) in
  `signal-cv` says that a plug-in parameter is modulated, by any route,
  enabled or not (`views::fxModulated`): at the right of the plug-in's slot
  in a mixer strip (the name centred in the room left of it; the slot's
  accessible text ends "(modulated)"), right after the plug-in's name in
  the FX window's chain list (`ui::Label::setMark`: inside the name's
  column, so the columns stay put, and a long name elides before it; its
  accessible text ends as the slot's), and after "fx" in the track panel and
  the mixer strip alike when a plug-in in the track's chain or input chain
  is (`views::chainModulated`, drawn by `ui::Button::setMark`). It is
  static: what moves is the controls' bars and the lane's curve. A strip's
  own fader and pan carry their bars, not the mark. Where every route onto
  its target is off (the plug-in's, the chain's), the mark is drawn dimmed
  in `ink-faint` (`views::fxModulationOn`, `chainModulationOn`; the slot's
  accessible text ends "(modulation off)"); one route on draws it normal.
  On a frozen track the slot's and the FX window row's marks are dimmed
  too, their accessible text unchanged.
- **The source.** A route's source is the module cabled into its Mod Out
  input (the first cable by id), named as the rack window titles it, else
  "Mod N" (`gui::modSourceName`). The app action `ui.modulation.source
  {modulation}` opens the rack window on the Mod Out's rack with the Mod Out
  and every module cabled into that input selected and in view
  (`RackWindow::showModulationSource`). One click reaches it from a lane's
  **mod** (§4.3): one route at once, several a menu of them ("LFO
  (Modulators)", "(off)" after a disabled one). A control's bar never opens
  it, since a press there is the depth drag. Instead the control's
  right-click menu (the strips' menu in the track panel and the mixer, the
  FX window's parameter menu) has **Show modulation source** for one route
  and one row per route for several ("Show modulation source: LFO
  (Modulators)"; `gui::modSourceItems`), then **Remove modulation: LFO
  (Modulators)**, one row per route by source, each one
  `modulation.remove` and one undo step (`gui::modRemoveItems`). The row
  of a route in a frozen track's print is greyed (`model::frozenOwner` of
  the route, the engine's rule); a fader's route acts after the print and
  stays removable. A refusal shows in the status line in the GUI's own
  words, with no id (`gui::removeRefusalWords`): `track.frozen` reads
  "Keys is frozen: unfreeze it to change its modulation", `mr.unknown` at
  `/args/modulation` (the route went another way while the menu was open)
  "That modulation is already gone", anything else "The modulation could
  not be removed". Both menus take the rows from `gui::modRouteItems`, so
  they list the same. In any menu of routes (these and a lane's **mod**),
  no two rows read the same: two sources that would (two LFOs in one rack;
  `modulate`'s Random is an LFO) each add their Mod Out input, "LFO
  (Modulators) · Mod 2", and two racks that read the same (a name given
  twice, two unnamed racks on one track) then add each rack's place among
  the racks so named, "· Mod 1 · rack 2".
  **Modulation words** (ADR-0096 M5, `views::modulation_words.h`). What M5
  adds to the commands that copy, move or join takes reaches the user in
  the GUI's own words, keyed on the command and the code, a cycle refusal
  also on the argument it is refused at, and a warning also on its `reason` (command-bus.md; its path only names the route),
  never the engine's message, its hint, a command's name or an id
  (`views::modulationRefusal`, `views::modulationNote`). The refusals:
  `modulation.limit` from a copy ("Pasting would make more than 4096
  modulation routes, the most a project holds. Remove some first (Remove
  modulation in the plug-in parameter's menu); a copied chain brings its
  routes with it.", the verb by command), `modulation.cycle` from a move
  ("Moving the item there would loop its modulation: that track feeds the
  rack that modulates the take's plug-ins. Choose another track, or remove
  the modulation first (…)"; for **Explode takes** onto new tracks it
  offers exploding in sequence; a track's plug-in moved, `fx.move`, "Moving
  the plug-in there would loop its modulation: that track feeds the rack
  that modulates the plug-in. …", where the FX window and the mixer run
  it, though their moves stay on one track, which cannot loop; a send,
  `route.add`, "The send would loop its modulation: where it goes feeds, or
  plays a Notes module in, the rack that modulates the sending track. …"
  (a key route its own), a track moved into a folder or buss,
  `track.move`, "Moving the track there would loop its modulation: it
  would feed the rack that modulates it. …", the parent send turned on,
  `track.set` `parent_send`, "The parent send would loop its modulation:
  the parent feeds the rack that modulates the track. …", and a rack's Out
  picked as a channel's input, `track.set` `record_rack`, "Taking that
  rack's Out as the input would loop its modulation: …", where the mixer,
  the routing matrix, the track panel and the input menu run them
  (`route.set` as `route.add`); the rack window's Notes gestures, a
  Notes module's Plays track (`module.set` `source`: "Playing that track
  would loop its modulation: a MIDI send from what the rack modulates
  reaches it. …"), Hear MIDI sends (`source_sends`), Add module Notes
  (`module.add`, playing the rack's channel), the tab's Home:
  (`rack.set`), Paste (`rack.paste`: "A pasted Notes module would loop its
  modulation: it would hear a MIDI send from what the rack modulates.
  Paste into another rack or remove that MIDI send, …") and a patch's Load
  into rack (`rack.preset.load`); and Track: delete selected or the track menu's Delete
  (`track.remove`) when a Notes module that played the track would then
  play its rack's channel and hear what the rack modulates. Each row of
  session-model's table of the edits that can close a cycle has words, by
  its command and argument, the argument the engine picks by the edge the
  edit made (`track.set` with the parent send turned off and a rack's Out
  is the rack's Out's); any other command keeps its own words), and `item.heal_fx` from **Heal splits**
  ("The pieces' take plug-ins differ (…), so they cannot be joined. Make
  them match (…), or consolidate them instead."). The warnings, which have
  no registry (session-model lists them), go to the status line as a note
  after the command went ahead: `modulation.not_copied` names the route
  and says why from its reason (`cycle`: "The modulation of the cutoff of
  Filter on Bass's item at bar 9 was not copied: the copy's track feeds the
  rack that makes it, so it would loop. …"; `source`: its rack is not where
  the copy is; `limit`: the project holds the most routes it can; none:
  "… was not copied. Modulate the copy again if it needs it."), the first in full
  and then "And 2 more modulations were not copied."; `modulation.removed`
  names the route from the session before the command ("The modulation of
  Hickory's gain went with it."; "A modulation route went with it." where
  that session no longer holds it; reason `source_unfit` "… was removed:
  its rack's output can no longer modulate.", `target_unfit` "… was
  removed: what it modulated can no longer be modulated (a send turned
  MIDI, for instance)."), or counts them ("*N* modulation routes
  went with it."). `modulation.stacked` is a route command's warning
  (`modulate`, `modulation.add`), whose words are their own, so it has none
  here. They are
  said where the GUI runs those commands: the timeline's gestures (one
  runner for every item edit), the launcher (`ArrangeView::runLauncher`)
  and Capture as scene, the bound actions (Item: split, explode takes) and
  a macro's bound steps (worded by the step's command; a built-in, alone
  or as a step, words its own),
  track duplication, the clip paste, the capture's commit and the
  consolidation's job; and where it deletes what a route reaches: the FX
  window's and the mixer's Remove (a plug-in), the mixer's and the routing
  matrix's send removals, Track: delete selected and the track menu's
  Delete, the launcher's clip deletes (its menu and the Delete key) and scene
  Delete, Item: delete the
  heard take, render with FX deleting FX, and the rack window's module and
  rack removals, each gesture noted once (`views::collectWarnings`); and the
  routes a recording's copy drops (an overdub at record stop is never
  refused at the limit: its `record.warning` events, worded from their
  code, path and reason in `Shell::engineEvents`, once per batch, never their
  text). The
  route commands (`modulate`, `modulation.*`) keep their own words. A test walks the registry: every code among
  `modulation.limit`, `modulation.cycle` and `item.heal_fx` that a command
  the GUI runs declares has words, and every command declaring one is
  either such a command or listed as one the GUI does not run. It then
  scans the GUI's sources: a file that names such a command includes the
  words or is listed with the path it runs it by (the gestures through
  their runner, the launcher through `runLauncher`, and the files whose
  `item.add` copies no route; `track.set` is followed by where it sets
  `parent_send` or `record_rack`, its fields that can loop), and a command listed as
  not run is named only where that holds (`take.add` in the demo
  generator). A command named through a variable, a listed file that
  skips the words at one call site, or a code a command raises without
  declaring it, it cannot see. The cycle refusals it walks by
  session-model's table, row by row: each row has words that name no take
  unless a take moves, the rows of one command read apart, and a row the
  GUI does not dispatch (`route.set`'s ends, `module.add` with a source,
  `rack.patch`, which the GUI never runs) is listed as such, so a new row fails until it is one or the other.
  Another test takes every reason in
  `model::kRouteWarningReasons` and checks each has words other than the
  plain sentence.
- **Damage.** Each window keeps a dirty-rect list; nodes invalidate
  themselves; a frame redraws only damaged regions (scissored). Removed nodes
  survive the current input dispatch; focus, hover and capture are resolved
  again after callbacks. Views own overlay registrations and release them
  when destroyed. Animated
  nodes (meters, playhead) are separate *layers* with their own small dirty
  rects so a running transport does not repaint the arrange view.
- **Rendering.** Per window one GL 3.3 core context (macOS: 4.1 forward compatible).
  - **Chrome** (widgets, text, icons, outlines) through NanoVG GL3.
  - **Bulk layers** in plain GL with persistent buffers: waveforms (§3.1),
    MIDI notes as instanced rectangles, envelopes as line strips, meters
    and spectra as small textures/buffers. Bulk data never goes through
    NanoVG (the spike measured 81 ms/frame doing so).
    Rectangle borders use framebuffer pixel coordinates so partial and full
    scissors produce identical border coverage.
  - Order per frame: background → bulk layers (scissored per lane) →
    chrome → overlays (drag ghosts, menus, tooltips).
- **Text.** NanoVG draws Inter for the UI, IBM Plex Mono for readouts,
  notation and code, and Fraunces SemiBold for display type. The fonts
  are OFL-1.1, bundled (`assets/fonts/`, recorded in `THIRD_PARTY.md`).
  Tabular figures for every numeric readout. The bundled Inter is a subset,
  and a character it lacks draws as a gap: UI strings use only what it has
  (a test scans the GUI's string literals against both weights), so a rack
  path reads "Bells » Out 1" and pickers draw their chevrons (`ui::Dropdown`).
  The bundled Plex Mono is a smaller subset (ASCII and the dashes); a
  character it lacks is drawn from Inter of the same weight, so a shortened
  mono value shows its ellipsis and a "·" between two mono values is not a
  gap.
- **Design.** `ui::Theme::builtIn` provides colours, sizes and radii for
  each `ui::Design` (§7). The host supplies original line icons, stateful
  keys, tabs, fields, headings, dial caps and track badges (`design.h`).
  Project colours accept exactly six hexadecimal digits after `#`.
  `Theme::on` compares relative luminance to choose readable ink.
- **Panels and dialogs.** `PanelBar` can omit secondary actions and captions
  on narrow displays. `CommandRow` can switch a labelled button to a symbol
  while retaining its name. A `Dialog` has a heading, a scrollable body
  and a fixed action row. Tab and Shift+Tab stay within the active popup.
  Keyboard focus reveals a field through each enclosing scroll view. After both content and
  overlays have been laid out, a newly hidden subtree relinquishes focus,
  hover and pointer capture. A held control receives cancellation.
  `PopupRows` shares the virtual list's visible-row lookup and scroll
  geometry for mixed-height command rows and separators. Separators are
  skipped during keyboard navigation. Empty catalogues draw a message
  with a symbol and guidance in the list's viewport.
- **Animation.** Explicit, short, interruptible (eased, ≤ 150 ms) and only
  on state changes the user caused; animation requests frames, idle stops
  them.
- **Testability.** The toolkit renders into an offscreen framebuffer
  (SDL's offscreen video driver or EGL surfaceless) for golden-image tests
  (per-pixel tolerance, stored as PNG under `daw/gui/tests/golden/`), and a
  test API drives nodes by id/role (click, type, drag) and reads back state.
  GL readback, not XGetImage (ADR-0005 open item). Non-presented frames compose
  content and overlays into a framebuffer at the observed pixel size; resized
  offscreen EGL drawables need not resize their original back buffer. Readback
  binds the source root's context and capture target explicitly.

## 3. Data-dense rendering

### 3.1 Waveforms

A per-media **peak pyramid**: min/max (and RMS) per channel at block sizes
64, 256, 1024, 4096, 16384 samples, built by an I/O worker on import or
first display, cached on disk under the user cache directory keyed by media
content hash (never in the project). The arrange view
picks the coarsest level with ≥ 1 bucket per pixel column, uploads one
vertex pair per column per visible item into a persistent buffer, and draws
the visible span; scroll shifts the buffer window, zoom rebuilds only
visible items. While a pyramid builds, the item draws a placeholder and a
progress hint; editing never waits for peaks. Take rate/stretch maps
item-time to source-time before sampling the pyramid. The worker reads media a
chunk at a time (`audio::readAudioHead`; whole-file reads only for formats it
does not stream, none of them a recording), so a hold (`PeakService::holdUnder`)
can stop it between two chunks: an unsaved project's first save holds the
scratch media folder while it removes the recordings it moved (Windows cannot
remove an open file; the app registers the hold with
`EngineApp::addScratchReader`). A stopped read is no failure; held files are not
opened, and the owner is told when the hold ends, so it asks for them again
where they now are.

### 3.2 MIDI

Notes as instanced rectangles (position, length, pitch, velocity colour,
selection) from the item's sequence (the same compiled representation the
engine plays), in the arrange view (mini view) and the piano roll; CC lanes
as line strips/bars. Loop thumbnails include source-crossing notes held from
the preceding cycle, clip them at the item's boundaries, and omit source
note starts at or beyond the loop length, matching playback. Offsets and
play rates apply to these tails too; loop-pass and note-glyph drawing remain
bounded to 8192 each. Without a positive source length, the thumbnail uses
one nonlooping pass, as playback does.

### 3.3 Meters and telemetry

Meters read the engine's lossy telemetry rings (peak, RMS, and for masters
momentary/short-term LUFS from core-analysis) at 30 Hz, with peak hold and
clip latches as view state. A meter is drawn in a well (the `well` token,
darker than every surface a meter stands on), so an idle meter still shows
where the level will be. The playhead reads the transport telemetry. No
meter ever forces a full repaint. Every design uses a pair of horizontal
bars for the transport master, with the peak readout above and dBFS scale
below. Mixer strips use vertical meters.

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
| Item | "*track*'s item at bar *N*", with ", beat *B*" when another item of the track starts in that bar (named by its take or file, §4.3) |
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
and playrate without splitting the four fields ([ADR-0159](../decisions/0159-transport-bar.md)).
Below 570 units only the rate readout folds under its dial.
The readout reserves space for all four decimal places at any width.
At 730 units the horizontal stereo master meter appears. At 948 units
the project, branch and file controls appear on the left. Their section
grows from 166 units to the track column width of 276 units at 1238.
Space for the names takes priority over centring the grouped readouts.
At 1030 units Render appears at the right.

Follow's frame and line show the mode (§4.3). Playing uses the meter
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
`TransportBar::sync` reads `EngineApp::deviceReadout()` on each event pass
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
message a view or an action reported. An action that fails (`AppActions`'
`onError`: a menu entry, a key, a toolbar or transport button, an inspector
field) puts its message there, and on stderr as before; the message stays
until the next one, for at most 8 seconds (`Shell::kNoteLife`), and goes at
once when another project is opened or made (a note said while it opens,
such as a safe-load's, stays). So does a refused edit from the track
panel and its menus (strip controls, the envelope, input and output
menus), a plug-in
window, or a timeline gesture (an item drag, an envelope point, the item and
take menus): `Shell::onError`, which defaults to the status line, and the
item gestures' `onError`, which the shell routes to it.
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
uses `EngineApp::playrateState().effectiveRate` from consumption telemetry;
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

### 4.2 Track control panel (TCP)

The left column (`TcpRowGeometry`) measures 276 units, 238 below a
viewport width of 875 and 206 below 640. Each track has up to three lines.

1. **The name line**, at every row height: the track's colour as a stripe
   down the row's left edge and a numbered badge, the type's mark for a buss or a master (below);
   the name (rename in place: a double-click; Enter or a click anywhere
   else keeps the edit, Escape drops it); and at the right the four
   **state cells**: arm, monitor, mute, solo, in that order.
2. **The mix line**, from 40 units, in signal order: polarity ("Ø") and
   mono (ADR-0022), the volume fader and the pan (Console 9 Channel's
   controls on channels and busses; plain gain and balance on masters; the
   fader's dB scale comes from `libs/console9`'s mapping).
3. **The connections line**, from 58 units, left to right as the signal
   goes: the input (channels; it names the device's ports and takes the
   room), "fx" (the chain window) with "+" beside it (the plugin browser
   alone, adding last in the chain; no count, to save room), "env" (the
   automation lanes' menu) and "out" (a click opens the routing matrix;
   drag onto another strip to create a route; drop rules follow
   `route.strip_type`, invalid targets show why before the drop; a strip
   the track already sends to is not a target, since the matrix shows one
   send per pair).

A meter 10 units wide (`TcpRowGeometry::kMeterWidth`) stands at the row's
right edge for the row's whole height, with the controls ending before it.

**State cells.** Arm, monitor, mute and solo are 25 units wide and up
to 22 high. The geometry compresses to fit saved row heights. Recording
uses a ring or disc, monitoring a speaker, and mute and solo their letters.
Active states use a filled cell and a contrasting foreground. Polarity and
mono use quiet symbols beside the fader. The mixer's state row uses the
same cell drawing (§4.4).

**A cell is a control's place.** A buss has no arm, monitor or input: their
places stay empty, so mute and solo are in one column down the whole panel,
at any depth, and the mix and connections lines start at the panel's left
edge at any depth.

**The type is a mark, not a colour** (`ui::drawTrackGlyph`). A channel, the
usual case, has none. A buss has lines joining into one before its name (it
sums); a master the same ending at a bar (it ends at the device). Both are
drawn in quiet ink. A frozen track has its snowflake after the mark, and a
track's groups are small colour tabs under the name's start.

"fx" and "+" are quiet buttons (`ui::Button::quiet`): their text alone in
quiet ink, a box under the pointer; "fx" is in full ink when the track's
chain or input chain holds a plug-in, and carries the modulation mark (§2)
when one of those plug-ins is modulated. The input, "env" and "out" are boxed,
as the input and "out" are on a mixer strip, so the routing buttons look
the same in both views.
A master that is armed or holds items has a row too, its **lane** (ADR-0057):
the header shows only the master's mark, its name, the lane mute ("M", in
the mute cell's place and colour, `track.set {lane_mute}`: it silences the
master's own items, never the master) and the arm in its cell; the master's
fader, pan and FX stay in the mixer. A lane-muted master's items are drawn dimmed. A master with
neither has no row.
A new project's rows are 80 units high (`TrackLayout::kDefaultHeight`), the
lowest that shows all three lines clear of the resize grip; a project whose
UI sidecar holds a row height keeps it.
Rows shrink to 24 design units: the name line, with its four state cells,
fits above a four-unit bottom resize grip. The mix line hides below 40
units; the connections line hides below 58. Track heights clamp to 24–400 units,
including compact folders and older UI sidecars; expanded takes retain that
minimum per take lane, plus their item name bar. MIDI key heights remain
independent (4–48 units, §4.7).
Every view names a track the same way (`model::trackLabel`):
its name, which track.add sets to the first free `ch_N`, `buss_N` or
`mstr_N` (the session's own master is "Master"); an unnamed track from an
older session shows that kind of label too.

A strip control used on a selected track acts on the whole selection, in the
TCP and the mixer alike (`gui::SelectionEdit`): mute, solo, polarity, mono,
arm, monitoring and the input set the same value on each (monitoring and input
only on its channels, arm on its channels and masters); a fader or pan drag moves each selected track by
the same amount from where it started (clamped). A click is one undo step, a drag is
one. A control on a track outside the selection acts on that track alone.

**Buss groups** ([ADR-0160](../decisions/0160-buss-groups.md)). Walk the
stored child order under each master, indenting members beneath their buss.
Dragging an empty part of a row reorders siblings, including busses with their
subtrees. The marker shows the insertion point. Escape cancels and a no-op
drop commits nothing. Dragging never changes the main output.

Both track menus offer **Group into new buss…** for siblings (name field
`track.buss.name`, Enter accepts, Escape cancels). Insert the buss in the
first selected position. **Move to buss…** lists existing destinations by path
(`track.buss.targets`), excluding the current common parent, selected roots
and their descendants. **Move out of buss** places selected siblings after
their buss, one level up. **Ungroup tracks** does this for every direct
member, keeping the buss. Selections move in tree order, carrying nested
tracks once. Masters stay separate. Use one undo step per action with
`track.add` and/or `track.move`. Preserve parent-send enablement and
explicit routes. If the enabled main output would duplicate a main-pair
audio send, refuse the transaction. Reveal destinations on move.

The arrow on a populated buss and **Collapse buss** / **Expand buss**
set `track.set {collapsed}`. Both views hide the descendants and their lanes.
Clear hidden selections and preserve nested folds. The buss stays visible.
The panel and mixer number visible channels and busses alike, skipping lanes.
A master never takes a number or reserves badge space, even when it has an
armed or recorded lane (ADR-0057).

The panel has no foot band: its
rows run to its bottom, and the tracks scroll exactly as far as the lanes do.
Adding a strip (the header's **Add track**, §4.3, which opens its menu below
itself) offers exactly **Channel, Buss or Master** (`track.add {type}`,
`tcp.addmenu`); a
double-click on the panel's empty space (or the mixer's, §4.4) adds a channel
and selects it; a right-click there opens the same Channel / Buss / Master menu
at the pointer. Track selection is shared by the TCP and the mixer: a click on
a row's or strip's empty part selects it alone, Ctrl+click toggles, Shift+click
extends from the last click in that view's order; a right-click on a selected
track keeps the selection, and so does a plain press on one, so a drag from
it moves every selected sibling together, in their
order, as one undo step (`views::reorderMoves`, track.move steps); released
without a drag, it selects that track alone. The track menu's Delete (and the Delete key, when
tracks were selected after items) removes every selected track as one undo
step (`track.remove:selected`; the main master stays; children before folders).
Its Duplicate copies every selected channel
and buss right after its original as one undo step (`track.duplicate`, see
session-model.md) and selects the copies. The menu bar's Track menu shares
none of these entries: it adds a channel, buss or master, adds from a
template and saves one (loading an older `menus.json` drops the track edits
it used to list: Color…, Channels…, add plugin, Duplicate and Delete
selected). A right-click on a row's fader,
pan, mute, lane mute, solo, polarity, mono, arm or monitoring button opens
that control's **parameter menu** instead (`param_menu.cpp`), the same menu
the mixer's strips open:
- **MIDI learn: Volume…**, naming the bound control ("(CC 7 · ch 1)"): the
  learn dialog of §4.5 for that track alone, binding through
  `track.learn.set` (ADR-0058);
- **Show lane: Volume** or **Hide lane: Volume** for a parameter that can be
  automated (volume, mute; a pan's bars). It reads the lane as the lanes
  do (§4.3): shown while the envelope is visible or a modulation route on
  the parameter has `lane`. Hide clears both (`env.set {visible: false}`,
  `modulation.set {lane: false}`), and Show sets both on what exists, in
  one undo step; a parameter with neither gets `env.add` with one point at
  the control's value, so the lane starts flat;
- **Reset to 0 dB** on a fader and **Reset to centre** on a pan (in width
  mode "Reset to centre, full width", in dual mode "Reset to full left and
  right"), shown with the double-click that does the same: one `track.set`
  through the selection, as the double-click (every bar of a pan at once).

**Modulate: Volume…** follows MIDI learn (ADR-0096, M-k), one per lane
row: on a track's volume and pan and a channel's or buss's width. It is
greyed on a switch (mute), a dual pan's bars, a VCA's controls and a frozen
track, which take no modulation. It opens a second menu in its place
(`param.modulate.menu`; the font has no ▸, so the row ends in "…" as
Groups… does) of the sources `modulate` makes: **LFO**, **Random**,
**Macro**, then **Follower: <track>** for each channel and buss but the
track itself. Each is one `modulate`, one undo step; a refusal (a follower
that would close a cycle through the rack, `modulation.cycle`) shows in the
status line. A channel's or buss's pan menu has the pan's rows first, one MIDI learn entry
per shown control (Pan in pan mode, Pan left and Pan right in dual mode, Pan
and Width in width mode, always followed by Gain compensation), a Modulate
row and a lane per shown bar, then its modes and law (ADR-0066): a rule, "Pan mode: pan / dual
pan / pan and width", a rule, "Pan law: project (0 dB)" and "Pan law: 0 dB …
−6 dB" (the strip's own law), "Gain compensation (boost pans)" (ticked by the
effective law; on a strip that follows the project it gives the strip its own
law). Each learn entry names its binding; the three positions allow soft
takeover and compensation defaults to toggle mode. Each choice is one
`track.set`. A master's pan is a balance: MIDI learn, its lane and Reset to
centre, no modes or law. In `dual` and
`width` modes the pan control splits into two half-width bars: dual's left and
right inputs, or the position and the width (drawn in a quieter ink, from the
centre). A press picks the bar under the pointer; a double-click sends it
home (centre; hard left or right in dual; 100% width); with the control
focused, Up and Down choose the bar the arrows move. Each bar sets its own
field (`pan`, `pan_left`, `pan_right`, `width`) and records its writing
envelope. Selection drags and the `pan` group link carry these as relative
percentage-point offsets, clamped to −100..100. Mode and law edits copy
absolutely (including null); masters are skipped for the new controls.
Commands: `track.*`, `route.*`, `fx.*` (bypass/offline), transport.

### 4.3 Arrange view

Ruler (bars/beats and time; tempo and meter lanes; markers and regions),
virtualized track rows (only visible rows exist), items with waveforms or
MIDI, take lanes, fades and crossfades, automation lanes (volume/pan/mute
on strips; plugin parameters), time selection, snapping grid, playhead with
follow modes. By page (the default), the view jumps when the playhead leaves
it, putting the playhead a quarter of the way in; off, the view stays where
it is; smooth (`continuous` in the UI file), while playing the playhead walks
to the middle of the view and the view then scrolls under it in whole device
pixels (so waveforms, ticks and text move without shimmering), a playhead out
of view is centred at once, and while stopped the view pages. Zoomed out
until bars cannot all carry a label, the ruler labels every 2nd, 4th, 8th…
bar counted from bar 1, the stride set by the zoom and the narrowest bar in
view, never by where the view starts. The
transport bar's follow button cycles page, off and smooth
(`ui.follow.cycle`); `ui.follow.page`, `ui.follow.off` and
`ui.follow.continuous` set one, for keys. The mode also sets where the wheel
zooms (below): at the playhead while the view follows it, at the pointer when
off. The mode is UI state, saved per project (§1.2). The ruler's bars row draws the loop range (the time selection)
and its time row the punch range; a new punch range turns punch on, and an
edge dragged onto the other edge removes the range (punch or loop off). A
right-click in those rows offers Loop on/off, Punch on/off, Punch range =
loop range, Loop range = punch range, Delete loop, Delete punch and Delete
loop and punch. On every version change, deleted track and item IDs are
pruned from transient selection; undo restores objects, not old selection.
MIDI editor selection clears on external version changes, and a gesture
cannot commit against a different project generation or version from the
one where it started. An automation point drag (on an envelope or an
automation item) is dropped, with an `env.changed` message, when the points
changed elsewhere between the press and the release. Automation-item point,
move and resize drags also compare the press-time amplitude, baseline, position,
length, source length, loop state, envelope and pool. A change cancels the drag
with `env.changed`; it does not rebase the draft onto the changed item.

**Ruler rows.** Bars and beats take 26 units (the loop range), time 15
(the punch range), tempo and meter 24, regions 17, chords 22 when shown
and markers 18. The ruler is 100 units high without chords and 122 with
them (`views::RulerRows`). The height is a run-time value, the rows' sum: the
header row beside the track list, the ruler's painting and hit tests and the
tracks' visible height all read it, so the chord row appearing changes it in
one place (`ArrangeView::setRulerRows`).

**Tempo and meter.** Tempo points are flags in the upper half of the tempo
row, their BPM beside them; meter changes are flags in its lower half. A
double-click on a tempo point opens a field with its BPM (1..1000; outside
that a `tempo.bpm` message, the field kept), Enter running `tempo.set` with
the other points and their ramps kept; Alt+click (the mouse map's
`ruler.tempo`) toggles its ramp. A double-click on a meter change opens a
field with its meter ("3/4"), Enter running `timesig.set` at its bar. A
double-click on empty space in either half adds nothing: new tempo and
meter changes start from the annotation menu. A press on a tempo point after
the first and a drag moves it by the pointer's travel, on the grid (freed
by the mouse map's `ruler.marker` modifiers), never onto or before beat 0,
keeping its BPM and ramp (one `tempo.set`, one undo step; a point where it
lands gives way). A press on a meter change after bar 1's and a drag moves
it to the bar line nearest the pointer, from bar 2 on (a `batch` of
`timesig.remove` and `timesig.set`, one undo step; a change at that bar
gives way). Either is drawn in the focus colour where it would land while
held; the first tempo point and bar 1's meter do not move.

**The track panel's header** (`tcp-header`) occupies the corner left
of the ruler. Its height matches the ruler (100 units, 122 with chords).
The first row pairs Tracks with **Add track** (`tcp-header.add`, named
"Add a track"). It opens the Channel / Buss / Master menu (`tcp.addmenu`).
The row below has four view toggles with symbols and labels. They are
**Mixer** (`tcp-header.mixer`, `ui.mixer`), **Racks** (`tcp-header.racks`,
`ui.rack`), **Chords** (`tcp-header.chords`, `ui.view.chords`) and
**Clips** (`tcp-header.clips`, `ui.clips`, §4.15).
Each shows the state it toggles, however that changed: Chords and Clips the
view's (so the View menu's entries and a project's own rule move them too),
Mixer and Racks the app's windows, which the view learns through its
callbacks (`TcpCallbacks::mixer`, `mixerShown`, `racks`, `racksShown`; the
app runs the actions and reads their `checked` state). The app asks again on
every pass (`ArrangeView::refreshPanelToggles`), and the header redraws only
when Mixer or Racks changed. The status line names each toggle's action while
the pointer rests on it.

**The chord row** (ADR-0095) is shown while the project has a chord point,
and hidden otherwise; View > Chord row (`ui.view.chords`, ticked while shown)
chooses for the project instead, and the UI file keeps that choice
(`arrange.chords`; absent: the rule). The track panel header's **Chords**
toggle (below) has the same choice. Each chord is a cell from its beat to
the next chord point, the last one to the project's end (the bar line after
the last item or section, `views::barAfterArrangement`; the view's edge when
the chord starts past it), as the engine holds it, in the uniform cell of
the launcher's slots (raised, an outline), named in letters as the notation
writes it ("Bbmaj7", "F/A"); a chord that began left of the view keeps its
name at the view's left edge,
with a trailing "?" in quiet ink when this build cannot read the symbol; a
name too long for its cell ends in an ellipsis after a whole character, and
a cell too narrow for one character and the ellipsis shows no name. A "no chord" point ends the cell before it
and draws a short faint tick. A double-click inside a chord's cell past its
start ends the chord at the grid beat under the pointer (`chord.set` with
an empty symbol, as No chord from here); on its start it does nothing, and
on empty space (before the first chord, after a "no chord" point) it adds
nothing. Chords start from the annotation menu's Add chord here… and are
edited from Edit chord…: the chord field, whose Enter runs `chord.set`
(stored canonical: "Dmin7" becomes "Dm7"; a refused symbol is the command's
message, the field kept); Tab writes it and opens the field at the next bar,
filled with the chord there. A press anywhere on a chord's cell (or on a "no
chord" tick) and a drag moves it by the pointer's travel (`chord.set {at,
to}`, one undo step; snapped to the grid, freed by the mouse map's
`ruler.marker` modifiers, never before beat 0); where a cell meets the next
point, the later point is pressed. With Alt the chord stays and a copy lands
where it is dropped (`chord.set {at, symbol}`), the original drawn beside the
copy while held. A right-click on a chord's name offers Edit chord… and
Delete chord (`chord.remove`), and its creation rows' Key change here… is at
the chord's beat; elsewhere in a cell, the creation rows add No chord from
here (`chord.set` with an empty symbol) after Add chord here… (see **The
annotation menu**).

**Key changes** (ADR-0095) sit in the meter half of the tempo row, in quiet
ink: "F major", "Eb harmonic minor", written with a trailing "?" when this
build cannot read the point. A key that starts on a meter change's beat
follows the meter's label; any other has its own tick. Each label stops short
of the next flag in that half (a key or a meter change), ending in an
ellipsis when the words do not fit, or showing none. The key that holds at
the view's left edge, its change scrolled out of view, is named there
without a tick, as the held chord is; it is not a flag (it does not drag,
and the menus and double-click act on the beat under the pointer). A
double-click on a key's label opens a field with its words: a tonic and a scale ("Eb major",
"F# dorian"; the scale's spaces are its underscores), Enter runs `key.set` at
its beat, and text that is not a key is a `key.text` message with the field
kept. A right-click on a key's label offers Change key… and Delete key change
(`key.remove`); elsewhere, the annotation menu's Key change here… opens the
field at the grid beat under the pointer, filled with the key that holds
there (C major when none). A double-click on a meter change's flag edits it
(see **Tempo and meter**). A press on a key's label and a drag moves it to
another beat on the grid (Shift: free), keeping its key (`key.set {at, to}`,
one undo step); the key is drawn in the focus colour where it would land
while held.

**The annotation menu.** A right-click anywhere in the rows below the bars
and time rows (tempo and meter/key, regions, chords when shown, markers),
on an object or on empty space, opens one menu (`ruler.menu`): first what
the pointer is on (a tempo point: Edit tempo… and Delete tempo change; a
meter change: Edit meter… and Delete meter change, both deletes disabled on
the first point and bar 1's meter; a key change, a chord, a region or a
marker, as below), then, under a rule, what can start there, at the grid
beat under the pointer: **Add chord here…** (the chord field; left out on a
chord's name, whose Edit chord… is the same), **No chord from here** (inside
a chord's cell, past its name), **Key change here…** (left out on a key's
label), **Tempo change here…** (the BPM field, filled with the tempo there
and selected, Enter inserting a point with `tempo.set`, a ramp it falls in
split along its course; left out on a tempo point), **Meter change here…**
(the meter field at the bar under the pointer, filled with the meter there,
Enter running `timesig.set`; left out on a meter change), **Add region
here…** and **Add marker here…**. These are the same whether the chord row
is shown or not. The
last two open a name field at the pointer, filled with the next free
"Region n" / "Marker n" and selected, so Return alone adds it; Enter runs
`region.add` over the loop range when the pointer is inside it, else over
four bars from the bar under the pointer, or `marker.add` at the grid beat
(one undo step each; an empty name adds it unnamed).

**Regions and sections.** A right-click on a region offers Rename region…
and Delete region, and on a section (a region with `section` set, as
`region.add` makes it) **Capture as scene** (`scene.capture {region}`, one
undo step): a launcher scene named after it from the items inside it, one
clip per track (§4.15). A refusal from a ruler edit (no item in the section,
several on one track, one across its edge; a tempo out of range) shows the
command's message in the status line.

**Empty project.** Drop audio or MIDI on the empty lanes to make a track.
With at least 165 × 100 units available the lanes show a drop target and
the **Add track**, **Import** and **Open project** commands. Below 390 units
wide the commands use icons. A design-specific illustration appears when
the space is at least 266 units high and over 280 wide. The track panel
keeps its Add track control even when the drop target cannot fit.

**Item appearance.** An item is drawn in its own colour when it has one
(`item.set {color}`: a track colour's name or "#rrggbb"), else in its track's
colour (§7), else in its strip type's (`Lanes::itemColor`). The instanced
body has a rim, a design-specific radius and an 18-unit name bar.
The bar carries the
label in bold ink and the item's marks (padlock, snowflake, timebase badge,
take count, and a following take's mark). A heard take that follows its
context (ADR-0098 amended) is marked as a launcher cell marks a following
clip: the Follow arrow (`views::kFollowMark`) and the take's own key where
its content starts, short ("→D", "→Dm": `views::takeFollowMark`), in the
name's ink, left of the badges; a take that does not follow, a baked one
included, carries none. The label is the heard take's name; an unnamed audio take is
called by its media file, without the folder and the extension; an item with
neither draws no name on its lane (`Lanes::itemLabel`; elsewhere it is
"*track*'s item at bar *N*", §4.1). A stretched take adds its rate. An
item that begins before the view keeps its label at the view's left edge. An
item whose top is scrolled above the view has its bar out of sight, and its
label and marks with it: they are not redrawn on the body. An
item under 36 units high has no bar. Its label takes its ink from the face
itself. `ui::clipStyle` chooses colours for the title and content on their
respective surfaces. Reference contrast ratios are at least 4.5:1 for
label ink, 3:1 for content ink and 2:1 for muted content ink, before
overlays and opacity. The heard take keeps the face behind its waveform
or notes and a rim around the lane. A frozen track adds a snowflake and a
broken baseline.
A following take's notes are drawn where they sound: each heard occurrence
from `model::soundingNotes` (cached by the session's version, since a
context edit moves them without touching the item) at its song beat and the
pitch it sounds (`views::drawSoundingBody`); a take lane of another take
draws as written. The waveform and the notes are drawn by
`views::drawAudioBody` and `views::drawMidiBody` (`item_body.h`), which know a take, a rect and a
content window (where each second or beat of the body's content lands, its
length, the part in view, whether the take loops) but not the item, so
anything that shows a take's content in a box draws it the same way; the
lanes build the window from the timeline. A
fade is drawn over the body, under the name bar (`Lanes::fadeArea`): its gain
curve, and a shade over the part of the body above the curve, so the waveform
dims where the fade takes it away. The fade handles stay at the item's top
corners. A muted item, an item of a lane-muted master and a frozen track's
items are dimmed. A selected item is lit by a wash of its own colour and
outlined in the focus colour, two units wide, with a one-unit line of the
ground inside the outline: on an orange or red item, whose body is near the
focus colour's hue, the line keeps the outline apart from the body. All
three are drawn on the overlay with the drag ghosts, so selecting repaints
no lane.

The core arrange gestures (P0) let you drop files onto tracks or the timeline,
move items, trim edges, split (S), duplicate, slip (Alt-drag), stretch, drag
fade and crossfade handles, and switch takes. Stretching shows the rate and
pitch-preservation mode. Automatic crossfades leave manual fades alone
where two audio scores overlap with the earlier release and the later
attack intact. Both active takes must still have their rendered media.
After the move, copy, trim or stretch, the earlier edge must reach its
source end and the later edge must start at or before its source start
(within a frame, at a period boundary for loops). A split or trim across
a sounding note gets the usual crossfade.
Each gesture previews locally (a ghost) and commits **one** command or batch
on release, so a drag is one undo step and never floods versions;
continuous controls (faders) send coalesced `*.set` edits during the drag
and one final value (the bus's gesture coalescing). A pooled TCP row pins
the original track for fader, pan, resize and rename gestures; rebinding
cancels the gesture. Wheel zoom holds the **project cursor** (the playhead,
the transport position the position display shows) still while the view
follows the playhead (by page or smooth), or the mouse pointer when following
is off; a cursor outside the visible
lanes falls back to the pointer. Keyboard zoom (`ui.arrange.zoom_in/out`:
= or Shift+= or Keypad +, - or Keypad -) anchors at the playhead. The
timeline's start stops the view, so zooming out near it pulls the anchor left
on screen; zooming back in returns it to where it was, as each step holds
the anchor where the first step of the run found it. The run ends when anything
else moves the view in time (a scroll, follow, the scrollbar), the cursor
moves, or (with the pointer anchor) the pointer moves. Horizontal zoom is continuous;
vertical track height per track and global.

**Edge scroll.** A drag in the lanes or the ruler that is held within 24
units of the lanes' left or right edge (`ui::kEdgeScrollZone`), or past
it, scrolls the view in time that way: 120 units per second at the zone's
start, 30 more for each unit further out, at most 2400. The thing in hand
stays under the pointer, so it moves along the timeline as the view does
(the press point goes with the content: `ItemGestures::scrolled`), and the
drop lands where the pointer is. A move, a take dragged out of its item
and a marquee also scroll the rows at the lanes' top and bottom; a trim,
slip, fade or point drag stays on its row. It stops when the pointer
returns inside, at the release, when the drag is cancelled, and at the
timeline's start. The view advances by the time since the loop's last pass
and asks for frames only while it moves. The zone, the speed and the time
step are one piece of code for every view that scrolls this way
(`supple/ui/edge_scroll.h`): `ui::EdgeScrollClock` gives the step, never
more than 50 ms, so a stalled frame is a short step and not a jump, and
nothing on a scroll's first pass. `ArrangeView::poll`, `MidiEditor::sync`,
`Mixer::sync` and `RackWindow::tick` take the pass's time, with no
default: the app loop gives each of them the one time it read for the pass,
and a test gives its own, so none can start a scroll's clock at the real
time without saying so. `autoScroll(seconds)` on each is the step itself.
By default Alt+wheel anywhere over the arrange view, and Ctrl+wheel over the
TCP, adds eight design units per notch to every track row, including hidden tracks and compact folders, preserving
mixed heights and clamping each independently. Fractional wheel deltas work
continuously; expanded rows divide the step among their take lanes. The row
under the pointer stays anchored at the same fractional position unless a
scroll boundary prevents it. Heights are UI state, saved with individual
resizes, without commands or undo entries. Over the lanes Ctrl+wheel
scrolls vertically. Over the ruler there is no row to anchor; scrolling is
clamped normally. Proportional track-height zoom is
removed. Saved absolute `row_height` values still load. All of these are
defaults of two mouse contexts (§6): `tcp.wheel` over the TCP (plain scrolls
the tracks, Ctrl and Alt resize them) and `arrange.wheel` over the lanes and
ruler (plain zooms, Shift scrolls in time, Ctrl scrolls the tracks, Alt
resizes them; other combinations do what the plain wheel does). Either can
bind any combination to scroll the tracks, scroll in time, zoom in time or
resize every track. Where the binding zooms, a sideways wheel scrolls in time;
a zoom over the TCP holds the lanes' left edge when it anchors at the pointer.
A trim moves the same edge of every selected item (and the pressed one) by
the same beats, snapped at the pressed item and clamped so none passes the
timeline's start or the minimum length; locked items stay. Alt on the right
edge stretches the audio items and trims the MIDI ones.
Left trim shifts every take's source offset by the trimmed duration times
its play rate, in the same transaction; dragging the left edge out past a
take's material (down to the timeline's start) and slipping its material
later both leave silence first (a negative offset), audio and MIDI alike. Clipboard track offsets are in
channel order; pasting skips envelope rows and reports items dropped for
lack of a target channel. Project replacement clears the item clipboard.
MIDI thumbnails map offset, rate and loop passes
as playback does. Fade shapes and curve bends share playback's evaluator.
Automation drawing samples only visible time and bounds loop glyph work;
plugin automation interpolates in the playback parameter domain (ADR-0010).

On channels and busses the envelope menu also offers
Width, Pan left, Pan right and Gain compensation lanes, initially flat at
the saved positions or effective boost. The three positions span −100..100;
width reads as percent, dual positions like pan. Compensation reads off/on,
with the same threshold and stepped drawing as mute (≥0.5 is on). Masters
have none of these four lanes.

A strip's envelope menu lists, after its own and its effects' envelopes, its
sends' volume, pan and mute (`env.add {route}`, flat at the send's value;
titled "Send → destination · Volume"). A plug-in parameter's lane is titled
with its effect (the instance's label, else the plug-in's name) and the
name the plug-in's description gives the parameter: "Marram · Filter 1
Cutoff" (`views::envTitle` with the lane's scale); a parameter the plug-in
does not describe shows its key after the effect. A plug-in described by a
list (a VST3, a CLAP without semantic parameters) gives the lane of a
parameter its modulation or a visible envelope shows the scale of the list
entry whose `id` is the envelope's parameter (`gui::PluginScales`). An item's take FX
automate on the item's track, in timeline position as the model keeps them:
a visible envelope (or a modulated parameter) on one has a lane there like
any other, titled with "(take)" after it, and it follows the item to
another track. It plays only over the item (`model::itemSpan`), while its
take is the active one: the lane is washed with `ground` at 0.55 elsewhere
(all of it while another take is active), as a held track's items are
dimmed, its title clear (`Lanes::dimmedLaneSpans`,
`TrackLayout::takeFxOwner`). A modulation route into a take FX (ADR-0096
M5) asks for its lane with `lane` as any route does, with the band and
**mod**, washed the same way. The item's name carries no mark for it by
default: on a coloured name bar the mark does not read, so the lane and the
inspector's Modulation row carry it. `views::takeNameMark` decides it, and
with `views::kTakeNameMarksShown` on, the name carries it right after it
(the name elides before it), dimmed while every route onto those FX is off
or the track is frozen (`Lanes::Stats::marks`). Points there are edited as anywhere; the
engine plays none of them. Titles that would be the same say what tells them apart: an
effect with another of its name in its chain gets its place there ("Teasel
2 · Drive"), and a take effect's lane says its item ("(take: Stabs, bar
14)", the take's name and the item's first bar) when another item on the
track has the same effect's same parameter, and its own take ("(take: Take
2)", by name or place in the item's take list) when another take of the item
has it, as a copy of the take does (`take.add {from}` copies its envelopes;
by `views::takeLabel`, so a copy of a named take reads "(take: Stabs, take
2)"). A clip's take FX have none here: their envelopes are in clip
time. A send's visible lanes sit under the
strip it leaves, after the strip's own and its effects' lanes; `route.set`
records into them in touch, latch and write like `track.set`.

The main master's (`tr_0`) envelope menu also offers Playrate (ADR-0045);
other strips, including secondary masters, do not. Creating it starts flat
at the saved project rate. The rate menu's `Master envelopes...` entry and
the key-bindable `Master: envelopes` action open this menu even when the
master strip has no arrange row. Visible master automation lanes appear
above the master's child tracks, after the master's own lane when it has one
(armed or holding items, ADR-0057); the children keep their depth either way.
Items on a master's lane are edited as on a channel's (move, trim, split,
fades, gain, copy and paste); only audio items land there: a drag, paste or
take-out of a MIDI item does not offer a master's lane, and a paste counts such
items as dropped. Audio files dropped on it become items of the master. Playrate
uses the existing lane, visibility, point
editing, shapes and automation-item controls. Its scale is logarithmic over
0.25..4.0 with a 1.0 reference at mid-height, ratio text such as `1.000x`, and
its own clipboard unit. Empty lanes use the saved scalar as their fallback
and redraw when that scalar changes. The lane display range is independent
of the transport knob's per-project display range. In the staged engine the
curve is editable and saved, but audio application remains pending.

**Menus.** Items have two menus that share no entries. A right-click on an
item opens the item menu (`ItemGestures::itemMenu`): **Cut**, **Copy**,
**Paste** (at the pointer's beat on the grid and its channel), **Duplicate**
(after the selection), **Delete**, **Consolidate items**, **Heal splits**,
**Split item at cursor** (S), **Split item at prior zero crossing**, **Mix to
new track**, then **Edit MIDI** (the item in the MIDI editor) and **Show or
hide the MIDI editor**, then the renders below (for the take under the
pointer). The menu bar's **Item** menu (`ItemGestures::itemBarMenu`, the
chrome's menu source for Item) has the rest, over the selection: **Export…**,
the timebases, the audio warp entries, the take FX and envelope entries and
the take entries below, for the heard take of the last clicked item if it is
selected (else the first selected one); with nothing selected its rows are
greyed and the take entries absent. Rows that do not apply are greyed, not
hidden, apart from the take entries. Several MIDI items are combined with
Consolidate items (engine.md). A right-click on empty lane space opens a menu
with Paste. The keys each action has are shown beside it.
Consolidate items and Heal splits sit beside each other and use the engine's
shared read-only selection planners for enablement. Consolidate captures active
audio with item/take processing and take FX into new media, while track processing
stays live; MIDI and audio partition separately per track. Its background job
reports through the existing status line and publishes all results as one undo
step. Heal is a pure edit for compatible consecutive audio pieces, including the
narrow unchanged Slice-at-hits overlap case; it keeps the surviving items selected.
Both entries are disabled for invalid/incomplete/locked/frozen selections. A lone
MIDI item consolidates only when it has several takes, all MIDI: they layer into
one take. There is no separate merge entry.
`ui.item.consolidate` and `ui.item.heal` are key-bindable actions. Engine details
and exact heal/FX/envelope eligibility are in engine.md; no new dialog or setting.
Both split entries use the project/edit cursor, independent of the menu position,
and skip selected items whose interior does not contain it. The ordinary entry
and S share the same one-transaction selection edit. The zero-crossing entry
skips non-audio active takes and is disabled when none of the selection is audio.
It searches the prepared active-take source up to 100 ms backward, respecting
source offset, rate/pitch, warp and looping. After channel mode it uses the stereo
channel with greater window energy (left on ties), before gain, fades or FX;
silence keeps the cursor, and no crossing falls back to the cursor. Pending
preparation produces a retryable status error. Linked items use the initiating
item's resolved time. See engine.md for the command contract. The toolkit's
`menuItems` accessor exposes borrowed, read-only menu rows for inspection.
**Export…** (Item menu) acts on the last clicked item if selected (else the first
selected one) and is greyed
when its heard take is empty. It opens the system's save dialog (SDL3,
asynchronous, guarded like Save As against a project change) filtered to WAV or
MIDI, starting in the project's folder (unsaved: the media home) with the take's
name (else the item's words from `views::objectName`) plus `.wav` or `.mid`, then runs `item.export`; the status
line reports "Exported <file>" or the error. `ui.item.export` is the key-bindable
action (the first selected item). See engine.md for what the file holds.

**Takes.** An item with several takes shows each in a lane under its name
bar when the row is tall enough (at least 14 units a lane), the heard one
lit and each lane named; a click on a lane hears that take, a swipe comps it
in (below), and the badge cycles takes. The menu bar's Item menu adds, for
several takes: **Show all takes** (a check; UI state, saved in the project's
UI file as `expanded_takes`): the item's row grows to the name bar plus one
lane per take, each as tall as the row's own height, so every take can be
seen, heard (click) and edited; **Explode takes onto new tracks** and **…in
sequence on this track** (item.explode-takes, recording order; this ends
the takes, Show all takes keeps them); **Delete take "name"** for the
heard take (take.remove); and **Keep only the
selected take**: every selected item with several takes keeps only its heard
take (take.remove of the others, one undo step). For an item whose heard
take is MIDI it adds how that take sounds against the song (ADR-0098
amended), each checked as it is: **Play as written**, **Follow the song's
key** and **Follow the song's chords** (`take.set {follow}` as the
inspector's Follow sends it; greyed with the reason when the take cannot
follow), and **Bake into notes** (`ui.take.bake`, a key-bindable action:
`take.bake` on each selected item whose heard take follows, one undo step,
and the status line says what it wrote). The right-click menu's
renders act on every selected item with material that is not locked, audio
and MIDI alike, one item.apply-fx each in one undo step (through the take and
track FX; on the clicked item the take under the pointer is heard first):
**Render with FX, replacing the audio** (mode replace), **Render with FX,
deleting FX** (mode replace, then fx.remove of every effect in the rendered
items' tracks' main chains, after all the renders; the replaced takes' FX go
with them) and **Render with FX as a new take** (mode take). **Ctrl-drag** below the name
bar of an item with several takes takes that take (the lane under the
pointer, else the heard one) out into an item of its own, anywhere on any
channel (take.extract, one undo step; elsewhere Ctrl-drag still copies).

**Comping** (session-model §1.5.1). The GUI makes a comp with `take.comp`,
the call an agent makes, so the two give the same pieces; each gesture is one
undo step. A **swipe** across part of a take lane sends `take.comp {item,
spans: [{from, to, index}]}` with the lane's take over the swiped beats (snapped;
the mouse map's free modifier frees them), which may reach across the comp's
seams to its outer ends ("Comp take"). A **click** on a lane of a lone item
hears that take throughout (`take.activate`, which a looped item also takes);
in a comp it re-comps the pressed piece alone, its core span with that take, so
its own seams are remade and it joins a neighbour playing the same take (a
`take.activate` would keep the old seam fades, and a piece switched to its
neighbour's take would sum one source with itself through an equal-power
crossfade). A click on the take a piece already plays sends nothing. The take
badge and the inspector's Takes list switch a piece of a comp the same way. None
of these sends a **crossfade**: `take.comp` without one keeps every seam the
call does not touch as it is stored, a seam an agent set by hand (its own
length or shape, `item.set` on the pieces beside it) included, and gives the
seams it makes the comp's own crossfade (`model::compCrossfade`: the longest
seam-side fade and its shape; 0 for a hard-cut comp), or on a first comp, with
no seam between different takes yet, its 10 ms, equal power. A crossfade sent
would rebuild every seam with it, so only the crossfade handle and the
inspector's Crossfade field send one.

The lanes draw each **seam** of a comp (`model::compRun`, cached per track and
session version), only where the takes differ on its two sides: a one-unit line
in the items' outline colour across the pieces at the seam's core, with a notch
at its foot, over the two seam-side fade curves. No text. A seam takes the
press six units either side across the pieces' height, in place of the pieces'
trim edges there (a trim inside a comp would break it), except the left piece's
take badge, which a long crossfade can bring within reach and which keeps its
press; the comp's outer ends
trim and fade as any item's. **Dragging a seam** moves it ("Move comp seam"):
one `take.comp` with the two stretches beside it as they are, their shared edge
moved, and no crossfade, so the seam keeps its own length and shape and the
other seams are not touched; it snaps (the free modifier frees it) and stops
1/64 beat short of the seams beside it. The **top of a seam** (the fade
handles' square) is the comp's crossfade: a drag sets its length, twice the
distance from the seam since it is centred there, up to what the shorter side
allows ("Comp crossfade"), showing the length beside the extent while it is
dragged ("12 ms", "1.20 s"), as a stretch shows its rate; the fade handles'
shape click (the mouse map's `fade` context, Ctrl by default) toggles equal
power and linear ("Comp crossfade shape"). Each is one `take.comp` with the
crossfade and applies to every seam of the comp, hand-set ones included; a hard
cut is the length dragged or typed to 0, for the whole comp (the GUI sets no
per-seam length; an agent's hand-set seam keeps its own until the crossfade is
set). **On a track grouped for edits** (`model::linkedTracks`, attribute `edit`)
every one of these is the same `take.comp`, which comps every other track of the
group with items over the stretch with the same spans (session-model §1.5.1,
Edit groups). Each member keeps the seams the spans do not touch, and a seam it
gets takes its own crossfade, so only the crossfade handle and the inspector's
Crossfade field, which send the crossfade, make every member's seams the comped
track's. A click on a lone item there, its badge and the Takes list send
`take.comp` over the whole item rather than `take.activate` (which would switch
it alone), so the members follow (`views::compPieceOf`). A member whose comp the
engine reads as differing from the group's (`take.comp.get`'s
`differing_members`, asked for the group's first track in the order `take.comp`
takes members, `views::compDiffersFrom`: other spans, takes, crossfade or shape,
from an edit that bypassed the group) draws its seam lines broken, every other 4
units, and the inspector shows a **Group** row, "Differs from Close", for one
selected piece of it. The crossfade handle or the Crossfade field on the group
brings it back in step. The other gestures send no crossfade, so a seam that
differs stays as it is, broken, with the row, unless the gesture joins it away
(a lane click that gives the pieces beside it one take). A member's comp with no
seam of its own shows the
difference only in the inspector. A **looped item** keeps the swipe it had before
`take.comp`, which refuses it (`comp.loop`): `item.split` at the swipe's ends and
`take.activate` of the middle, with hard cuts, until its Loop is turned off. Its
lane clicks, badge and Takes list switch with `take.activate`
(`views::compsWithTakeComp`), and its pieces are no comp to the GUI: no seams are
drawn or dragged there, the boundaries trim and fade as item edges do, and the
inspector shows Fade in and Fade out, not Crossfade. The inspector shows the same
for one selected piece (Crossfade, below). Flatten a comp with Consolidate on
its pieces. Refusals (`item.locked`; `comp.group_mismatch` and `comp.group_takes`
when a track of the group cannot follow: a looped item, one over another
stretch, one with fewer takes than a span plays, or a locked one) reach the
status line, and nothing changes. **Alt** held at the
press of any comp gesture (a swipe, a lane click, the badge, a seam or its
crossfade handle) or on a pick in the inspector's Takes list comps this track
alone: `take.comp` with `bypass_groups`, as Alt on the TCP's fader and pan moves
one track alone. A refusal from a group member (its path is
`/args/members/<track>[/items/<item>]`) says so in its hint ("hold Alt to comp this
track alone", `views::compRefusal`) in place of the argument's name; a member's
lock reads "unlock it, or hold Alt to comp this track alone". The comped track's
own refusals keep the engine's hint. The inspector's Crossfade field has
no Alt, so its refusals keep the engine's hint. A group track with nothing over the
stretch, or only one-take items there (a bass beside drum takes), is passed over
(`skipped_tracks`, `no_item` or `one_take`): left as it is, with nothing to show. `take.comp`'s warnings
(`comp.crossfade_clamped`, `comp.crossfade_skipped`, `comp.midi_boundary`), from
a gesture or the inspector, are the status line's transient note (their
messages, joined), as a refusal is: never text on the lanes.

**The marquee.** A drag from empty space, or a right-drag anywhere in the
lanes (on an automation lane: a right-drag, or a Ctrl-drag from empty
space), draws one marquee that selects every item it touches and every
automation point inside it, on any track and in any lane, take envelopes
drawn on items included; with the add modifier (`lane.drag`) it adds to
what is selected. After a marquee that took items and points, Delete
removes both (one undo step) and Ctrl+C, Ctrl+X and Ctrl+V take the items;
after one that took points only, the keys take the points.
The marquee searches each intersected row's time index and appends hits in
row order, then item id order. With the add modifier, the original selection
stays first. Take envelopes use the current snapshot's take owners, so changing
the active take redirects the gesture even when no lane moves.

**Automation lanes.** A lane is a row of the track layout keyed by the
parameter it shows (`views::TrackRow::target`, the envelope's addressing),
with that parameter's envelope when it has one; code asks whether a row is a
lane with `TrackRow::lane()`, so a lane without an envelope (a modulated
parameter) never passes for a track row and never takes an item. A target
has a lane when its envelope is visible, or when one of its modulation routes
has `lane` true (ADR-0096; enabled or not) and the target has a scale: a
strip's volume, pan, width or pan bars, a send's level, a described plug-in
parameter. Such a lane holds the target's envelope even while that envelope
is hidden. A target has one lane however many routes and envelopes reach it.
Under each track, envelope lanes come first, in their order, then
modulated-only lanes by target. Its row sits under the strip that owns the
target, as an envelope's lane does (an FX's track, the strip a send leaves).
Turning the last route's `lane` off removes the lane.
**The curve's colour** is the track's, as its items and notes are
(`Lanes::trackColor`: the track's colour, else its strip type's; a group's
lane takes the group's colour when it has one): the line, its points, the
automation items' boxes and a modulated-only lane's value line. An envelope
that is off draws it at 35 %. The modulation band and live value keep
`signal-cv`, and a take's envelopes over its item keep their own colours.
The mixer lane draws each segment in elapsed project time between its
sample positions. Where a block cuts a ramp or a hold, the exposed parts
still follow the original anchors. Visible loop passes are sampled from
their source, without expanding the whole project for drawing.
**The lane's header** in the track panel, indented under its strip, says
the parameter first and then what owns it, "Filter 1 Cutoff · Marram",
"Volume · Send → Verb" (`views::laneTitle`, `LaneTitle::headerText`; the
lane's own caption keeps `envTitle`'s order). When the words do not fit,
the owner is elided first, then the parameter. Its cells sit in fixed
columns, the same in every lane: **mod** in `signal-cv` (shown while a
route, enabled or not, reaches the target, dimmed in `ink-faint` while
every one of them is off, `views::routeOn`: one click asks the app for the
source, §2), the automation mode (read → touch → latch → write; absent where
a pass cannot write: takes, modules and a launcher clip's effects),
**on** (whether the envelope is heard) and **hide**. A lane without an
envelope (a modulated parameter) has its title, **mod** and **hide**, the
other columns empty. Hide turns the envelope's `visible` and every route's
`lane` off in one undo step; they keep playing. From 32 units tall the
title has a line of its own over the cells; a lower lane puts the cells
beside it.
**The band.** On a modulated target's lane, the enabled routes' span
(`views::modulationBand`, summed as a control's span, §2) is drawn around
the base in faint `signal-cv`, under the curve and any automation items. The
base is the envelope's played value where there is an envelope, and
otherwise the parameter's own value (`views::targetValue`: a plug-in's from
its patch, or its last CLAP value when it has no semantic keys), drawn as a line in
the curve's colour under the lane's caption (the envelope lane's title). Depth adds where the engine adds it (ADR-0096, "Depth units"): in dB
for a volume and percent for a pan or width, and for a plug-in parameter
in its CLAP value, depth × its CLAP range, mapped back through the
parameter's curve (`views::modulatedValue`). A stock plug-in's float
parameter moves along its curve: a log cutoff at 1 kHz with depth 0.1 spans
501 Hz to 1995 Hz. The band clamps to the lane. The app tells the band which sources are 0..1
(`TrackLayout::unipolarSource`, from the rack catalog: every cable into the
Mod Out input from a unipolar, gate or phase output), so their band runs one
way from the base. A switch or the playrate draws no band. While the engine
applies the routes, the lane draws the live value at the playhead: a bright
`signal-cv` stroke from the base to a dot at the base plus the target's
offset (`EngineApp::modulationOffsets`, mapped as the band is). Only the
modulated lanes redraw as it moves (`ArrangeView::setModulationOffsets`,
each pass). A lane without an
envelope has no header controls yet and takes no press. A click on a point selects it (Ctrl+click adds or
removes one) and a click on empty space adds a point there, selected.
Dragging a selected point moves every selected point, in every lane, by the
same time and the same share of its lane's height (one `env.points.set` per
envelope, one undo step); Shift frees it from the grid and Alt+click
deletes a point. A click selects in one lane; the selection names points
by position and value, so points an edit elsewhere removed simply leave it;
a press elsewhere in the lanes clears it. While a lane was clicked last,
Delete, Ctrl+C, Ctrl+X and Ctrl+V take the selected points instead of
items; points copied from one lane paste at the playhead into the lane
clicked last, points from several lanes back into their own lanes, keeping
their offsets in time. A right-click
without a drag opens the lane's menu: **Insert point**; **Select all
points**, **Copy**/**Cut**/**Paste points** (paste at the pointer, replacing
the points over the pasted span), **Delete points**, **Point shape…** (a
second menu: linear, square, slow start/end, fast start, fast end, bezier);
**Insert automation item**, or for the item under the pointer **Duplicate**
(pooled, or a copy), **Unpool**, **Loop** and **Delete**; and **Bypass**,
**Hide** or **Remove envelope** (`env.set active/visible`, `env.remove`).
Points pasted into an envelope of another kind (volume into pan) keep their
height on the lane. The name in a long item's header follows the left
edge of the view. Show the lane title only in the space before the first
visible item. An automation item's header moves it; dragging its right
edge stretches its shape with it (its points and the span they repeat over,
for every item of its pool), and Alt-drag extends or shortens it by
repeating the shape instead. Point edits inside an automation item are refused
when its amplitude has magnitude at most `1e-9`; the message asks the user to
restore the amplitude first. Its source points remain unchanged.

Commands: `item.*`, `take.*`, `fade.*` (as named in session-model §7),
`envelope.*`, `marker.*`, `region.*`, `tempo.*`, `transport.*`.

### 4.4 Mixer

The mixer is a bottom dock that View > Mixer (`ui.mixer`, Ctrl+M, Alt+D;
ticked while shown) and the track panel header's **Mixer** toggle (§4.3, lit
while shown) show and hide.

Strips in track panel order with masters pinned last (several
masters are allowed, ADR-0019), each with the type's visual language; FX
slots, sends (level/pan/tap, with "follow" pan shown), input/arm/monitor on
channels, fader + pan + meters. *(Amended 2026-12-02, ADR-0106:)* the header
shows `Encode` (`mixer.console.encode`) and `Decode` (`mixer.console.decode`)
dropdowns, each opening a menu (`mixer.console.encode.menu`,
`mixer.console.decode.menu`) of None, Console 9, Original, Sin / Asin,
Console 6, Console 7, BShifty and Console Zero with the current choice
checked; a choice runs `project.set {console_encode|console_decode}` (one
undo step), and the labels follow the project. A caption ("Airwindows console
summing") fills the space before **Close**. They replace the Console 9 on/off
toggle. Meters update only when
their entire ancestor chain is visible, and clear peak hold on reopening.

Strips share available room between 104 and 116 units each. Additional
channels scroll horizontally while masters stay pinned at the right.
State cells match the full track row at 22 units high with two units between them.
From top to bottom each strip has these controls.

1. **The colour bar** (`mixer.color.<track>`): the track's own colour,
   across the strip's top.
2. **The header** (`mixer.namerow.<track>`): a channel or buss number, the mark for a buss or
   master (`mixer.type.<track>`, §4.2), a frozen track's snowflake
   (`mixer.frozen.<track>`) and the name (double-click to rename).
   A populated buss has a fold button (`mixer.fold.<track>`) after the name.
3. **The plug-ins**, the one part that follows the panel's height (below),
   under their own line (`mixer.fxrow.<track>`): small "fx" at its left and
   "+" at its right (the TCP's: the chain window, and the plugin browser
   alone), a rule between them.
4. **Group tabs**, when the project has groups, and **the sends**, when the
   track has some (below).
5. **Routing** (`mixer.io.<track>`): an input button (channels; it takes the
   room) and "out" (a click opens the routing matrix, a drag onto a buss or
   master makes a send; on a master it reads "out 1/2", "out 5" or "out —"
   and opens the hardware outputs menu instead, ADR-0056: None, the
   device's stereo pairs 1/2, 3/4…, then each output alone as mono, with
   the port names JACK reports; the current choice is checked and a pick
   runs `track.set {hw_output}`. While the engine is stopped the menu
   offers None and says the engine lists the outputs).
6. **Stereo** (`mixer.util.<track>`) groups polarity and mono (ADR-0022)
   on opposite sides of the rotary pan. The pointer and arc indicate direction
   without side labels. Split modes show two dials side by side.
7. **The state row** (`mixer.state.<track>`): arm, monitor, mute and solo,
   four cells in that order, directly over the fader. A buss has no arm or
   monitor and a master no monitor (a master records its output,
   ADR-0057): their cells stay empty (`mixer.state.1.<track>`,
   `mixer.state.2.<track>`), so mute and solo are at the same place on
   every strip. Each takes a click anywhere in its cell.
8. **The fader and the meter** (`mixer.faderrow.<track>`), then their
   **values**. The scale and meter share a top and bottom edge. Leave
   equal clearance between the meter and the divider above it and the
   readout below it (four units, two in compact strips). Fader travel
   is independent of this inset.

Every type has the same rows, each of a fixed height, so every strip's
chain is as tall and every fader sits at the same height. Between the fader
and the meter is the meter's scale (`mixer.scale.<track>`): 0, then 12,
24, 36 and 48 for the dB under it, at the places `ui::Meter::position`
gives. Each number has a tick that ends where the meter starts, and the
meter draws the same levels as hairlines across both bars
(`ui::Meter::setMarks`), so a level is read on the bars themselves. A
bar's colour belongs to the level, not to the bar (`ui::Meter::colorAt`,
every meter): the meter colour (green) up to -18 dB, the hot colour
(yellow) at -9, orange at -4 and the clip colour (red) from -1 dB up,
blended between them, so a bar that reaches 0 dB shows all four. The peak
is fainter than the RMS over it while both are green and at full strength
from yellow up.
Under the fader is its value (`mixer.value.<track>`); under the meter the
highest peak it has shown since it was last cleared (`mixer.peak.<track>`,
`ui::Meter::maxPeakDb`), in dB with a sign and one decimal, empty until
there is one and in the clip colour over 0 dB. A click on that number or
on the meter clears it, with the held peaks and the clip lights; so does
reopening the mixer. The strip's plug-in chain lists every plug-in,
after a channel's rack slots: one line per rack whose Out feeds the channel
(`racks::racksFeeding`), in route order, with the rack's name on a rack
module's face and a faint "rack". Then come any strip's mod slots
(ADR-0096): one line per rack homed on the strip's track (`Rack::track`)
that holds a Mod Out module (`racks::modRacks`, in rack order). A rack is a
modulator by holding a Mod Out, whatever its name. A mod slot has the same
face with "mod" in `signal-cv`, always drawn, with the name cut short to make
room. A rack slot drops its "rack" tag when the name needs the room. A modulator that also feeds the channel shows
once, where it feeds, as a mod slot, and a rack that loses its last Mod Out
loses its slot. Only a channel homes a rack (a model invariant), so only
channels show them. A click on a
rack or mod slot opens the rack window on the rack (a double-click's second
press does nothing more); a right-click is the strip's. A bypassed plug-in's name is dimmed and struck through; an
offline one's is dimmed inside a dashed outline (their `valueText` ends in
" (bypassed)" or " (offline)"). An empty chain is bare: no text is drawn in
it.
The chain scrolls when it is
longer than its section, and takes the room a strip's
unused rows would leave (sends show only when there are some, two rows of
them, scrolled by the wheel or a bar when there are more; busses have no arm
row, masters no monitoring). A send's text brightens under the pointer; a
click on it opens the routing matrix, as "out" does, and Alt+click or Delete
in its right-click menu removes it (`route.remove`, one undo step). The wheel
over a fader or pan moves it (Shift finer) and elsewhere scrolls the strips.
Alt+click on a plug-in removes it
(`fx.remove`, one undo step); a double-click on the chain's empty part opens
the plugin browser for that strip. A double-click on the strips' empty space
(not on a strip) adds a channel; a right-click there offers Channel, Buss or
Master, as the track panel header's **Add track**. A right-click on a strip's fader, pan, mute,
solo, arm, polarity, mono or monitoring button opens its parameter menu, as in
the TCP (§4.2); elsewhere on the strip, the track menu. A send dragged from "out" draws a wire from the
button and outlines the strip it would feed, as in the TCP. The
panel's top grip resizes the insert area. A double-click restores the
default 480 units, with room for five 20-unit slots. The preferred minimum
of 414 fits two. In a full-height tab on a short screen the meter and fader
travel can shrink to leave room for the readouts and at least one slot.
Below 258 units of channel space, the strips scroll vertically together.
The mixer header, track colours and track names stay in place. Keyboard
navigation scrolls the focused strip clear of the pinned buses, with its
controls below the name. Only visible strip content receives drops.
The preferred height lives in the sidecar's `mixer` section. Dragging a plug-in within its chain
reorders it (`fx.move`); dropping it on any part of another strip copies it, with
its live settings, last in that strip's chain (`fx.copy`); with Ctrl held the
drop copies the plug-in's whole chain, in order (the chip reads "chain (N)").
A right-click on a plug-in opens its own menu: Rename… names that instance
over its slot (`fx.set label`; an empty name goes back to the plug-in's);
Duplicate copies it, with its live settings, right after itself (`fx.copy`);
Delete takes it out, as Alt+click does (`fx.remove`). Dragging a strip's
empty part moves it among its siblings (`track.move`, an
index among its parent's children; `views::reorderMoves` in `track_layout.h` computes it, shared
with the TCP). A drag shows an insertion bar or a target outline; Escape or a
drop outside the strips cancels; each is one undo step.

**Edge scroll**, as in the arrange view (§4.3, the same zone and speeds): a
strip, a plug-in or an output held within 24 units of the left or right
edge of the strips that scroll, or past it, scrolls them that way, so a
drop can reach a strip that is out of view. The masters, pinned at the
right, do not scroll, and a plug-in or an output held over one of them,
where it can be dropped, scrolls nothing; a strip held there is past the
edge of the scrolling strips and scrolls them on. The drop is resolved
again at every step. At an end
of the strips it rests until the pointer moves. `Mixer::sync` advances it
by the shared clock (§4.3); `Mixer::autoScroll(seconds)` is the
step.

A plug-in held over its own strip within 24 units of the top or bottom of
that strip's plug-in list, or past it, scrolls the list the same way and by
the same step, so a drop can reach a place in a chain longer than the list
shows; over another strip it scrolls no list. The first and last rows in
view lie inside those zones, so the zone a plug-in is picked up in does not
scroll until the pointer has left it once, into the list's middle or past
its end. The insertion bar stays in the list: at its edge for a gap that is
scrolled out of view.

A plug-in list keeps the place it is scrolled to when the strips are
rebuilt after an edit, clamped to the new chain; a new project's lists
start at their tops.

A strip reorder ignores destination strips removed from the model before the
next mixer sync; stale displayed rows cannot become drop targets.

`Mixer` retains its last displayed `std::shared_ptr<const model::Session>`
(`displayed_`, reset when hidden or rebuilding), `projectGeneration_`, typed
`model::Id` on each strip/VCA strip, `sendRows_` (`Id` → send button), and
`edited_` (controls or strips touched since the last sync, recorded on edit
and drag end while rejecting stale project generations). `Mixer::follow()`
skips work only when generation, `FxAttention::poll()` and
`app_.versions().head()` match `displayed_` and `edited_` is empty, so
optimistic control values sync back to the model after a refusal or an undo
within the same frame. Otherwise `sameStripLayout` compares `project->masters`,
`racks.sameStorage` and the layout fields of `tracks`, `fx`, `modules`,
`modulations`, `routes` and `groups` via `model::entriesMatch` (matching
shared collections and untouched entries by pointer identity, including on
undo), rebuilding only when layout, generation or attention changed.
`Mixer::update()` refreshes console dropdowns, VCA strips, port labels and
non-dragging faders in place, updates `sendRows_` labels only when `routes`
storage and the route pointer changed, and skips remaining strip controls when
`modulations`, `modules`, `cables` and the track pointer are unchanged and the
strip is not in `edited_`, before `follow()` clears `edited_`.

### 4.5 FX chain and plugins

The single FX window switches track/take in place and raises when opened
again. Its first content size is 840 × 560 design units, positioned like the
former centred popup (18% down the main client area, clamped to its edges).
The minimum size is 800 × 360. Content fills the client area on resize.
The header's top left switches the shown track: `<` and `>` step to the
previous and next strip in project order (including folded members, masters
last, `views::stripOrder`), wrapping at both ends, and the title
(`FX: <track>`, with a caret) opens a menu of every strip in that order,
with a divider before the masters and the shown track checked. A switch keeps the Chain or
Parameters tab; from a take's chain it goes to a track's.
Its Add plugin browser, chain/preset/pins menus and parameter MIDI learn
dialog belong to its own root. A strip's standalone "+" / `ui.fx.add` browser
belongs to the main root; the strip's "+" adds to its own track, the `ui.fx.add` action (the actions
list, a key) to every selected track (one undo step). Neither asks for a track. Both browsers reload shared favourites on open and
immediately before applying a toggle, preserving edits from another still-open
browser. A failed reload reports an error and does not overwrite the file.
For MIDI learn's "when focused" gate, the FX OS window must have keyboard
focus and a node in that root must be focused (including a nested dialog).
Project replacement closes every FX-root popup (browser, menus and learn),
hides/clears save prompts, and resets pending track/take/effect requests before
refreshing the new project, even when its ids match the old ones. The input
boundary checks the generation too, closing stale overlays before another
floating-window event in the same SDL batch can invoke them.

When the plug-in changes under an existing effect ID, the FX window also
discards that plug-in's parameter and modulation drags, pending typed values,
menus and preset prompts before dispatch. Wet level belongs to the effect,
so a wet drag continues. The lane views look up parameter ranges again, even
for keys with the same spelling. An open native editor follows the replacement
in its existing window with the new title when possible. The window closes
if the engine has no instance to show. Undo and redo follow the same rules.


Native editor parents are tagged X11 XIDs, Cocoa NSViews or Win32 HWNDs
(ADR-0040). Local CLAP and VST3 views embed into an SDL editor container.
Windows bridged views use the same HWND across processes. macOS bridged views
float in a bridge-owned NSWindow; no empty SDL editor window is created.
The bridge applies resize/show/hide and user-close itself and reports closure
through its existing notifications. Replacing a Cocoa bridged instance opens a
fresh child-owned window; the other editor paths retain their SDL container.
Cocoa bridge placement is remembered like any editor's, in
the UI file's `plugin_windows` section: the bridge reports its window's content
frame (points, top-left origin of the primary display, the space SDL positions
use) as it moves or resizes and when it closes. A host-requested close stores
the final reply before removing the editor entry, including when no service
pass has observed its frame yet. `PluginWindows` stores it per
effect, arms a UI-file check when it changes, and on reopen sends it back with
the open request when `restoredEditorFrame` finds it still on a display (else the
bridge places the window itself; a size is sent only for a resizable editor). The
stored form is unchanged, so older projects load as before and files carry
over between modes. Cocoa bridge focus is not
included in the DAW's MIDI-learn focus predicate. The DAW sends
its owner's NSWindow.windowNumber as the Floating handle. Bridge windows use
normal level and order just above that number on open/reopen without activating
the bridge or taking key focus; other applications can cover them normally.
`PluginWindows::appActivated()` repeats this ordering for open Cocoa bridged
editors when the DAW's main window regains focus (`SDL_EVENT_WINDOW_FOCUS_GAINED`
in the GUI main loop). Cross-process transient ownership is unavailable. Windows keyboard accelerators/IME depend on the
plugin's native child; the DAW does not forward shortcut messages.

Window sizes/placements remain design units. Pixel editor sizes on
Linux/Windows use pixelRatio when converting observed geometry/placements;
container sizing goes directly from editor pixels to SDL window coordinates
using pixel density, avoiding integer design-unit rounding at fractional DPI.
Cocoa editor sizes are already points.
The GUI worker's inputScale maps SDL event coordinates to design units. Opening
uses the window's current pixelRatio; when it later changes (the editor window is
dragged to a monitor with another scale, or the system scale changes, which SDL
reports as a display-scale or pixel-size event), `PluginWindows` tells the
plug-in through `Instance::setEditorScale` and gives the window the size it
answers with, local or bridged, CLAP or VST3. The scale change is not treated as
a user resize, so the editor keeps its logical size. This is active where
pixels are the editor unit (Windows, and X11 where SDL reports a changed
pixelRatio); Cocoa editors use points and are never sent a factor
(sandbox.md §1).
Native run loops deliver local editor input; timers remain GUI deadlines.
Linux/macOS FD readiness uses the shared watcher; Windows advertises no CLAP
POSIX FD support. Display tests remain opt-in, never enabled by normal CI.


**Rack devices.** A channel that racks feed (a route from a rack's Out
module to the channel, as its record input) shows each such rack first in
its Chain tab, above the input chain, as a Rack device (`RackDevice`,
`daw/gui/app/rack_device.h`): the rack's name, "rack", and Open (the rack
window on that rack; a double-click anywhere on the device its knobs leave
does the same, as a double-click on a plug-in's row opens its editor).
Each row's second line starts with a badge saying where the plug-in runs:
`in-process`, `shared bridge` or `isolated` (its own process); for an fx on
`inherit`, where the plug-in isolation preference placed it when its
instance was made, with `(default)` (`fx.describe isolation_effective`,
ADR-0081). `· offline` and `· failed` follow when they apply.
A failed effect (`EngineApp::reportedFailures()`, updated on `EngineApp::tick()`
with each failure's reason and optional crash report ID) shows its mode in
`ink-quiet` followed by "failed" in `meter-clip` on the second line, with
**Restart** on the first line. When a bridge death left a crash report
(`incident`, matching `fx.failed` and `engine.status.failed_errors`), a quiet
**Show report** button sits beside **Restart** and raises the main window to
open the crash viewer (Help > Crash reports…) on that incident. If that report
is missing or pruned, the viewer notes "That report is no longer on this
computer. These are the ones left." in its status line with no selection.
Below come the knobs of its Macro modules
(`com.suppleaudio.rack.macro`), grouped under each Macro's label (else
"Macro"). Only a knob whose output (`macro_N` out of `out_N`) is cabled
is shown, named after what its first cable reaches: the far module's title
and its knob's or input's name, the name's first letter lower-cased unless
it is an initialism ("Filter cutoff", "Amp CV"); a plug-in parameter by
its name as the plug-in writes it ("Bracken Mod Rate"); and "+N" for the
output's other cables. Plug-in parameter names come from
`racks::PluginParamCache`, shared with the rack window's sockets: a
plug-in is asked once per fx (a scratch instance) and again only when that
fx holds another plug-in or version. A Macro with no cabled knob is left out. With none, the
device is only the name and Open: the GUI does not guess at other
"performance" knobs. A knob's drag runs `module.set` as one undo step (its
gesture); a double click resets it; its right-click offers a rack knob's
menu (MIDI learn… and Remove MIDI learn, Show or Hide lane, Reset to its
default, `racks::knobMenu`, shared with the rack window). A refusal of
any of these (`racks::kKnobCommands`: `module.set`, `module.learn.set`,
`module.learn.remove`, `env.add`, `env.set`) is said in the status line in
the GUI's words, from the command, the code and the argument
(`racks::knobRefusalWords`; a modulation cycle by the Modulation words,
§2): what was being done, then why ("The knob's lane could not be shown:
the knob already has a lane."), never the engine's message, its hint, a
command's name or an id. Each code the commands declare or answer for the
GUI's arguments has its words, a test walks them; a code with none (one
the GUI's arguments never meet) says what was being done and the code:
"The knob could not be set (schema.type)." The
knobs follow their Macro's telemetry, so automation moves them as it
plays: the window reads the shown Macros' telemetry every 33 ms
(`FxWindow::nextDeadline`) and watches only those modules. Telemetry
subscriptions are shared with the rack window (`racks::Watchers`: a module
is watched while any view reads it). The devices are rebuilt with the
chain when the project changes (a cable, a label), not while a knob is
being dragged. The window is this home because it is where a channel's
devices are shown whole, one channel at a time with room for eight knobs
in a row, and it already switches channels and offers a parameter's
learn and automation. The mixer strip's chain is one line per plug-in, so
a strip shows a rack as one line too, its rack slot (§4.4), which opens
the rack window instead.

The chain numbers its slots. Add opens a browser over the plug-in scan
cache. **All**, **Instruments**, **Effects** and **Favourites** filter the
results alongside the search field. It lists
favourites and stock plugins first. A stock plugin's row says what it is
after its name, from its first CLAP feature after the main category
("Ghyll (reverb)", "Yarrow (eq)", "Marram (synth)"), and the search matches
that too. Open the same browser from a strip's "+" to see that track in
the title. Drag a chain row to the insertion bar to reorder it. Escape
cancels. Alt+Up/Down (`ui.fx.move_up/down` in `fx`) move the selected
effect. Bypass and offline have separate controls. A double click on a
row opens that effect's own GUI. A left double click below the last row or
under an empty section's heading opens Add plugin, as in the mixer. The
input section adds input FX and a take section adds take FX.
Single and right clicks on empty space do not open the browser. Ctrl+click adds a row to the selection (or takes it out)
including the active row; effects moved out of the displayed track/take chains
leave the selection. Shift+click selects the rows from the last one clicked; on a row of a
multi-selection, bypass, offline and Remove act on every selected effect in
one undo step (the editor button and a double click open only that row's
editor), wet/dry, per-FX latency and CPU, preset
menu, a **MIDI out** button for a track-chain plug-in that sends notes
(`fx.describe` `outputs_notes`; others show none) reading "MIDI out: replace"
or "MIDI out: merge", whose menu (`fx.midiout.menu`) checks **Replace the MIDI
it hears** or **Merge with the MIDI it hears** (`fx.set {midi_output}`, one
undo step; ADR-0068); beside the main chain's **Chain** heading, when the
choice changes something (a plug-in in the chain sends notes, or two or more
take them) or `chain_midi` is not the default, a button
(`fx.chain.midi`) reading "MIDI: through the chain" or "MIDI: instrument
only" whose menu (`fx.chainmidi.menu`) checks **MIDI through the chain: each
plug-in hears it** or **Only the instrument hears MIDI (before 2.10)**
(`track.set {chain_midi}`, one undo step); and the plugin's own GUI (native view/child of an SDL window, or a
bridge-owned Cocoa window; ADR-0040, `clap.timer-support`, resize negotiated from observed
geometry). For plugins without a GUI — and always as a second tab — a
**semantic parameter panel** generated from the plugin's semantic schema
(units, ranges, enums, groups): the same description an agent reads, so the
human and the agent see the same names and units. Stock plugin editors are
the template's Pugl editors. Every writable parameter row of the panel
(semantic, and a plain plug-in's listed parameters) has a **MIDI** button
that names its learned control ("CC 21") or opens MIDI learn (ADR-0027): the
learn dialog says "Move the MIDI controller you wish to assign", shows the
control moved last (kind, number, channel, input), offers the CC mode
(absolute, relative 1/2/3, toggle), any input or only that one, enable only
when the effect's track (or a take FX's item) is selected, when its FX window
or editor has the focus, or when one of them shows, and soft takeover; OK
binds through `fx.learn.set`, Remove (when bound) through `fx.learn.remove`.
The same dialog learns a strip's, a send's or a VCA's own control (ADR-0058,
from the control's right-click menu, §4.2, §4.4, §4.6): it offers soft
takeover for a level or pan, and a button's CC mode starts at toggle; OK binds
every target in one undo step (`track.learn.set` / `route.learn.set` /
`vca.learn.set`), Remove frees them.
A plug-in without semantic parameters lists its plain CLAP parameters
(`fx.describe`'s array): read-only, except one `fx.describe` marks
`modulatable` or `modulatable_by_envelope` (any VST3 parameter that is
automatable and continuous), which gets a slider over its declared range (linear; stepped
values round) and its value, set by CLAP id through `fx.param.set` (a drag
is one undo step), carries its modulation as a semantic slider does, and
opens the parameter menu below without a lane (a plain parameter has no
lane scale).
A right-click on a semantic parameter's row opens its parameter menu
(`fx.param.menu`): **MIDI learn: Gain…** (writable rows), **Modulate:
Gain…** (greyed unless `fx.describe` marks the parameter `modulatable` or
`modulatable_by_envelope`, or while its track is frozen; ADR-0096; for the
latter `modulate` first adds the one-point envelope that carries the
route) and **Show lane** / **Hide lane** as in
the strips' menu (§4.5).
MIDI learn is one app-wide session across roots: opening another dialog closes
the first and its nested menus. Owner tokens prevent deferred destruction of
an old dialog from disabling the new listener. While the dialog is open
nothing learned moves. Latency badges refresh after effect model edits,
host replacement and live latency changes. File-descriptor service startup
and poll failures are reported; editors requiring unavailable FD service
cannot remain open. App instances use the app-wide local descriptor snapshot; caller-owned editor
instances use their editor serial. The registrations share one watcher, including
when no editor is open. Watches suspend before model/input commands can close
or reuse descriptors, and a poll overlapping a changed set is discarded.
App timers are serviced once by EngineApp; editor service adds deadlines only
for caller-owned local instances. Readiness reaches its original registration. Plugin show/hide requests change the parent window's
visibility while retaining the editor and its timer/FD service. Close takes
precedence; when show and hide are coalesced together, hide takes precedence.
Opening an existing hidden editor shows and raises that same window. Each
effect's editor reopens where it was last, at its last size when it is
resizable (a plug-in may adjust the size it is offered); placements are kept
per effect in the UI file's `plugin_windows` section (`{fx id: {x, y, width,
height}}`), so they survive closing the project. A position no longer on any
display (a monitor that is gone) is not used. The header's **Save chain…**
shows a name field for a chain preset (fx.chain.save) and **Load chain…** a
menu of saved presets (fx.chain.list; a click appends, Shift replaces);
pressing either button again while its field or menu shows closes it. A right
click on a preset in the menu offers Delete (fx.chain.delete). Each
effect's row has a **presets** button beside params and Remove (plugin
editors keep no preset bar of their own): its menu lists the plugin's factory
presets under "Factory" and the user's under "Saved" (fx.preset.list), then
"Save preset…". A click loads one (fx.preset.load, one undo step); "Save
preset…" shows a name field under the header (fx.preset.save; a name that
exists asks for a second Save, which replaces it). A saved preset has a
delete mark at its right, and a right click on it offers the same Delete
(fx.preset.delete); factory presets have neither. Pressing the button again
closes the menu. Commands:
`fx.*`, `plugin.*` (scan/describe), `param.*`, `patch.*`.

### 4.6 Routing view and matrix

The routing matrix is one separate utility window. Its first content size
is 860 × 560 design units (minimum 800 × 360), positioned like the former
popup: centred from the View action, or below the strip's "out" button with
above-anchor fallback and edge clamping. Remembered geometry takes precedence.
The grid expands with the client area; its channel menu opens in the same
window. The panel Close button, WM close request and unhandled Escape all
close this panel without quitting the app. Each routing tab opens with keyboard
focus on the grid, so Ctrl+A and Delete work immediately without first
clicking a cell; opening another kind of floating panel retains its own focus policy.


The header switches **Audio | MIDI | Hardware MIDI | Hardware Audio** (ADR-0067/0072), four latching tabs with the
active mode lit in the accent colour. A mode change reloads the model once;
clicking the active tab keeps its selection. The mode persists in the
`windows.routing.mode` UI sidecar field. Audio mode is the existing grid; MIDI
routes do not appear in it. The Audio grid pairs sources (strips in hierarchy, hardware
inputs, MIDI inputs) with destinations (parent, strips, plugin keys, racks' In
modules, hardware outputs). A click selects a cell, Ctrl+click toggles one, Shift+click takes
the rectangle from the anchor (the last cell clicked); a click on a row's or
column's name selects all of it (Ctrl adds it, or removes it when it is all
selected; Shift takes the rows or columns from the last one clicked), and the
corner or Ctrl+A every cell. The selection is kept by source, pair and
destination across reloads. A double click on a cell without a send adds one
(`route.add`; the parent's cell turns the parent send on or off); on a cell
with a send it only selects it, in Audio and MIDI mode alike (Remove or
Delete removes). **Add**
does that for every selected cell that can take one and **Remove** (also
Delete) removes every selected cell's sends (the parent's: the parent send
off), each one undo step. The controls act on every send in the selection,
one undo step per edit: tap, a horizontal fader for the level and a pan
control (the strip's own widgets; a drag moves each send by the same amount
from where it began, silence staying silent, and a one-shot set gives all the
same value; `route.set` with a gesture, so it records automation like the
fader), channels (the choices of the anchor's send; each goes to the selected
sends from the same source pair whose destinations have those channels),
polarity and mute (on for all unless all are on). They show the anchor's
send, else the first selected; with no send they are disabled and
neutral. A right-click on the tap buttons, the level, the pan, polarity or
mute opens that control's MIDI learn menu (§4.5) for every selected send
(`route.learn.set`, ADR-0058); moving the level or pan makes the anchor's
send the one "Routing: last touched send (MIDI CC)" follows (§6). Cells that `route.strip_type` would reject are drawn
disabled with the rule as their tooltip; record-input assignments appear in
the same grid. A graph view (nodes and edges, PDC per node) is P1. Strips are listed in the
views' order (`route.matrix`): each master's tree with a parent's channels
before its busses, then the masters at the bottom, under the views' labels
(§4.2). A strip's "out" button opens it (TCP and mixer). A strip with
auxiliary channels (a multi-out instrument's outputs, ADR-0021) has a row per
channel pair under its own, named by the outputs ("3/4 Kick"); a cell there
sends that pair to the destination's main pair, and its channel menu keeps
the pair while choosing the destination's.
A rack's In modules (rack.md §2.4) are columns after their home channel's
(and its keys), in id order, named "<rack> » <In>" ("Shimmer » In 1") with
a teal mark (keys' is violet; neither hue is a strip type's). A cell sends
into the module (`route.add {from, to: mo_N}`) and edits and goes as any
send; an auxiliary pair's row sends that pair to the module's pair. Masters
are refused as for strips, and a strip the rack's Outs reach (its home
channel, and whatever that feeds) is listed as a cycle ("it would feed back").
A rack's Out and a channel's hardware or MIDI input are record inputs;
Audio mode leaves those and all MIDI sends out of its send count.
A channel's racks' Out modules (ADR-0075) are rows after its own (and its
auxiliary pairs), one level in, named "<rack> » <Out>" ("Pad » Out 1") with
the teal mark. Only buss and master cells are open (a rack send, added after
the destination's decode); channels, keys and In modules are disabled with
"a rack's Out sends to busses and masters", and a buss that feeds the rack is
listed as a cycle. A rack send counts and selects as any send, but has level
and mute only: with one selected, the tap, pan, channels and polarity
controls are disabled. Its being its channel's input is not drawn. The
status line over an Out row's cell names the rack's home, whose mute and
solo its sends follow ("Pad » Out 1 → Verb: -6.0 dB; follows Pad's mute
and solo — click to select"), and leaves out the tap.

MIDI mode lists channels in hierarchy order, then their racks' Note Out
modules indented below them with teal rack markers. Columns are channels, each followed by its
racks' Notes modules. Busses, masters, plug-in keys and In modules are absent.
MIDI sends use the `midi-send` theme token (teal), distinct from strip send
colours. The usual selection, double-click and Add/Remove gestures apply. The controls show pre-FX, post-FX
(`pre_fader`) and post-fader taps, mute, From channel (All or 1–16) and To
channel (Original or 1–16). These edits act on selected sends in one undo
step; right-click learns mute only. Audio controls are hidden. The action
`ui.routing.midi` opens this mode, including in offscreen snapshots.
Hardware MIDI mode (`windows.routing.mode: "hardware_midi"`, action
`ui.routing.hardware`) prepends hardware input rows to the channel/Note Out
rows and appends hardware output columns to channel columns. All channels
are available, including empty channels that can receive MIDI. Notes module
columns remain in MIDI mode. MIDI colours and MIDI controls apply. Input to
channel cells edit `track.set {record_midi: name}`; Remove clears that existing
assignment. Wildcard (*) cells have an outlined asterisk; they represent one
shared input assignment. Removing only part of a wildcard assignment refuses
with a status message; select every cell (or its column) to clear it. On a
machine with one input, selecting its sole wildcard cell is the whole assignment.
Replacing an input reports "replaces <old input>" in the status line.
A channel has one input of any kind; choosing a hardware MIDI cell replaces
its hardware audio or rack Out and reports that replacement. Hardware input
to output cells are blocked; route through a channel. Missing ports named in
projects/preferences remain visible with warnings in port status. Hardware input
and output headers use teal socket marks.

Right-click an input row or output column header (`midiPortMenu`) for
Enabled, then on outputs, after a rule, the clock output items (ADR-0073):
Send clock, Send transport, Song Position Pointer, MTC and Clock while
stopped (greyed until Send clock is on); after another rule Reset notes on
stop; last Timing offset… (signed milliseconds, -1000..1000; inputs have
Enabled and Timing offset… only). Checked items show the record's values,
and each item is one `midi.inputs.set`/`midi.outputs.set`. The output
offset dialog previews "adds N ms latency to all audio" as the offset is
edited. Reset notes on stop controls stop/locate releases and defaults on.
Settings apply immediately and the engine saves them in the machine
preferences. An output column whose descriptor has `clock: true` (it sends
clock now: set, enabled, connected and not the sync master's device;
`route.matrix`) draws a small clock before its name. The dummy fixture flag `--dummy-midi --audio dummy` declares
Keyboard/Pads inputs and Hardware synth/Drum machine outputs for offscreen
render checks, without opening devices.

Hardware Audio mode (`windows.routing.mode: "hardware_audio"`, action
`ui.routing.hardware_audio`) has device input pairs followed by masters in
project order down the left, channel inputs followed by device output pairs
across the top. Device headers have socket marks and show backend channel names
when available, numbered channels otherwise. Stored assignments outside the
running device remain visible as unavailable; when stopped, stored device
channels say "engine stopped" instead. Input-to-channel cells edit
`track.set {record_input}`; these replace the channel's MIDI or rack input,
with replacement text on hover and after editing. Only master-to-device cells
edit `track.set {hw_output}` (ADR-0056); channels and busses have no direct
hardware outputs. All other cells are disabled with a reason on hover.
The engine's resolved LTC output header is prefixed `[LTC]` (a missing configured
channel resolves to the device's last output). A master assignment there has a
warning cell (`!`): `LTC replaces <master>'s audio on output N`. Sync/device
changes refresh this view even without a project edit. Send controls are hidden: these assignments
have no independent tap, gain, mute or pan.

Right-click a stereo signal's row or column header for **Split into L/R** or
**Join**. Channels split their input columns; masters split their output rows.
Channel and buss rows are omitted because they cannot feed hardware outputs. The
**Split all into L/R / Join all** applies to every visible stereo signal. The
button is disabled when the view contains no stereo signal.
Splitting is presentation only and never changes assignments. Split signals
are saved as a sorted set of identities in `windows.routing.audio_splits` in
the per-project UI sidecar, alongside mode and geometry; they reset on project
replacement. This keeps the view with the project's channels without adding
engine or project-model state. Device pairs use numbered identities; their split
choices also live per project, so switching projects can show a different split
view of the same machine. Deleted track identities are pruned when saving the
sidecar; device-pair choices remain available across device changes.

A single device-input row assigned to a joined channel selects a mono input
(feeds both sides); an output channel assigned from a joined master selects
mono `(L+R)/2`. Mono assignments use an outlined **M**, including in the
joined view; hover says "mono: input N to both sides" or "mono: (L+R)/2 to
output N". Double-clicking a joined pair cell whose assignment differs from
that pair assigns the complete pair. Record inputs wider than two channels
show their entire map on hover and offer no double-click pair replacement on
lit cells, preserving the extra recording channels. If a command widens an
input before the view refreshes, the stale pair-replacement gesture is refused
with a refresh hint and leaves the complete map intact. An empty cell remains an
explicit new assignment. A split channel/master side can replace
that side of an existing stereo assignment while retaining the other side, including non-adjacent output
pairs. A mono record input `[c]` widens to `[c,c]` before replacing a side,
so its untouched side keeps hearing the same input. Split sides need a single
device channel, so split the device pair first.
The existing model cannot leave an unassigned gap in a stereo input, silence
one master side, or duplicate a master's hardware output channel. Incompatible
cells are disabled with an explanation; duplicate outputs are refused on the
complete edited map. Assign a stereo pair before changing one master side; a record-input side needs an existing mono or stereo input.
A record input or master output remains one assignment: removing only
some of its connected split cells refuses with a hint to select all connected
cells or join the signals. Add/Remove and multi-cell edits remain one undo step;
conflicting selections for the same side or selections containing disabled cells
refuse atomically and name the refused cell. Output uniqueness is checked on
the final map, so a two-cell selection can swap L/R in one edit.

Matrix updates clamp scroll to the current endpoint range; paint uses
endpoint-pair indexes for send and cycle rules and indexed selection lookup.
Hardware Audio partial-removal validation counts each connected cell once,
comparing total and selected counts per assignment.
Commands: `route.*`, `track.set {record_input}`.

### 4.7 MIDI editor

**Launcher clips** (ADR-0097) open here as items do (a double-click on a
clip, Alt+E with a clip selected after a launcher click, or the first MIDI
clip when the project has no MIDI item); an audio clip opens in the pane's
audio form (below). A clip has no place in time: the
roll places it at beat 0 with its own length, so its bars count from its
start; it reads the clip's own context (ADR-0098 X3), in clip beats, as
`midi.edit` does, for the shading, the spelling, the key button, a degree
drag's preview and the chord row, never the project's; its notes take
its launcher colour; the title ends in "· clip"; and the playhead is where
the launcher plays it, hidden while it does not play. Edits go to the
clip's take through the same `midi.edit` and `midi.write` calls, and the
editor closes when the clip is removed (`gui::midiOwner`).

Piano roll (instanced notes; draw, select, move, resize, velocity drag,
quantize, transpose), velocity and CC lanes, and a **notation panel**: the
item's notation text (`libs/notation`) beside the roll, editable with live
compile diagnostics (the compiler's located errors and hints); edits in
either side update the other through `midi.edit` (event edits) and
`midi.write` (notation replacement). The text compiles and is written after
a pause of 300 ms in typing. The pause is counted in the time the loop's
passes are given (`MidiEditor::sync(now)`), from the first pass after the
last keystroke, which in the app is the pass that keystroke woke; a test
steps it by its own time and waits for nothing. A draft that would replace MIDI changed
elsewhere since it was loaded is not written by the pause, leaving the panel or
closing the editor: the panel says so, and Ctrl+Enter applies it over the
change. The panel names notes as the roll's labels do (below); whether the MIDI
changed is judged on the text by the default table, so a key or chord edit,
which re-spells the names without changing the MIDI, never holds a draft. This is the
LLM-native differentiator: the same text an agent writes is visible and
editable by the human. The event list edits notes and CC events; its pitch
cells name notes as the roll's labels do, and a pitch typed in takes one or two
sharps or flats (`F##4`, `Ebb4`, as a chord tone's spelling shows them);
double-click editing requires a row hit and edits that row. Roll gesture
anchors use exact model timing rather than the rounded `midi.notes` query.

**The roll's axis** is item beats from the item's start: a note at source
beat *s* sits at (*s* − start_offset) / playrate. A looped item plays its
content from start_offset wrapped into one loop length
(`model::SourceBeatMapping::sourceOffset`, as its timeline thumbnail
draws it), and its roll wraps the same way, so a split loop's right part,
whose start_offset is whole loop lengths in, draws its notes in the bars
they play rather than before the item. The sounding and written views, the
dim notes outside the item, the take row and the CC lane all share that axis. `midi.get` and
`midi.edit` count item beats without the wrap, so the roll adds the whole
loop lengths over the playrate (`RollState::frameShift`) to what it reads
and subtracts them from the starts and CC beats it writes. The event list
shows the roll's positions (`gui::rollFrameShift`), so its Position column
names the bar an event plays in, and a position typed there lands where the
roll draws it. Tests: test_midi_editor "a looped item's roll wraps
start_offset: a split loop and a slipped loop" and "the event list of a
split loop shows and edits the roll's positions".

**A clip's own key and chords** (ADR-0098 X3). The roll is the one place a
clip is edited, its context included:
- The roll shades before the clip's or item's start and past its end, over
  the grid, and marks the end with a line and "end" as the audio form does
  (none when the end is scrolled out of view).
- What the roll shows on a clip is the clip's context: its key at the start
  names the key button and its keys shade the rows; its key and chords spell
  the notes (where each first sounds, as above); its
  chord points fill the strip's chord row, the last cell ending with the
  clip, and its key points a key row under it (a tick and the key's name at
  each, as on the context track's ruler). A degree drag previews in the clip's key at the note's clip beat, as
  `midi.edit` commits it. The roll's axis is the take's content and the
  context runs in clip beats, so a looped clip's is read through its loop
  window as the engine reads it (`gui::ClipContextAxis`, the engine's
  `clipSoundingBeats`): a note in the window reads the clip beat of its first
  pass (content beat − loop start), one outside it, which never sounds, its
  content beat kept inside the clip. The strip shows the first pass, from the
  loop's start; points in later passes are edited by command, and a point
  dropped or set outside the loop is refused in the status line. Without a
  key the key button is disabled ("No
  key"); when degree mode was on it goes off and the status line says why
  (`midi.edit` would refuse with `midi.no_key`).
- A double-click on the chord row edits the clip's chord there (the chord
  field, as on the project); on a clip without chords a double-click
  anywhere on the strip starts its first.
- A chord cell or key name drags to another beat, as on the ruler: it lands
  on the grid beat it is dragged to (free with Snap off), and Alt copies a
  chord. While in hand a focus line and its name show where it would land; a
  press without a move is no edit.
- A right-click on the strip opens the clip's context menu: **Key…** (the
  key field, "D dorian", at the start of the bar under the pointer; it
  starts from the clip's key there, else the project's), **Chord…**,
  **Remove key** and **Remove chord** for the points under the pointer,
  **Take from the project at bar N** (`clip.set {context_at}` at the
  playhead) and **Clear context**.
- Each edit is one `clip.set {context}`: the roll prints the clip's points
  as the lead sheet in clip bars (`gui::clipLeadSheet`), which the engine
  reads and checks. Refusals (a bad key, a point past the clip's end) go to
  the status line.
- **Notes outside the key.** A note off channel 10 whose pitch is not in
  the key holding at its start is outlined in the warning amber
  (`meter-hot`), and the title counts them, naming the key when one key holds
  over all of them ("· 3 outside A minor", else "· 3 outside the key"). An item
  keeps no link to the clip it was laid from, so this is how a clip laid in
  another key (the `context.mismatch` warning) shows on the item's roll; on a
  clip's roll the key is the clip's own.

Tests: test_midi_editor "a clip in another key than the project's: degrees
preview what commits" (review round 73, F4), "a clip's key and chords are
edited in its roll", "a clip's chords and keys drag to another beat in its
strip", "a looped clip's key is read through its loop: degrees preview what
commits" and "a looped clip's chords and keys drag inside its loop" (review
round 77, L1), "clip context axis: the roll reads each note's key where
midi.edit does", "a clip opens with all its notes in view under its taller strip", "a
clip laid in another key shows its notes outside the key", "a launcher clip opens at beat 0 in its own key and chords", and
"clip context edit: the printed lead sheet …".

**A following take** (ADR-0098 amended, "following is playback"; X4e,
mocks 133 and 134). An item's heard MIDI take whose `follow` is key or
chords sounds mapped from its own context to the song's; its notes stay as
written. The roll shows both, from `model::soundingNotes` (what the engine
compiles) and, for a place no note has yet, `model::placeAt` and
`soundsAt`:
- **The sounding view** is the default: each note drawn where it sounds,
  its name spelled by the song's key and chord there; its written pitch a 1-unit outline in
  the notes' colour at 60%, under the notes, with no name, only where the
  two differ. A note not heard (outside the loop window, past the end), and
  channel 10, have no outline. A note outside the item is drawn dim, as in
  any roll, at the pitch it would sound as by the same place rule past the
  item's edges (`model::notePlace` at its unwrapped source beat, then
  `model::soundingKey`; before the song's start, where nothing sounds, the
  song's context at beat 0), so trimming the edge out over it shows it heard
  where it was drawn. Clicks and the marquee hit a note where it is
  drawn, never its outline.
- **Written** (`midi.written`), a cell in the header shown only while the
  take follows, turns the **written view** on: the written pitches drawn,
  the sounding ones outlined. It is a view setting saved with the editor's
  layout (`"written"`).
- **The strip's rows.** A take with a context adds a second chord row,
  dim and read-only, and the keyboard column names both: in the sounding
  view **song** (the project's chords, as on any item) then **take** (the
  take's own: each point at every repeat of its context beat on the roll's
  axis, the chord holding at the left carried in, the last ending with the
  item; each change of the take's key after the one holding at the left
  named where it starts: on the chord's cell at the same beat, "A minor:
  Am", else on a cell of its own over the chord holding there, which takes
  no gestures); in the written view **take** first and **song** second. The
  song's row is edited as on the ruler (a double-click). The take's row is
  edited with the clip strip's gestures, each edit one `take.set {context}`
  with the lead sheet in bars of the meter at the item (`gui::takeLeadSheet`)
  and each point at the context beat of its place (`model::placeAt`, so a
  repeating context's repeats edit its one period): a drag moves a chord
  (Alt copies it), its label the chord alone ("Am", not "A minor: Am": a key
  named on its cell stays); a double-click opens the chord field on the take's chord
  there; a right-click opens its menu (`midi.take.context.menu`): Key… or
  Key at bar N…, Chord…, Remove key, Remove chord, From the song's key and
  chords (`gui::songContextUnder`: the song's under the item, replacing the
  take's), Clear the take's context. A take with no context has no row; a
  right-click anywhere on the strip opens the same menu, to give it one.
- **Key, shading, spelling, title.** The sounding view reads the song's
  key, and its chords for the names; the written view the take's own at each
  note's context beat (key and chord for the names), and
  its key button names the take's key where the content starts. The title
  says "follows D major → E minor" (the take's key at its start, the
  song's at the item's start) or "written in D major", and its "outside
  the key" count counts the notes as drawn.
- **Notation and List** always show and edit written notes, the take's
  text: the notation pane's title reads "Notation · written" and the list's
  header says "written" while the take follows.
- **Edits act on written notes**, through `midi.edit`, which on a following
  take reads the take's own context. In the sounding view a pitch drag
  previews where the note will sound (the place it lands, the start rule);
  a move in time keeps the written pitch and follows the new place.
  - **With the key button lit** (degree mode) the written pitch steps by
    degrees of the take's own key at the note's place, and the note in hand
    takes the step whose result sounds nearest the row under the pointer;
    the commit is `transpose_degrees` by that count, so for in-scale notes
    in key mode one step up sounds one step up. In the written view the
    steps are counted from the row as on any item, in the take's key.
  - **By semitones** it steps the written pitch. Where the note lands on a
    pitch that a neighbouring written pitch also sounds as there (the
    mapping merges an alteration into the next degree), the status line
    says "Eb4 and E4 both sound as G4 here" (the written pitches named by
    the take's key and chord at the note's place, the sounding one by the
    song's where it sounds, as the labels).
  - A double-click writes the written pitch nearest the row that sounds as
    it there (within an octave); where none does, it writes nothing and the
    status line says "MIDI: nothing written sounds as G#4 here: draw it in
    Written" (the row named by the song's key and chord there, in the pass
    shown).
- **Passes.** A looped item whose passes sound differently shows the pass
  chosen in **Pass 1 of 4** (`midi.pass`, shown only then; its menu lists
  "Pass 2 · bar 3"...), the first by default; edits change every pass.
- A clip has no place: its roll stays as written (`midi.sounding_clip`).

Tests: test_midi_editor "a following take's roll: where its notes sound,
the written outlined, Written, two rows", "…: the pencil writes what
sounds as the row, or says it cannot" and "a take that does not follow
opens its roll as written, with no Written cell".

**Lanes.** One menu owns every lane under the roll: **Lanes** in the header
(it replaced the CC button). It shows Velocity and five controllers (CC 1
mod, 7 volume, 10 pan, 11 expression, 64 sustain), checked when shown;
picking another controller switches the CC lane, and picking the shown one,
or Velocity, hides it, and the roll takes the room.

**Finger pressure.** **Lanes → Finger pressure** or
`ui.midi.pressure` temporarily replaces the CC lane with `midi.pressure`.
Hide it to return to the previous controller, or pick a CC. The note
menu also offers **Draw finger pressure** for one selected note. Name
the lane in the roll title when the sequence contains polyphonic key
pressure. Show the selected key, channel and held span. Ask for a
single note on an empty or multiple selection. State that sounding
unisons on that key and channel receive the same pressure. Mark a
pooled source as shared. The address is fixed in the MIDI sequence
even if the note moves or changes pitch (ADR-0148). Use an item's
sounding pitch in the displayed pass even in Written view. A following
launcher clip has no fixed place, so show and address the written key
and say so.

A left drag starting under the note draws a stepped curve (0–127,
independent of Snap). Interpolate between pointer events, with later
movements replacing what they retrace. Right or Alt drag erases points
in the swept range. Clamp strokes to source ticks strictly inside the
note. A message on the attack tick goes to earlier voices. Compare
the candidate with the old points and commit a changed stroke in
one `midi.edit` on release (`poly_pressure.clear`, and for a drawing,
`poly_pressure.set`). Escape, losing capture, changing the selected
note or replacing the sequence discards a draft. Keep the note
selected through the stroke and its undo/redo when the same take
still has the same notes. Tests in `test_midi_editor` under "finger
pressure".

**Clip-time lanes** (the clip-lane proposal, mock 92). A launcher clip's take
envelopes and the envelopes on its take FX are in clip time, so they are
edited in its roll, not on the timeline. For a MIDI clip:
- a visible envelope on its active take (volume, pan, mute) or on one of
  its take FX has a lane under the CC lane, on the roll's axis in clip beats,
  in that order (volume, pan, mute, then the take FX in chain order). It is
  titled "Volume (take)" or "Teasel · Drive (take)" in its title row, its
  one name (the keyboard-wide column at the left, too narrow for the names,
  holds only **hide**: `env.set {visible: false}`; the envelope still
  plays). An item's roll shows none: its take lanes are on the timeline
  (§4.3);
- points are taken as on the timeline's lanes (§4.3): a click on a point
  selects it, Ctrl+click adds or takes one out, a click on empty space adds
  a point there, selected; dragging a selected point moves every selected
  point in its lane by the same time (on the grid, inside the clip; Shift
  frees it) and the same share of the lane's height; Alt+click deletes a
  point; Delete removes the selection. A right-drag draws a marquee in the
  lane that selects the points inside it (with Shift or Ctrl it adds to
  them), as does a Ctrl-drag from empty space (adding). A right-click
  without a drag opens the lane's menu: **Insert point**, **Select all
  points**, **Copy**/**Cut**/**Paste points** (paste at the pointer,
  replacing the points over the pasted span, `views::pastePoints`; points
  of another kind keep their height on the lane), **Delete points**,
  **Point shape…** (linear, square, slow start/end, fast start, fast end,
  bezier) and **Hide**. After a press on a lane the editor's Ctrl+C,
  Ctrl+X and Ctrl+V take its points instead of notes; Ctrl+V pastes into
  the lane pressed last at the clip time the points were copied from. The
  lanes' clipboard is the editor's own, not the timeline's. One lane's
  points are selected at a time, named by position and value, so a marquee
  stays in its lane and a drag moves one lane's points; a press on the
  roll takes the selection away and gives the keys back to the notes, a
  lane's press clears the note selection. Selected points draw as the timeline's,
  filled in the focus colour. Each edit is one `env.points.set`. Before the clip's
  start and past its end the lane is dimmed as the roll is, and the curve
  holds its end value there, dashed. Clip time takes no writing mode and no
  automation items, so a lane has no read/write cell;
- a take FX parameter a modulation route shows (`lane`, ADR-0096 M5) has
  its lane there too, after its effect's envelopes. Without an envelope on
  it the lane draws the parameter's value as a line in the curve's colour
  (`views::targetValue`) and takes no press but **hide**; a hidden envelope
  on it gives the lane its curve, as on the timeline. On every lane whose
  parameter is modulated, the band and the live value are drawn as on the
  timeline's lanes (§4.3: `views::modulationBand` around the base in faint
  `signal-cv`, the bright stroke and dot at the playhead from the engine's
  offsets), from the arrange's feed (`MidiEditor::setModulation`: its
  unipolar test and live offsets); the lanes redraw when the offsets or the
  playhead move. Hiding a modulated parameter's lane, by **hide** or the
  menus, turns its envelope's `visible` and every route's `lane` off in one
  undo step (`gui::setLaneShown`, as the parameter menus do, §2);
- the Lanes menu adds Take volume, Take pan and Take mute (disabled, with a
  row saying why, while the take FX hold no instrument: `env.take_midi`),
  then for each take effect its envelopes, its modulation-only lanes (ticked;
  unticking hides them), and **parameters…**, the list of
  the parameters it describes (`fx.describe`; a plain plug-in describes
  none, as on the timeline), ticked while an envelope or a route shows its
  lane. Ticking one without an envelope or a route makes an envelope with
  a point at the clip's start at the parameter's value now (a take
  envelope's: 0 dB, centre, unmuted); a modulated one shows its route's
  lane instead; unticking hides it. Refusals go to the
  status line.

**An audio clip's pane** (mock 93). An audio clip opens in the same panel
(a double-click on it in the launcher, or Alt+E with it picked there or
open last) in an audio form; an audio item does not, its take being on the
timeline:
- its active take's waveform (`views::drawAudioBody`, as the launcher
  cell's, from the app's peak service) where the roll's notes are, on an
  axis in seconds of played time from the clip's start (the clip's own
  unit, as its length): the time ruler above it (m:ss.d at a step that
  fits), the clip shaded outside its span and its end marked "end", the
  take's name in the keyboard's column, and the playhead where the launcher
  plays it. The wheel zooms and scrolls it as the roll; nothing on it edits
  the audio;
- the header has the title ("Audio · Keys — Break · clip · 2.00 s"), the
  key button, Lanes and Close; grid, Snap, Quantize, Notation, List, and the
  velocity and CC lanes are hidden, and come back for a MIDI take (the
  notation pane as it was);
- the key button names the clip's one key point (ADR-0098: an audio clip
  has at most a key at 0, and no chords or degrees) and opens its menu:
  **Key…** (the key field, from the clip's key, else the project's),
  **Remove key**, and **Take from the project at bar N** (`clip.set
  {context_at}` at the playhead). An audio clip's text is bar 1 only, a key
  and holds;
- the Lanes menu and clip-time lanes are a MIDI clip's, in seconds: no
  Velocity or CC rows, Take volume, pan and mute without the instrument
  rule, the take FX and their parameters; the points go to `env.add` and
  `env.points.set` as `seconds`. They snap to a seconds grid set by the zoom
  (`RollState::audioGrid`: the finest of 0.01, 0.02, 0.05, 0.1, 0.2, 0.5,
  1 s and up at least 20 px wide), drawn faint over the waveform under the
  ruler's labelled lines; **Snap** stays in the header and turns it off
  ("· snap off" in the title).

Tests: test_midi_editor "an audio clip opens as its take's waveform in
seconds, its end marked" (golden `audio-clip-pane-dark.png`), "an audio
clip's Lanes menu and clip-time lanes are in seconds" (golden
`audio-clip-lanes-dark.png`) and "an audio clip's key button sets its one
key point".

Tests: test_midi_editor "the Lanes menu shows and hides the velocity and CC
lanes", "a clip's take envelopes and take FX parameters get lanes in clip
beats", "a clip-time lane selects points, moves them together, shapes
them", "a clip-time lane takes a marquee, and copies, cuts and pastes
points", "a modulated clip take FX parameter gets its lane, band and live
value", and the CC lane case.

**Roll appearance.** The notes are drawn in the colour their item has in
the arrangement (`views::Lanes::itemColor`: the item's own, else its
track's, else its strip type's), so the roll and the item it edits look
alike; the velocity lane's stems take the same colour. A selected note is
in the focus colour with an ink outline. Velocity shows as fullness: a
note keeps 45% of its colour at velocity 0 and all of it at 127, the rest
drawn towards the ground. The rows of the pitches in the key's scale are on
the panel colour and the others on the darker ground, per span of constant
key (ADR-0095: the key points 64 beats either side of the item and the one
holding before them); where no key holds, or the point's scale is one this
build cannot read, the black keys' rows are the dark ones, as on the keyboard
at the left, so C major looks as the roll always has. The line under each C is
stronger. A note's name is spelled by the key and chord holding where it
starts (`harmony::spell`, ADR-0100: a chord tone by its degree, so G# under E
and Ab under Ab in C major), at the place `midi.get` names it by, so the two
always agree (`model::writtenNamePlace`, `clipNamePlace`, `songNamePlace`):
- an item's written note at its source beat through the take's offset and
  playrate (`model::notePlace`): a following take's own context at the note's
  context beat (phase and period), else the song's at its song beat;
- a clip's note at the clip beat it first sounds at, through the loop window,
  else its content beat kept inside the clip (as `midi.edit`);
- in a following take's sounding view, the song's where the note sounds in
  the pass shown.
A place before beat 0 (a trimmed item's notes before the song's start, a
clip take's before the clip's) reads beat 0's context. The notation panel and
the event list, which show written notes, name them by the written place; the
keyboard's C labels keep the default table. A strip 16 units
high above the roll numbers the project's bars (not the item's) at the roll's
bar lines, in the ruler's mono caption: every bar, or every 2nd, 4th, 8th…
counted from bar 1, the first stride whose spacing fits the widest number
(three digits at least), the stride set by the zoom and the narrowest bar
around the item (the bars 64 beats either side of it), never by where the
roll is scrolled; no two numbers touch. While chord points hold over that
window the strip grows by an 18-unit chord row under the numbers: each chord
a cell to the next chord point, in the ruler's cell and letters ("?" after a
symbol this build cannot read), a "no chord" point a short faint tick, and a
cell that starts left of the roll keeps its name at the roll's edge; names
that do not fit end in an ellipsis, or go, as in the ruler. A double-click
on a chord's start or name opens the ruler's chord field
(`views::openChordField`) with its symbol, and elsewhere in the row an empty
one at the grid beat under the pointer; Enter and Tab work as in the ruler.
Chords are moved and deleted in the ruler.

**Per-note knob turns** (ADR-0133). The piano roll and launcher use
`midi.notes` with `knobs:true`. A dot near a note's end marks any turn.
When there are available knobs or stored turns, the **Vel** or **Turn**
button and **Lanes → Turn a knob…** open `midi.turn.menu`. It lists
velocity and the union of playing and stored knobs by identity, with
ranges and an **Inactive** label for a stored knob with no match.
The first stored turn takes the velocity slot on a newly opened item
if the lane is shown. An explicit velocity choice survives refreshes.
The selection of a knob is local to the editor.

**Try a word…** (ADR-0141, ADR-0142). With a music instrument on
the note path, the note menu, **Lanes** and the turn menu offer
`ui.midi.words` on the selection. The editor reads `turn_players`
on reload and requests `midi.words` only when opening the popup
(`midi.words`) or switching layers. A missing first layer shows an
error. The user can select another explicitly. The title marks a
shared pool and distinguishes the notes in a chord or unison.

The popup starts with no word selected and **Keep other turns** off.
The left list has the instrument's words in name order. The right
list compares signed offsets, with **Base** for zero, **Mixed** for
a selection with different settings and changed amounts highlighted.
Keep preserves a vocabulary knob omitted by the word. Knobs outside
that vocabulary always stay. Matching layers share those turns.
The comparison flags a stored turn whose knob key now means a different
name or range, even with audio off. Keep can spare the old turn if the
word omits that knob.

Click a word or use Up and Down to hear the proposal. **Hear current**
(`A`) and **Hear word** (`B`) call `midi.preview` as cancellable jobs,
on the displayed pass when the roll has a pass selector. Changing Keep
replays a selected word. Space stops, Tab moves between controls and
Escape closes. A click on a heading or amount keeps those keys in the
popup. Tab into the comparison to scroll it with the arrow keys.
The lists shrink in small windows so the action buttons stay in reach.
Close, a new choice or a stale selection cancels the
pending job and stops only this popup's audition. With audio off, the
comparison and editing still work.

**Apply** submits a single `midi.edit` word operation. There is no
project edit before Apply. A word that would combine two strikes
is refused even if the preview hasn't finished. An unchanged proposal
needs no edit. A change of project, branch, version, item, displayed
pass, plug-in load override or selection invalidates the proposal.
A plug-in load change refreshes the available voices and knobs while
preserving the selected notes and the notation draft.

The turn lane (`midi.turn`, height 76) draws a point at each note's
onset. Notes at one tick step up to eight units to the right per
additional note, sharing the gap before the next onset. In a unison,
changing a turn leaves unchanged neighbours in their slots, even if
the notes change order in the file. Where points coincide, select
one in the roll or zoom in. The centre line means zero. Each end lies a
full knob range from zero. The caption shows the written offset added
to the first matching player's saved setting, with **At limit** when
clipped. Automation and modulation can change what is heard. An
inactive turn remains visible and editable.

A primary drag moves the selected points by the same amount up to the
limits. Shift divides subsequent motion by ten. A right-click opens
`midi.turn.value` for a common offset in knob units. A double-click
clears this knob on release, after two clicks on the same point without
a drag. Starting on an unselected point
selects only its note. The menu also clears one knob or every turn on
the selection. Each gesture commits one `midi.edit` on release or
confirmation, against the original selection. A different project or
version cancels it. The editor skips and counts turns with the same
key but a different knob name or range. A drag that turns the pointed
note into an exact duplicate warns **Combines notes**. A pooled source
says **Shared** in the title. Paste and duplicate keep the knob
descriptions and amounts. While the sequence has turns, plain notation
is read-only and says why. A draft in progress when turns arrive stays
available to copy. Escape returns to the current notation.

**The key button** (`midi.key`, in the header after Quantize, with the
header buttons' size and ink) names the key at the item's start ("C minor";
"No key", disabled, where none holds or its scale is one this build cannot
read). Lit (accent), a vertical drag and the arrow keys move the selected
notes by scale degrees: the note in hand goes to the scale pitch nearest the
pointer's row in the key where it lands (halfway between two, it stays), the
others as many degrees, each in the key at its own start, previewed with
`harmony::transposeDegrees` and committed as one `midi.edit`: a `move` in time
first, then `transpose_degrees`, so preview and result agree. `ui.midi.notes.up`
and `.down` (Up, Down) go a degree while it is lit and a semitone otherwise;
`ui.midi.notes.degree_up` and `.degree_down` always go a degree (unbound);
Shift+Up and Shift+Down stay octaves. The button turns off when the key at the
item goes. The title names
the track and the item as the arrangement labels it ("MIDI · Rhodes —
Chords · 4 notes · grid 1/16"), with the item's id only while it has no
name.
A right-click on the grid (on a note: that note joins or is the selection)
opens **Delete**, **Copy**, **Cut**, **Paste** (at the pointer's beat on the
grid, pitches as copied) and **Duplicate** for the selected notes; the same
actions (`ui.midi.notes.*`) have the arrange view's keys in the `midi`
section: Delete, Backspace and Alt+C, Ctrl+C, Ctrl+X, Ctrl+V (at the
playhead), Ctrl+D and Ctrl+A. The rest of the editor's keys are actions in
that section too: Up/Down transpose the selection a semitone (Shift: an
octave), Left/Right move it a grid step, Q quantizes it (every note when
none is selected), Escape clears it. With the event list shown, the delete
action removes its selected rows, notes and CC events alike.

**Hear selection** on the note menu, A in the roll
(`ui.midi.hear`) and **Hear** beside the bar numbers or on
the finger pressure lane play the
selected notes through their track using `midi.preview`. The same
action stops the audition. It works without a named word or a
generated instrument. It takes the selected pass for items whose
pitches vary by pass. As for **Try a word…**, a new selection,
a session or loading change, or closing the editor ends the
trial and releases the job. A later audition from another window
keeps playing.

**Hearing a passage.** Drag across the bar numbers on `midi.bars`
above selected notes in either direction. Use Snap unless Alt is
down. Shade the span in the ruler, roll and note lanes. On release,
hear only that range. Send `from` and `to` in `midi.notes` beats,
subtracting the roll's whole-cycle shift. Play the lead-in privately
even for notes struck long before the start. This changes neither
the time selection nor the song. The mark belongs to the selected
notes and persists through pressure edits and their undo. A and
**Hear** replay the passage. The word popup still tries whole notes.
Clear the mark with a click on the bar numbers or **Clear** at their
left (`midi.bars.hear`, normally **Hear** or **Stop**). Changing the
selection or reopening the roll also clears it. Escape or capture loss
cancels a drag, keeping a previous mark. A stale gesture starts no
audition. Tests in `test_midi_editor` under "hear selection".

**Edge scroll**, as in the arrange view (§4.3, the same zone and speeds): a
note move, a change of a note's start or end, or a marquee held within 24
units of the roll's left or right edge, or past it, scrolls the roll in
time, and the notes in hand stay under the pointer. A move and a marquee
also scroll the pitches at the roll's top and bottom, within the range the
wheel has. Leftwards it stops half a beat before the item's start.
`MidiEditor::sync` advances it by the shared clock (§4.3);
`MidiEditor::autoScroll(seconds)` is the step. Velocity and controller
drags do not scroll.

The top grip resizes the dock up to the space the workspace allows (§4.1).
A double-click restores the default 476 units. The normal minimum is 216.
The lane stack scrolls independently so opening more lanes preserves
space for the roll. The preferred height and the lanes
shown (`velocity`, `cc` for the controller or 0 for none, and `pressure`
for the finger pressure lane) are UI state (the
`midi` section of the sidecar, §1.2). Wheel in the roll, as over
the arrangement: zooms time around the pointer (a sideways wheel scrolls time);
Shift scrolls time; Ctrl scrolls pitch (three keys a notch, up for higher
notes, fractional trackpad deltas in proportion; the top row stays within
12–127; on an audio clip's waveform, which has no pitch axis, it scrolls time);
**Alt zooms the key/row height** around the pointer's pitch (4–48 px per key),
and also works over the keys, lanes and header. Over the keyboard strip on the
left (`midi.keys`), the plain wheel (and Ctrl+wheel) scrolls pitch directly
(as plain wheel over the TCP scrolls tracks), while Alt zooms the key/row
height; lanes and the header ignore pitch scroll. Row height is not persisted.
These are the defaults of the `midi.wheel` mouse context (§6), which can bind
any combination to scroll the pitches, scroll in time, zoom in time or zoom the
rows.

Native file-dialog completions check owner lifetime before posting and again
on the UI thread; outstanding dialogs may safely outlive shutdown.

### 4.7a Music code editor

`ui.music.new` opens a floating utility window on the loop or a bar at the
playhead. The empty-lane command uses the clicked channel and beat.
`ui.music.edit` binds to the item's active generated take, and
`ui.music.resume` reopens the draft. Mark generated items with `</>`.
Double-click opens code on generated audio and still opens the roll on MIDI.
The panel persists its layout and participates in snapshots as `music`.

**Limits.** A take keeps the execution profile it was written under, and
**Draft…** chooses Interactive, Background or Extended limits for a score.
See [music-profile-editor](music-profile-editor.md).

**Project instruments.** **File → Project instruments…**
(`ui.music.instruments`) uses a separate page in the Music window.
Check `music.bring` first. Show **Bring into this studio** for blocked
instruments, files to install or players that need reloading. Show
**Collect for sharing** when the studio is ready. The two
actions `ui.music.bring` and `ui.music.collect` open those pages directly.
Require a saved project. Keep the open score, draft history and selections
when leaving and returning to the editor.

Use the [instrument transfer](music-code.md#taking-a-project-to-another-studio)
jobs for checks and writes. Show one row per instrument and recording,
with the tracks, branches and status. The selected row explains a failure.
List dependencies outside this operation separately. Report unsaved changes,
other files in the media folder and the duration of whole recordings already
collected as well as those to be added. Warn when the counts are incomplete.
**Bring into this studio** can also reload installed players whose files
were restored while the engine was running. A save to the same file
clears the save reminder without resetting the checked selection.

Initially tick the available new files. Click a box or press Space or
Return on a focused row to toggle it. Ctrl+A selects available rows.
Check the exact selection again before enabling the write. Require
**Include whole recordings** before adding recordings to the project.
Reset that permission on selection, mode, refresh or project changes.
Keep blocked rows visible while allowing an independent subset.
A project, branch, version or project file change invalidates the check.
Publication also checks the engine's plan hash. Closing stops a check.
A write stays in progress even when hidden and counts as pending work
on quit. Offer **Cancel** until publication and report the outcome.
Neither operation adds a project undo step. Escape returns to the draft
or closes the panel if there is none.

**Scores.** **View → Music scores…** (`ui.music.scores`) and **Scores…**
beside the draft's controls open a second page in this panel.
Read all pages of `music.list` without running the scores. The list
shows start bar, section, channel or lane, kind, name and the status of
both the recorded material and the MIDI part. A name identical to its
channel shows the length in beats in place of the repeated name.
Filter by typing. **At playhead** (`ui.music.at_playhead`) takes a
snapshot of the arrange playhead, independent of the loop selection,
and restricts the list to overlapping scores on the selected channel,
or all channels without a selection. Include tails and show the most
recent start first. Open the chosen score with the usual draft guard.
For a clean score, check at the item-relative beat and show the mapped
source beat. For a recording use the tempo at the time of writing. Jump to a sounding
strike or the nearest attack in a rest, or to the line that sets the
curve. Do not audition until asked. If a strike lies beyond the first
1,024 in the strip, say so.

The piano roll counts active takes and drawings that read the open
MIDI item. `engine::music_code::readers` captures the sounding sequence
at most once, comparing the same content as `music.list`. Show the count
only when positive, highlighted if any reading differs or is unavailable.
Clicking it opens **Update from part…** (`ui.music.update`) on that item,
even if the arrangement selection has moved. Preselect changed readings.
**Update from part…** is also available on a score that reads a part.

On an audio item the same action offers to update scores from the
recording. Count its readers when building the pointer and Item menus
and show **Scores using this recording (N)…** only if there are any.
Exclude the source's own score from both reader counts and hide its
self-update action. Keep the explanatory row when there are other readers.
**Update answers…** opens the same list from a written lead in Scores.
Include the lead track in the search and show both issues when two
different inputs have changed or gone missing.
**Update from recording…** opens it from an answer. If a score reads
both a recording and MIDI, offer each update separately. Check only
the selected kind of input and keep the other reading. For recordings
use `refresh_input` and guard each row with `input.current_hash`.

Start with changed rows selected. Leave an open dirty draft and a score
that samples its own item unavailable for a group refresh. If the source
is missing, explain how to choose a new one. Warn when playback speed
or timing edits leave the recording's original timing in use. Undoing
a refresh puts the previous readings back and leaves the lead alone.
Show a nonzero `pending_answers` after a write. Leave the choice to
refresh those further answers to the musician.

Right-click or Shift+F10 on a written score's slider offers **Set in
other scores…** on the same track or automation target. Preselect the
unadjusted rows with the same source or the same functions before
`-- @example`. On a repeat from the same score or a member of the last
group in this window, start with that group's unchanged takes and
drawings instead. Scope that memory to the project, branch and control.
An equally valued exception earns no tick by coincidence. Keep focus in
the number field on Enter. Show the current and proposed values. Allow explicit
selection of any other row with that control. In either update, keep
a dirty draft and exclude its destination. Enter toggles a row. Leave
Space to transport.

Use a transient `music.revise` job to check the whole selection after
each change. Never split a selection over 32. Show row errors. Submit
only a ready selection with the same guards, in a cancellable write
job. Changing the project, branch or head invalidates a check. Require
a refresh before another write. Preserve ticks on unchanged takes and
drawings when refreshing. Once submitted, the engine's own stale checks apply to
the write. Closing the window drops the check and lets a write finish.
Count the write as pending work on quit. A clean open score follows a
successful update, undo and redo while the sheet is open, even if a
later mixer edit arrived before the job result. Redo restores the
selection and amount of the update. **Undo update** must still be on the
same project and branch at the exact version returned by the write,
including when a newer edit arrived before the result was polled.

For edited generated MIDI, **Keep piano-roll edits** starts on when
`music.get` can verify the original notes. Show the number removed and
added, and any controller count. Mark the player's notes in orange.
Clicking one plays it without jumping to a line of code. The toggle
applies to the check, the reference sound, the in-mix preview and
the next take. A comparison conflict points to the revised program.
Turning Keep off leaves the changes on the earlier take. Always use
the current MIDI hash when submitting a revision. Undo in the code
field must never reinstate an earlier piano-roll snapshot.

A thin tail shows a note held by the damper after key release. A MIDI
score with controller changes offers a lane selector in the instrument
area. Draw the chosen lane under the notes, orange for the player's
version and teal for the score. A raw pitch bend has a centre line.
Show its value and time on hover. Use the check's first 1024 controls
and stop at the last known point of a truncated lane. Keep a count
for grouped lanes with different message types or numbers and omit
the curve rather than joining unrelated values.

**Use code for this lane** applies to a changed or cleared lane
when Keep is on. Apply each choice to checks, audition and the next
take. The choices survive comparing with Keep off and on. Reset
them on a new take, a different target or a fresh piano-roll edit.
Like Keep they are performance choices outside the source undo stack.

`ui.music.sample` starts the Turning tape program at the clicked audio
item's start and targets a new channel. The Material menu puts selected
audio items first. A write captures the original interval. The saved
recording, a fresh source item and no recording are distinct choices in
the draft history. Moving a draft across projects or branches clears an
input reference that could otherwise point to unrelated media.

`ui.music.part` opens **After the pedal** on a MIDI item's played span,
rounded to ticks, with a new track as destination. The Item menu and
context menu use the active take. The **MIDI part** menu is independent
of **Material**. A fresh selection reads the current performance. After
publication the editor uses the saved copy. A changed or missing original
is indicated on the button. **Update from …** reads that item again.
Watch the binding, item, take and MIDI source revisions to schedule
checks, including edits through another pool member. Guard writes and
previews against changes since a displayed check.

Pin both selectors in draft history on publication. Typing during the
write keeps that new source text on the saved take. Undoing a text edit
cannot silently reconnect the draft to the live item. Changing a selector
is its own undo step. Moving a draft to a different project or branch
clears project references. A recording from an instrument file remains
available by filename and hash. Library Open copy keeps both selectors. Save offers separate
Recording and MIDI part flags and saves no binding.

`ui.music.automate` opens a mixer lane or an existing drawing. On a
volume, pan or width lane with underlying points, **Draw with music code…**
starts one bar at the snapped pointer. With no explicit destination prefer
a lane on the selected channel. An item carrying a recipe has a `</>` mark
and actions to edit the code or detach it while keeping the points.

Show the lane and its owner, the underlying curve as dots and the proposed
points in their scaled units. Click a point to go to the line that made
it. **Preview mix** hears the item in the arrangement. A varying span
needs **Cover original curve** before a new write. Clear permission on a
change of lane, length or underlying curve. **Draw item** creates one
automation item, **Update points** changes one, and **Copy to free span**
moves the draft to the next gap with room. Hand edits and pooled points
block regeneration. Check the recipe hash returned by `music.automate`
before adopting its revision, including a first write. If another client
replaced it before the window polled, keep the draft in conflict.

The source uses `TextArea::lua` for optional syntax colours. It shares the
Lua scanner with the music library and phrase diagnostics. The default
path is unchanged. The highlighter falls back to plain text past 256 KiB.
`TextArea::onUndoPoint` lets the panel group typing with the other draft
edits. `Root::onShortcut` gives the panel first refusal for Ctrl+Enter and
local undo and redo, including when focus is on a slider. Group a drag as
one change. Double-clicking a music slider clears its override, including
when its value already matches a newly changed default. In that case the
hover hint explains how to return the setting to the code.
Use platform shortcut labels. Keep errors visible over hover
hints. A blank program gets a starting hint.

An opt-in `TextArea::onAdjust` accepts a Ctrl+drag on a glyph and returns
a token range and an absolute displacement-to-text function. Selection
and text are provisional until release. Escape, a cancelled pointer,
focus change or replacement text restores the original. Release records
one undo point, calls `onChange`, then `onAdjusted` only for a real change.
While `adjusting()`, keyboard input stays local and the draft remains
unchanged. A read-only field never offers the gesture.

The music editor uses `lua::source::decimalAt` on the original UTF-8
bytes. A step of six design pixels adjusts the chosen digit by one,
or a tenth of that with Shift. A change of scale applies to further
movement only. The decimal point picks tenths. Accept
plain decimals up to 15 digits, preserving the written precision.
Treat the sign as an operator and stop at magnitude zero. Skip
hexadecimal numbers, exponents, malformed tokens, comments and strings.
After release, check the new code. With a device, audition the chosen
strike when the event still points to the same line or the key is
still mapped. Otherwise audition the score. Undo and redo of a tuned
strike replay it too. Loop and In mix ask
for the full preview. Reports update in place. The gesture never writes
a take.

The Library popup lists local programs, searches by name and shows the
selected revision as read-only Lua. Positioning a `TextArea` caret before
layout defers scrolling to the first paint with a usable viewport. Reading
the list and saving even an unfinished draft run no program. Opening a
copy keeps the current destination and material. Keep the item period for
a new take, or let the user keep the draft length for a new item. Confirm
replacement of a dirty draft. Inserting functions prepends their text in
one local undo step. Remember the file revision across edits, undo and redo.
Keep this association on a move. Only the remembered revision can be
replaced. Let the author edit the stored example length and material flag
separately from the destination. A library save is independent of a take
write and does not dismiss the warning about an unwritten project draft.

**Code…** on a track's main FX chain opens the generated instrument on
that row. `ui.music.instrument` accepts its effect ID, or uses the only
generated instrument on the selected channel. Read the independent voice
on a worker. Ask before discarding a changed draft. Recheck the draft,
project, branch and effect when the answer arrives and after confirmation.
A missing source leaves the previous draft intact.

An FX draft targets that instance until the user chooses another destination
in **Draft…**. Show the current controls and **Track sample** for a
sampler. **Try key**, **Inside key** and the short phrase preview use the
draft alone. **Add phrase** writes five strikes as a single local edit.
**Make a copy…** can put the voice on a separate channel or save it.
**Update voice** submits the selected instrument with `target:"fx"` and
the guarded instance hash. A write uses the checked voice and current
field values. Follow a rename when only one voice remains. If there are
several and the selected name disappears, require an explicit choice
before updating. Retain the returned hash across local undo and redo.
Treat a change to the sound, including project undo, as a conflict.
An unrelated wet mix or label change is safe, as is making an implicit
default explicit. Returning to the same sound clears a conflict, even
after a refused job.

A running update can finish after another edit. Keep the later text.
Each local undo entry keeps its own recording. Selecting a voice that
uses no sample leaves the other voices' material in the draft. A phrase
or other text outside the extracted voice stays in the unsaved draft.
**Reload track instrument** reads the stored voice. **Keep code on a new
track** releases the target. The installed recording can follow the draft
to a new branch or project, even after the original effect changes or
is removed. A take gets a project copy when written. See
[Revise the instrument on its track](music-code.md#revise-the-instrument-on-its-track).

**File → Open instrument…** (`ui.music.open_instrument`) and dropping
a single `.instrument` file on the main window open the voice in its
own clean draft. Use the usual range and a new track as the destination,
regardless of the selected item or drop position. Refuse a mixed drop
or several instruments together without importing any media. Leave a
cancelled file dialog closed and check a choice on a worker before
asking to discard a dirty draft. Recheck the project, branch and draft
when accepting a result or a replacement. The file is ready to play on
the test keys. Installing it or writing to a track is a separate action.

**Library… → Open instrument…** is available on a valid score draft.
`FileActions::chooseInstrument` guards the native dialog like other file
operations. Check the chosen file on a worker before asking to replace a
dirty draft. A failed open leaves the draft intact. A later edit, closing
the panel or opening a new chooser invalidates the old request. Install
the independent voice and its seed in the draft as one local undo step.
Keep the destination, period and MIDI part for a score. When opening a
file from an FX draft, start an independent score in a new destination.
A synth clears Material.
A sampler offers **Instrument file** as Material and guards further
reads with `voice_hash`. **Locate instrument file…** in Material accepts
the same bytes at a different location without losing the draft or its
undo history. **Add phrase** on an imported voice appends five strikes
using the current key and playable neighbours, scaled to the first four
beats or the available length. It is one local edit. Writing pins the
recording in project media,
including in matching undo entries.

**Make playable… → Save instrument file…** offers the selected voice's
name and the `.instrument` suffix. If it reads samples, show the duration
of the entire recording interval and ask before sharing. A change of
draft, source interval or score context while choosing the filename
invalidates the save. Unrelated edits, such as renaming a track, are
safe.
Once submitted, an export finishes even if the panel closes and leaves
the existing draft and project history intact. See
[Portable instrument files](music-code.md#portable-instrument-files).

After a typing pause, a transient `music.check` supplies the control ranges,
event strip, work estimate, named voices and error locations. Clicking an
event takes the caret to the start of its written note or chord when
the position is known, otherwise to its scheduling line. It auditions
the isolated strike. Tab to the strip and use Left and Right to hear
each visible strike in time order, low pitch first at a shared onset,
then by event number. This reaches unisons even when one completely
covers the other. Space or Enter plays the selected strike as written. The main Preview button uses `music.preview` with `play:true` and
the requested loop state. **In mix** hears a proposed take in the actual
arrangement. The playhead follows `audition.get`'s `score_beat` through
trims, loops and changes of playrate. The event strip always represents
one source period. Stop, replacement and panel close respect
audition ownership. A new edit can leave the previous audio playing.
Changing the draft cancels obsolete checks. A stopped or unavailable
preview gives an unfinished check another chance. Changing the control list
waits for a drag or an edit in a value field to finish. Temporary jobs are released on
pickup or abandonment. See [music code](music-code.md) for the command
contract and its preview and track boundaries.

When the selected instrument defines words, show **Word** with its
keyboard. Offer the plain key and each word with its knob changes. The
two arrow buttons step through the same list and wrap. Choosing one
auditions it on the selected key, reusing the last touch for that key.
Keep that choice on subsequent test keys and their signal paths. Hearing
a score event or previewing the phrase does not change the keyboard's
touch. Space repeats the selected key at that touch. Left and Right on
the keyboard carry that touch to the neighbouring keys. Reset
it when switching instruments or when the definition disappears. The
choice is local to the editor. It leaves the written notes, draft and
project history alone. **Add phrase** includes the chosen word in each
new strike. Show the word on the strike in the strip and signal path.

Selecting a written note on an instrument with words opens a second
picker above the strip. Its arrows or Up and Down on the strip try
another word on that strike. Keep its pitch, gate, touch and independent
turns. **Inside note** follows the trial through the signal path and
**Back to code** retains the comparison. The test keyboard keeps its
own instrument, word and touch throughout.

Use the `word_edit` result from [the audition](music-code.md) to show
the written and trial words, ring the affected notes and count any
outside the strip. **Use here** or **Use on N notes** applies the
checked replacement to the local draft in one undo step, selects the
suffix and leaves the strike selected. Invalidate the offer when the
selection, text or check changes. Show **Audition only** with the reason
when the edit cannot be verified. Keep that reason available on hover.
During **Trying…**, the arrows step from the pending choice. Only a
successful preview replaces the last comparison and its inspector.
Stopping or failing leaves the previous note available. **Done** stops
any pending or playing comparison and closes it. Only writing the
draft changes the project.

**Inside note** opens a signal path in place of the source. Start with
the most recent audio event or test key, defaulting to the first event
or a mapped key when there is no phrase. A right-click on the strip
selects a strike without playing it. A primary click while inspecting
selects it and plays the dry strike. Ring the selected event. A test
key carries an explicit label and no event ring. A MIDI reference,
analysis or drawing has no sound path here. Show any per-strike knob
turns on the phrase strip when pointing at the note. At a turned knob in
the signal path show its base, signed addition and effective value.
Mark a sum that clipped to the knob range with **At limit**. A looping
read can show both **Travel** (the distance covered) and **Wrap**
(the position within a single turn) upstream of the sampler.

Use a separate transient `music.trace` job for the selected strike.
Release obsolete work on a new selection, draft revision, conflict or
close. Measurement never reserves the audition channel. Draw up to
64 stages on a page, each with up to 128 min/max bins on a shared
time axis. Fit each row to its own peak. At the cursor show the first
sample of the interval, its time and the unit when known. Show the
unscaled peak and RMS of sound, and distinguish control signals.
**All steps** includes the intermediate calculations.

**Zoom** (Z) or clicking the time ruler requests a few periods of
the struck pitch around the indicated point. Use `window_seconds`
and `seconds`. Label the start from note-on and ticks from that
start. Show the first sample of each interval joined to the next,
with its min/max range. Keep the full note's level scale. Bracket keys
step by a window. **Full note** (Z) restores the whole axis. Changing
the view leaves playback, comparison choices and draft history alone.
Use the same window when tracing a trial or another page of signals.

**Wires** (W) centres the selected signal between its inputs and its
direct uses. Request `connections:true`. Show the measurement time
from note-on, the values at each input, any knobs upstream, the output
waveform and the source lines. Keep the selected window. Show left
and right connections separately where they differ. Scroll long
columns independently.

Click a connection to centre the stage at its other end. With the
keyboard, Left and Right choose a column, Up and Down move within it
and Enter follows the highlighted connection. Home, End and the page
keys move within the same column. For a step outside the current list
fetch one **All steps** page by step number. **Back** (Backspace)
retraces up to 128 moves on this strike. **List** (W or Escape) returns
to the stages with the current one selected. Following wires is silent.
Viewing a comparison in **Wires** keeps it open. Following a connection
from it ends the comparison and follows the corresponding written wire.

A `component` stage is a C++ processor written in the score. Name its
row by the stage `label` and mark it **C++**. Selecting it shows its
state count, instruction count and cost after the name. Its source line
is the Lua call. **C++ source** (C) replaces the list or wires with a
read-only reader. Show the name, call line, counts and each declared
input with its reading and upstream stage. Below, show the canonical
`component.source` byte for byte in a scrolling monospace viewer with
line numbers. It accepts focus, caret movement, selection and copy but
not edits. Space, D, A, B and the **Line** button keep playing and
locating the stage. W shows its wires and C or Escape returns to the
previous view. Zoom, paging and changes are unavailable in the reader.
Clear the text while measuring. Restore the caret only for the same
stage ID and source. Moving to another component shows that source. Any
other selection closes the reader.

Right-click an input or press K with it highlighted to list the knobs
that feed it. With no input highlighted **Knobs…** lists those behind
the whole stage. Choosing a name scrolls its slider into view and
focuses it. Recheck and audition ordinary control edits on the same
strike. Keep the measurement window where possible. If the new note
ends before the cursor, measure the full note again.

Space or a double-click plays the selected tap through `music.preview`.
D plays the dry strike. B bypasses a filter or shaper. A and B mute the
corresponding use at a sum or difference. Respect the command's listening
flags, show any attenuation and DC correction, and keep the code and
undo history intact. A changed setting gets a fresh measurement. Enter
or clicking the line number returns to the source site. Escape in the
path returns to the code without moving the caret.

When a stage has alternatives, show **Try wave…** for an oscillator
or **Try filter…**. F opens a row of choices in the same space as the
listening buttons. Put the written operation first. Click a choice or
use Left and Right to hear the full dry strike with `music.preview`
and `swap` ([ADR-0145](../decisions/0145-changing-a-stage.md)). D plays
the original and Space repeats the selection. Keep the same touch,
duration, word and separate turns throughout.

Once the audition starts, show the change with the affected note count
and instruments. Measure the trial with a separate trace of the proposed
patch. Keep the written path's addresses for subsequent choices. Allow
**Use in draft** or Enter only after a successful trial and only while
the same draft and strike are current. Select the replacement in the
source as one local undo step. A temporary word stays out of that edit.
Back, Escape or switching rows ends the comparison. Release obsolete
measurements and previews on leaving. If a call cannot be changed on its
own, explain why and keep the original available.

On a `harmonics` stage, **Harmonics…** or F opens a level chart in
place of the list or wires. Keep the selected signal on return. Show
one bar per harmonic, starting at 1. The level is the length of the
written sine and cosine pair before high-frequency rolloff. Keep the
scale fixed during comparison. Mark the old level on changed bars.

If the trace finds no candidate weight list, or a level exceeds the
editing range, allow inspection with the arrows, **Original** and
**Go to code**. Otherwise drag to draw, interpolating across skipped
bars. Release triggers one full dry audition. Escape during a stroke
restores the previous drawing. Click the number to select without
editing. Left, Right, Home and End move the selection. Up and Down
change the level by 2% of the chart height, or 0.2% with Shift. 0
silences it. Backspace or a right click restores a single level.

Send all differences from the written levels together through
`music.preview` ([ADR-0147](../decisions/0147-draw-harmonics.md)).
The chart shows the proposal directly. D plays **Original**, Space
repeats **Drawing** and **Reset all** returns to the written sound.
Invalidate the offer on pointer down, an intervening audition, or any
change of strike, score, settings or drawing. Only accept a returned
edit for the exact current drawing. Select the whole replacement in
the draft, including any intervening text, as one undo step.

When an instrument has no written events, label the button **Inside key**
and give the phrase strip's space to the code or signal path. Show the
strip and **Inside note** again when the player adds a phrase.

A selected named instrument has a two-octave audition keyboard.
Use `instrument_keys` to mark sparse maps and skip holes both when
stepping between pitches and when paging to the next range. Drag or
click to strike, with higher velocity towards the bottom of each key.
With focus, Left and Right audition adjacent mapped notes, Up and Down
page through the range and Space or Enter repeats the selection.
**Hold** chooses the time before release for test keys, initially
0.35 seconds. Offer 0.05, 0.1, 0.35, 1, 2, 5 and 8 seconds. Changing
it replays the current key with its word and touch. If a written event
is selected, leave that event and its word comparison alone and use
the new duration on the next key. Keep this choice in the editor,
outside the project and draft history. Send the same instrument,
key, velocity, hold, word and test-key pressure to `music.preview` with `play:true`
and to the key's signal path in `music.trace`.

Show **Pressure** (`music.pressure`) next to the instrument name only
when the selected keyboard reads finger pressure. Start at 0. Offer
0, 16, 32, 48, 64, 80, 96, 112 and 127. Left and Right on the button
change it by one. Divide by 127 for the score's steady `pressure` input.
Like **Hold**, changing pressure repeats a test key, including its touch
and word, or leaves a selected event alone. Keep it in the editor, even
when moving to a different voice. Never send it to an unresponsive
voice or to a scheduled event. Test under "music pressure".

These are isolated, one-at-a-time strikes. Changing **Loop** or **In mix**
leaves a key strike alone. With a voice and no phrase, show **Try key**
and disable writing until the score schedules events. Installing an
instrument remains an explicit action. An early Preview waits for the
current check to choose the phrase, report or mapped key. That request
yields to a newer audition, a draft change or Stop. A key click commits
the active numeric field before playing. Wheel motion accumulates in
whole notches. Ending a drag while the map is disabled cannot trigger
notes on a later hover.

An optional **Report** opens a read-only view of the score's measurements
and a JSON toggle. Display detected attacks and spectral peaks in musical
units. A check with measurements only shows the readings in place of the note
strip. In this case the Preview action opens Report and writing a take is
disabled. Keep the last readings visible while checking control edits.
Vary updates a report without requiring an audio device. `TextArea::readOnly` preserves navigation, selection and copy.
It blocks mutations, composition, undo and submission. Owner calls to
`setText` still replace the contents.

Keep one draft outside the widget tree, pinned to a project generation,
branch, destination and active take. Changing selection never moves a
draft. When asked to start elsewhere offer to keep, move or replace it.
An invalid target requires explicit rebinding, a copy onto a new track, or
a reload. A write captures its revision immediately and can finish after the
window closes. Adopt the new item and take even if typing continued. Keep
newer edits dirty. Surface closed-window publication failures through the
application's error handler.

`music_draft.h` holds that draft without widgets or the engine: its
content and sources, local undo and redo with the strike each entry
replays, the saved content that decides dirtiness, and the rules for
validity, moving, following the item and its sources, and pinning
sources after a write. `gui-music-draft.tests` checks them headlessly.

The editor's engine work and its widgets are kept apart. `MusicJobs`
(`music_jobs.h`) holds one job slot: it dispatches a job-mode command,
stamps the draft revision and audition ticket on the request, polls,
cancels and releases it, and knows nothing about the music it carries;
a completion applies only to the revision it was asked for. The editor
keeps one slot for checks, previews, writes and opens, and a second for
inspector measurements, so a trace never takes the device from a
preview. The views (`MusicWords`, `MusicLanes`, `MusicVoiceFiles`,
`MusicInspector`) each own their widget pointers, clear them when the
panel closes and report choices through callbacks; the editor decides
whether a choice is still current. Neither side reads the other's
state. `test_music_jobs.cpp` checks the runner without a window or
engine.

### 4.8 Render dialog

A front end to `render.*` (`engine.md` §3, ADR-0055). Every control maps to a
render-settings field (session-model §1.10). Nothing is GUI-only except the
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
  - **Plays** (engine.md §3.1, ADR-0097): Arrangement | Last capture |
    Launcher (`RenderDialog::Plays`), for Master mix and Stems. It is a
    one-off selector: never written to the project's settings or a preset,
    kept while the app runs, and back on Arrangement when the capture it
    chose is gone, also while the dialog is open. Under Regions,
    Arrangement is what is lit (the choice comes back with Master mix or
    Stems). File > Mix always plays the arrangement.
    - **Last capture** renders `performance: "captured"`, the capture
      `EngineApp::launchCapture()` returns (also after an engine stop), on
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
      engine.md's table of reasons, so a new one fails until it has words.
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
      (`RenderDialog::refusalWords`, the audio device dialog's rule), and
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
      whole error goes to the log (`onLog`, stderr).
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

Arm, input and monitor in TCP and mixer; record mode (normal, punch,
loop takes, ADR-0014/0015) in the transport.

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

`FileActions::setMusicDraft` supplies a revision token independent of project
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
again (which finalizes) instead of loading (`FileActions::checked`). The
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
their own copy in the project's media folder (session-model.md §5.3).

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

### 4.12 Racks (ADR-0062)

The rack window (`daw/gui/app/rack_*`) is a separate, resizable utility
window, as the routing matrix's, its placement in the UI sidecar
(`windows.rack`). View → Racks (ticked while the window is open) and the
track panel header's **Racks** toggle (§4.3, lit while it is open) run
`ui.rack`, which opens and closes it; `ui.rack.show {track}` opens a channel's first rack and
`ui.rack.add {track?}` adds one (on the given or selected channel, else on
a new channel). It follows rack.md §8.

- **Tabs.** One per rack, its home channel's colour as a dot and its label
  (its name, else the channel's); `+` adds a rack. A double click renames
  (`rack.set name`); a right-click offers Rename, the home channel and
  Remove rack. The window's title names the rack shown.
- **The space** has a grid of dots (crosses in Ion) at 24-unit intervals
  in patch coordinates. Zooming out coarsens the grid. An empty project
  shows “Build a rack” with a patch cable when there is room. A rack with
  only its own Outs and Ins shows **Add a module** and **Start from patch**
  below them. These open the browser on Modules or Patches with search
  focused. Adding the first other module hides both buttons. Middle-drag
  or Space-drag pans (Space alone, released without a drag, still plays and
  stops). Edge scroll, as in the arrange view (§4.3, the same zone and
  speeds, in window units whatever the zoom): modules in hand, a cable in
  hand or a marquee held within 24 units of an edge of the space, or past
  it, pan the view that way, sideways and up and down; modules keep their
  place under the pointer and a marquee keeps its first corner
  (`RackSpace::autoScroll(seconds)`, stepped by `RackWindow::tick`). A
  knob, a cable's amount, a display and a pan of the space do not. The
  wheel scrolls vertically, Ctrl+wheel (Cmd+wheel on macOS) zooms at the
  pointer from 10 to 400 % and Shift+wheel scrolls across; a sideways wheel pans
  horizontally. A display that hears the pointer keeps the plain wheel. Ctrl+= and Ctrl+- zoom, Ctrl+0 is 100 %, Home
  shows everything (at most 100 %, as far out as it takes) and Shift+Home
  fills the view with the selection (at most 150 %). Below 55 % the faces'
  small words go and each module's name is drawn over it at 10.5 points on
  its title colour, across its top when it fits and down its length when
  the module is narrow; the hovered and selected names are outlined. The zoom readout in the header toggles 100 % and
  everything. Each rack's view (offset, zoom) and the rack shown are in the
  UI sidecar (`racks`); a rack without one opens showing everything.
- **Modules** are drawn from their type's face (rack.md §4.5, or the
  module's `panel()`): a title strip with the label (the type's name; an
  Out or In module's `moduleLabel`), knobs, toggles, choices, sliders,
  readouts, displays, and jacks. A knob's or jack's name sits under it in
  a cell of its own (`rack_labels.cpp`): the line stops short of the
  controls beside it, and two names on one line split the room between
  them at one point (each its need, the rest shared). A control right
  under the name shortens the line; one its width would reach shortens it
  to no less than 8.75 units, below which the name narrows instead. A name
  that does not fit its cell is drawn smaller (8.5 down to 7.25), then on
  two lines where the space under it is free, then cut with an ellipsis;
  a hovered knob's value shows in the same cell. Whatever the layout,
  automatic or a module's `panel()`, no name runs into another or under a
  control (a test holds every stock and host face to it). Other words too
  long for their place (toggles, choices) are drawn smaller, down to three
  quarters of their size, or on two lines, before they are cut short. An
  Out module carries a tag under it naming the channel it feeds. A plugin module shows the plug-in's name and
  vendor on its plate and a window mark; a click (not a drag) opens the
  plug-in's editor, as the mixer's slot does. A module of an unknown type is
  kept, outlined in the clip colour, saying "Missing module" and its type's name.
  Bypassed modules are veiled and say so. Modules have a soft shadow and
  are dragged by any part that is not a control: a click selects, Ctrl+click
  or Shift+click toggles, a drag on the space draws a marquee (Ctrl or
  Shift adds), and the selection moves together as one undo step
  (`module.set x, y` in one transaction); the arrow keys nudge it 10 units
  (Shift: 1), one undo step a press. Delete, Backspace or Alt+C removes
  the selection (the space keeps these keys with nothing selected, so they
  never reach the arrange view's selection); Ctrl+A
  selects every module. Ctrl+C copies the selection with the cables among
  its modules, Ctrl+X cuts it, Ctrl+V pastes with the copy's top-left at
  the pointer (else the middle of the view), selected and in view, and
  Ctrl+D duplicates the selection, cables too. Copy and cut are
  `module.copy` (the engine's module clipboard, shared with agents: the
  modules as they are at the copy, plug-in state and learn bindings
  included, and the cables among them; a cut deletes only after the copy
  succeeds). Paste is `rack.paste {rack, x, y}`, one undo step, the same in
  the rack the copy came from, in another rack and after a cut; Paste is
  enabled while the clipboard holds modules. A right-click offers Open editor (plugins), Rename…,
  Bypass, Copy, Cut, Duplicate, Randomize, Presets… (the type's factory
  patches, `module.set preset`), Show source, Capture notes to track…
  (modules with pitch and gate outputs), Save as patch… (the
  selection) and Delete. A Notes module adds MIDI input… and Plays
  track…, each naming its current choice ("none", "any" or the device;
  "home" or the track). MIDI input… is None ("via its channel": the home
  or source channel's armed, monitored input; `module.set {device: null}`),
  Any MIDI input (`device: ""`) and each device `engine.inputs` lists (a
  saved one it does not list stays, checked, "not connected"; while the
  engine is stopped the menu says to start it); a device is heard armed or
  not. Plays track… offers None (`source: "none"`), Home (the rack's channel; `source: null`) and every
  other channel (`source`), then a checkable Hear MIDI sends (`source_sends`; disabled while the
  source is None). Each pick is one undo step. Capture notes to track… picks a channel, then a
  length (1, 2, 4, 8 or 16 bars, from the bar the playhead is in) and runs
  `rack.capture` with the module's first pitch and gate outputs (and its
  `velocity` output, if any) as a job (`async`): one undo step, a MIDI item
  on that channel at that bar. Window captures keep a link. The
  [Linked captures… menu](rack-link-editor.md) lists and refreshes them.
  While it renders, the status bar reads
  "Capturing notes… 40 %" (`job.get`, polled with the window closed too)
  with a **Stop** button (`job.cancel`: nothing is added), and the menu
  entry is disabled. Then the status bar says how many notes it caught,
  "Capture stopped", or, when the rack, the channel's items or the tempo
  changed meanwhile (`rack.capture_stale`), "The rack or the channel
  changed while capturing; capture again"; other errors as the engine
  gives them. On the space: Add module…, Add plugin… there,
  Load patch… (the browser's Patches view), Save rack as patch…, Paste, Tidy up, Show
  everything and Show selection. Tidy up is `rack.arrange` (one undo
  step): with two or more modules selected it reads "Tidy up selection"
  and moves only them, from their top-left, then brings them into view;
  otherwise it lays out the whole rack and shows everything.
- **Adding at the pointer.** Typing a letter or digit over the space, a
  double click on it, or its menu's Add module… opens a search list there
  ("rack.add": the browser's entries, Plugin… and the rack patches
  included). Like the browser, it ranks exact names, IDs and short keys
  first, followed by name prefixes, word prefixes, exact module tags and
  other name substrings. Further matches must contain every query word
  across the name, ID, description, category, tags, jack and control
  labels and choices. Earlier matches rank higher, with choice labels
  and the tags of modules inside patches last. Search ignores case and
  extra spaces. Slashes separate terms and hyphens are optional.
  LPF, HPF, BPF, VCF, PWM and S&H also find the spelled-out functions.
  Enter or a double click adds the choice with its top centred at the
  point, selected. A new cable dropped on nothing opens the
  same list (without Plugin… and presets), and the module chosen takes the
  cable: on its first input of the cable's signal, else its first input
  (from an input: its first output of that signal), the module beside the
  point on the cable's side, the module and its cable one undo step.
- **Jacks** are circles ringed in their signal kind's colour (§7); outputs
  sit on a plate, as on hardware. A jack glows by its level from the
  module's telemetry (an input by its cables' sources'); a poly output shows
  its channel count. Dragging from an output draws a cable that follows the
  pointer, and the jacks it may end on answer with a ring; dropping on an
  input connects (`cable.add`), on a knob makes a modulation cable. Dragging
  from an empty input draws one backwards to an output. Dragging a
  connected input picks up its last cable by the plug: dropped elsewhere it
  moves (one undo step), dropped on nothing it is removed.
- **Plug-in parameters.** A cable from an output dropped on a plugin
  module's body (which outlines itself and says "Drop to modulate a
  parameter" while a cable is over it) opens a searchable list of its
  plug-in's modulatable parameters, by name with their group; Enter or a
  double click makes the cable (`cable.add` to `fx_N.<key>`: the semantic
  key, else the plain decimal CLAP id, `fx_N.12`, as for a third-party
  plug-in without semantic keys; amount the command's default, half the
  range).
  A VST3 plug-in's list says it takes no modulation, as does a plug-in with
  no modulatable parameter. Each parameter the module's cables reach is a
  socket on its top edge, left to right in the order of their first cable
  (closer together when many); hovering one, or a cable into one, shows the
  parameter's name and amount over it ("Cutoff · +50 %"). Its amount is an
  arc around the socket (270 degrees at ±100 %) and drags like a knob's
  ring: 160 points from −100 % to +100 % (Shift finer), one undo step.
  Dropping another cable on a socket adds it to that parameter.
- **A cable's right-click** (on its cord, or on a plug-in parameter's
  socket) names what it reaches ("Cutoff on Synth"), offers Amount… for a
  modulation cable (a field: a plug-in parameter's in percent, a knob's in
  its modulation unit; `cable.set`), Change parameter… for a plug-in
  parameter's (the list again; the cable keeps its amount), and Remove
  cable.
- **Cables** hang between their ends, deeper the longer they are, drawn
  above the modules in their output's signal colour (or the cable's own
  colour), with a dark edge and a highlight, plugs at both ends; a
  modulation cable plugs into its knob's rim. Poly cables are thicker. A
  cable glows around its cord, and its core brightens, as strongly as its
  source output's level (the jacks' measure; a pitch cable only faintly);
  a cable that crosses the view glows from an out-of-view source too: such
  a source is not watched, its outputs' block peaks are read
  (`EngineApp::moduleOutputLevel`, a gate on when its peak is) while the
  transport plays, and are zero when stopped. While a module or a cable is hovered, or modules are selected, their
  cables are drawn at full strength and on top and the rest step back (to
  12 % with eight or more cables, else 45 %); with nothing in focus, eight
  or more cables are drawn at 70 %. While a cable is drawn, the others dim. A cable that closes a loop (`rack.get`'s
  `feedback`: it reads the previous frame) is dashed over a dim cord.
- **Knobs** drag vertically, 160 points end to end at any zoom (Shift:
  ten times finer), along the travel MIDI learn turns them on
  (`rack::knobPosition`/`knobValue`: a frequency's logarithmic), double-click resets, and show their value while hovered
  or dragged; a drag is one undo step (`module.set params` coalesced by
  gesture). Choices and short integer ranges show their steps as dots;
  a choice drawn as a box steps on a click. Modulated knobs carry a ring
  outside the travel: faint for the range the cables' amounts span, bright
  to the value they make now (telemetry); dragging that ring sets the last
  cable's amount (`cable.set`). A right-click opens the knob's menu in the
  order and wording of the strips' parameter menu (§4.2): MIDI learn…, Show
  lane, Reset to the default ("Reset to 0.0 dB"), then a choice's options.
  Show lane makes an envelope on the knob holding its value
  (`env.add {module, param, points}`), shown as a lane under the rack's home
  channel ("Rack » Module · knob", on the knob's own scale); once there, the
  item shows or hides that lane. MIDI learn… opens the learn dialog (§6)
  for the knob: it listens, and OK binds what it heard (`module.learn.set`;
  a toggle's CC defaults to toggle mode, others offer soft takeover). A
  bound knob carries a small accent dot in its gap (a control, at its
  corner), and its menu names the controller ("MIDI learn… (CC 21 · ch 1)") and
  offers Remove MIDI learn (`module.learn.remove`). The controller moves
  the knob through `module.set`, so the window's knob follows it along the
  same travel (tested end to end with a dummy device's CCs). A plugin
  module's knobs are its plug-in's (the FX window's learn).
- **Outside the rack.** A rack's Macro modules are its performance
  controls: their cabled knobs show in the FX window of each channel the
  rack feeds, as a Rack device with Open (§4.5).
- **Browser.** A column on the left (the header's Browser button shows or
  hides it) with two views, Modules and Patches, side by side at its top.
  It opens on Modules, which lists module types only, so what it shows
  does not move as patches are added. Switching views clears the search
  and keeps each view’s category. The dropdown gives counts before search.
  Modules are grouped by origin with Host first (Plugin… first), then
  stock types in 15 musical families, then Library and Project. The first
  tag of a stock module determines its family. Unrecognized primary tags
  fall back to Stock. A category narrows the filter chips to its tags.
  The row shows the selected tag, the most common tags and "+N" to open
  the alphabetical list. Choosing a tag folds the list. Changing
  category clears the selected tag. With all categories shown, search groups
  name and tag matches before other matches. A row gives a one-line description.
  A double click or Enter adds the type in the middle of the view; dragging
  a row into the space adds it where it is dropped. Plugin… (and Add
  plugin…) opens the plug-in browser; the plug-in chosen becomes a plugin
  module (`module.add {plugin}`), with note jacks when it is an instrument.
  A right-click on a row offers Add to rack and Show source. While a row
  of either view is hovered, a card beside the browser shows its whole
  description (and a module's tags; a patch's kind, module and cable
  counts and module types).
- **Patches** are rack presets (`rack.preset.*`, rack.md §7.1), on the
  browser's Patches view. Search includes the patch name and description,
  category and module names, short keys and tags. There are no tag chips.
  "Yours" holds saved presets. The factory sections are Generative
  (self-playing), Instruments (Notes) and Effects (In). Each row carries
  a description or a summary. A double click or a drag loads one into
  the rack shown (`rack.preset.load`; a drag at the
  drop point, else beside the rack's modules), its modules selected and
  brought into view. Into an empty rack (only its own Outs and Ins) a
  load replaces nothing: the patch's Out and In are the rack's own (`io:
  join`), moved to the patch's own places, so the patch keeps its layout
  (rack.md §7.1), one undo step, and everything is shown. A right-click
  offers Load into rack and, for the user's own, Delete patch (a factory
  patch of the same name comes back). Saving (Save as patch…, Save rack
  as patch…) asks a name in a field over the space (the rack's label, or
  the one module's) and
  calls `rack.preset.save` with the selection's ids or none; a name in use
  asks Replace "<name>" before saving with `replace`. The list is read when
  the window opens and after each save or delete.
- **Source.** Show source opens the type's code (`module.get {type}`) in a
  code view over the window, titled with its name, origin and id. A library
  module's is editable: Save or Ctrl+Enter writes and compiles it
  (`module.write`), racks using it reload, and a mistake is marked on its
  line, the caret moved there and the message said under the code. A stock
  or project module's is read-only and offers Make editable copy
  (`module.fork` to `com.library.<name>`), which opens the copy.
- **Telemetry.** While the window is open the visible modules are watched
  (`Instance::watch`) and read about 30 times a second; hidden or scrolled-
  off modules are not.
- **Displays.** A module with `draw()` draws itself under its controls,
  in its own coordinates, through the window's copy of the module: its knob
  values and the `Shared` state the telemetry carries. Its palette is the
  app's theme. A hook that spends its budget stops and says "draw() ran too
  long"; the rest of the window draws on. A module with `pointer()` hears
  the mouse on its displays (`panel()`'s `display` rectangles) where no
  control is, in its own coordinates, as a plugin editor's does: a press,
  each move while held (a drag, wherever it goes) and the release; a hover
  and its leaving; the wheel. Its knob edits (`Param::edit`) are
  `module.set`, one undo step a press or a burst of the wheel; on a hover
  they do nothing. There a press does not move the module, and the wheel is
  the module's; Ctrl+wheel scrolls the space, the right button still opens the
  module's menu and the middle one still pans. A module without `pointer()`
  is dragged by its displays as by the rest of its body. Editors such as
  Wave Sketch interpolate across the columns a stroke crosses even when
  consecutive pointer events land several columns apart. Undo restores the
  entire stroke at once.
- **Status bar.** The rack's label, its module and cable counts and the
  selection's size, then the wheel navigation hint and any capture or notice. With the transport
  stopped, a rack holding a Transport module or a module whose type is
  tagged `sequencer`, `clock` or `song` (including rhythms with an internal
  song clock) adds "Stopped: press play to start the patch"; it
  goes when the transport plays and comes back when it stops, whoever
  moved it. It is a hint from the module types: a sequencer clocked by a
  free-running module plays while stopped all the same.
- **Elsewhere.** A channel's input menu lists every rack's Out modules
  ("<rack> » <Out>", with the home channel's colour) after the device's
  inputs, and New rack on this channel; picking one is `track.set
  {record_rack}`, and the strip's input button names it the same way.
  The menu has one **No input** item at the top in its own section, followed
  by hardware audio, MIDI devices and rack Outs in separate sections.
  Choosing any input replaces the other kinds (ADR-0074); No input sends
  all three clear fields in one `track.set` edit. In a mixed strip selection,
  input changes apply to channels only. Choosing hardware audio or MIDI for
  multiple selected channels reports the names of channels whose rack Outs
  were replaced in the status line. Single-track input choices preserve an
  earlier status note. Only the selected input is checked. While the engine is stopped, No input and rack choices remain
  available, with a disabled notice instead of device ports. The TCP and
  mixer input buttons name the one selected input. To play a rack with a
  keyboard, choose the keyboard on another channel and send it to Notes.
  A
  channel's right-click menu offers Show rack (when it has one) and Add rack
  (Add another rack).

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
(ADR-0073) are members of the MIDI port records, `midi_outputs` (1.8,
`{"<port>": {enabled, offset_ms, reset_on_stop, clock, transport, spp,
mtc, clock_while_stopped}}`), which the engine writes on every
`midi.outputs.set` and reads at start; a GUI save keeps them as they are
on disk.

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

*Plug-ins* is the plugin browser (§4.5) as a panel's content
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
strip's "+" (§4.5) is for one track and is unchanged (it opens on its first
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
with the FX window (§4.5).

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

A file **drags into the arrangement** (`PluginDrag::dragTo`): the chip
carries its name, and the place it would land is outlined, the lane of a
row that holds items or the empty space under the last row
(`Shell::fileTargetAt`; not the control panel, a buss or an automation
lane). The release there drops it as a file dragged in from outside the
app (§4.3: `item.add` at the pointer's snapped position on that row, or on
a new track under the rows); a release anywhere else does nothing. A
folder does not drag.

*Media* lists the audio the project holds (node ids under
`side.browser.media`): one row for each of the session's media sources
(session-model §1.6), by its file's name without regard to case, with the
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
before it is added: `audition.play` with the file's path (engine.md "File
audition", ADR-0094), on the device's outputs 1/2, outside the project,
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
  pass of the loop (`SideBrowser::sync`, `EngineApp::auditionStatus`): the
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
the drag (`PluginDrag`): a chip with the plugin's or the chain's name
follows the pointer on the overlay layer (`plugin.drag`), and the track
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
a bar in the thing's colour (an item's as the arrange view draws it, §4.3;
a track's own; none without one), its name in the title size
(`inspector.title`) and a line under it (`inspector.detail`):

| Selection | Title | Line |
|---|---|---|
| One item | Its name as the arrange view shows it (§4.3), else "*track*'s item at bar *N*" (§4.1) | "Audio item on *track*", "MIDI item on *track*" or "Empty item on *track*" |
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
| Crossfade (`inspector.crossfade`, `inspector.crossfade_shape`) | One selected piece of a comp with a seam between takes (session-model §1.5.1): the comp's crossfade, "0.010 s" (`views::compCrossfade`), and its shape, Equal power or Linear | A number, with or without "s" (0: a hard cut), or a choice | `take.comp` with the comp's spans (`views::compSpans`) and the new length or shape, for every seam; one undo step |
| Group (`inspector.group`) | One selected comp piece on a track grouped for edits whose comp the engine reads as differing from the group's (`views::compDiffersFrom`): "Differs from Close", the group's first track; no row when it is in step | read only | (the crossfade handle or the Crossfade field on the group brings it back in step; other comp gestures leave a differing seam as it is) |
| Mute, Loop, Lock (`inspector.mute`, `.loop`, `.locked`) | Cells (§4.2), lit when on | A click | `mute`, `loop`, `locked` |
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


### 4.15 Clip launcher (ADR-0097; steps L3 and L4)

*Specified from gui-lead's mock 13 (19 Nov) and built on gui/launcher-pane
(`views::LauncherPane`, `views::LauncherHeader`, views/launcher.h; L4's
Capture in `gui::CaptureControl`, app/launch_capture.h); all of it is
built. "Clip launcher" is always said in full: "the launcher" elsewhere is
the process that starts the app (ADR-0091).*

**Where it is.** The clip launcher is a pane between the track panel and the
lanes, on the one row model: its rows are `TrackLayout`'s rows, with the
same heights, scroll and colours.
- **Shown.** It is shown by View > Clip launcher (`ui.clips`, ticked while
  shown) or the track list heading's **Clips** toggle (§4.3) and saved in the UI sidecar (`arrange.clips: {shown, width,
  full, follow_song, write_context}`, each only once chosen; the last two
  are the scene menu's checks, below). The sidecar's entry wins. Only when there
  is none does the project decide: one with scenes opens with it shown, and
  one without (a new project too) hides it.
- **Width.** Unset, it is wide enough for its columns (every scene, the +
  cell and the Arr column; at least two scene columns and the Arr column).
  Dragging its right edge (4 units) sets the width. Dragged past the room
  the lanes need (120 units), the clip launcher fills the view and the lanes
  and the ruler hide; a drag back brings them at the dragged width. When the
  scene columns are wider than the pane they are cut at the Arr column,
  which stays at the pane's right edge.
- **Wheel.** Over the pane the wheel does what it does over the track panel
  (`tcp.wheel`): the rows scroll together.
- **The header cell (amendment L-h).** Above the scene headers, the pane
  takes a cell in the arrange header row, beside the ruler, as wide as the
  pane. A title and count sit above **Stop all** (`launch.stop`, every
  track), **Arrangement** (`launch.arrangement`, every track back to the
  timeline) and **Capture** (L4). The buttons measure 60, 92 and 76 units,
  6 apart with an 8-unit margin. Below 256 units the buttons become
  32-unit glyphs. Each keeps its hint (`LauncherHeader::hintAt`) and
  activates on press. The scene columns end at a 28-unit Arr column.
- **Capture** behaves as recording does. A click arms it
  (`launch.capture {on: true}`: from the position heard now, or where
  playing starts), and it is lit while armed, as the transport's record
  button: a red dot, the cell washed and outlined in `armed`. The engine
  keeps the launches while the transport runs. When a stop, a seek or a
  loop change ends the capture, the app commits it (`launch.commit`, one
  undo step, as a recording is committed at stop) and, still lit, arms the
  next one; a click on the lit cell turns it off and ends the capture:
  while playing on the next boundary of the project's launch quantize
  (`launch.capture {on: false, quantize}`, as a scene launch made then would
  land), the cell staying lit, outlined dashed as a queued cell, until the
  engine has heard it, then commits it (`CaptureControl::ending`,
  `ArrangeView::setCaptureEnding`); stopped, at once. A second click before
  that boundary ends the capture at once (`launch.capture {on: false}`)
  and commits it: an impatient click means stop. (An agent cancels the end
  with `launch.capture {on: true}`.) A capture in which every track followed the arrangement writes
  nothing and makes no undo step. A refusal (no engine running, a locked
  item in the way) shows its message in the status line. A commit that
  laid clips as written under another key (the answer's `mismatches`, with
  the `context.mismatch` warning) says so there as laying does: "Committed:
  Root is laid as written: its key D minor differs from C minor at bar 1"
  (`views::followNotice` with `launch.commit`, through
  `CaptureControl::onNotice`). A commit whose answer lists `stretched`
  tracks (audio played under a pitch-keeping playrate) adds "The audio on
  Keys was time-stretched as it played, so the committed take will not
  sound exactly the same there." with the tracks' names (ADR-0097,
  revision 2026-11-29; test_launcher.cpp).
- **After a commit made while stopped** (at stop, or the cell turned off
  while stopped) every track returns to the arrangement where playing
  starts (`launch.arrangement`), so play plays the take just committed, not
  the clips again. A commit made while playing (a seek or a loop change
  ended the capture, or the cell went off mid-take) leaves the tracks
  playing what they play.
- **The cell follows the engine's capture**, whoever armed it: an agent's
  `launch.capture` lights it too (`CaptureControl::lit`). A click on a cell
  lit that way ends that capture and commits it, as the toggle's own; at
  stop the app commits only a capture its toggle armed. An end the agent
  asked for (`launch.capture {on: false, quantize}`) shows as the toggle's
  does, dashed until its boundary (the engine's pending end,
  `EngineApp::launchCaptureEnding`), and a click then ends the capture at
  once and commits it, as a second click does.
- **A refused commit keeps the performance.** When `launch.commit` refuses
  (a locked item under a track that left the arrangement, a clip loop with
  no item equivalent, a captured track or clip deleted meanwhile), nothing
  arms, since arming would replace the capture the engine holds. The cell
  goes dark, and the status line gives the refusal and says the
  performance is kept. The next click commits it first and, if that
  succeeds, arms. If it is refused again, the cell stays dark and the
  status line says one more click drops the performance and arms; that
  click tries the commit once more first. Opening another project drops
  it. The app services
  it once a pass (`CaptureControl::service`) and gives the view the state
  to draw (`ArrangeView::setCaptureArmed`).
- **A take the engine ended is committed** (ADR-0097, a capture kept).
  When an engine stop (Stop audio, Restart audio, a device choice) or a
  device restart ends a capture the Capture toggle armed or is ending, the
  app keeps the take (`EngineApp::launchCapture`), and the pane's next pass
  commits it, one undo step, also while no engine runs. A capture another
  caller armed (an agent's `launch.capture`) is not committed at a stop, as
  at a transport stop: its take stays kept, shown by the outline dot below;
  a click commits it, and Quit, New and Open finalize it like any kept
  take. The status line says so in the
  pane's words: "The engine stopped during the capture: its take (bars
  3–18, 2 launches) is committed." ("The audio device restarted during the
  capture" for a device restart). Nothing arms by itself after an engine
  stop: the cell goes dark. What is uncommitted is the app's answer
  (`captureUncommitted`: the view's `holdsPerformance` and `commit`), not
  the pane's copy, so a
  click after a restart commits the kept take, never the new engine's empty
  capture, and a click never arms over an uncommitted take. The launches
  the pane counts are the app's too (the view's `held`, what
  `launch.commit` lays down): a capture begun inside a crossfade does not
  count what the crossfade faded from, and one holding only a return's
  crossfade has nothing to commit, so the pane shows no kept take, says no
  commit at an engine stop and asks nothing before another project opens
  (round 221 F1).
- **A kept take shows.** While a take is kept uncommitted (its commit
  refused, or one an agent's capture left), the cell is dark with its dot
  drawn in outline in `armed` (`ArrangeView::setCaptureKept`,
  `CaptureControl::keptLine`). Its hint says what is kept, why and what a
  click does: "A take is kept, not committed: bars 1–2, 1 launch. Its
  commit was refused: the item at bar 1 on Drums is locked. Click Capture
  to commit it." The refusal is worded as in the unsaved-work question
  (§4.11), from its code and path; it never shows a command name, an engine
  message or hint.
- **A take whose commit was undone is declined.** It is not committed
  again and not shown kept; a click arms a new capture over it. The app
  keeps it, so redo still restores it, until the new capture hears a frame;
  the status line then says once "The earlier capture was replaced by this
  one."

**Columns.**
- **Scenes.** There is one column per scene in `order`, 82 units wide. Its
  31-unit header aligns with the bottom of the ruler and shows a
  ▶ and the scene's name.
  - A click on the ▶ (the header's first 16 units) launches the scene
    (`launch.scene`). A scene whose
    every clip plays now has its header outlined, and its ▶, in `playing`.
  - A double-click on the name renames it in place (`scene.set`).
  - A drag on the header moves the column to the one it is dropped on
    (`scene.move`; past the last, the end).
  - **Dragged onto the timeline** (L4), the scene lies there from the bar
    under the pointer (`scene.insert {scene, bar, bars}`) for its longest
    clip's length rounded up to whole bars from that bar
    (`views::sceneBars`; an audio clip's seconds through the tempo map),
    as items and a section named after it, one undo step, with the scene
    menu's two checks (below). While it is held
    over the lanes the ghost layer draws a drop marker at that bar in
    `focus`, a light wash over the span and each clip's copy on its track
    (`ItemGestures::showSceneGhost`).
  - A right-click offers Rename, Colour, **Insert at playhead** (from the
    first bar line at or after the playhead), **Insert at end** (from the
    first bar line at or after the end of the last item or section,
    `views::barAfterArrangement`), both `scene.insert` for the same bars,
    two checks, **Lay out scenes…**, and Delete (`scene.remove`, with its
    clips).
  - **The checks** say how every scene is laid on the timeline, by a drop,
    Insert or Lay out scenes… (`views::SceneLaying`, one state per project
    view, saved in the sidecar's `arrange.clips`; both unchecked by default,
    for the drop and the menu alike). **Follow the song's key and chords**
    sends `follow: chords`; unchecked, `follow` is not sent, so each clip
    keeps its own Follow (the clip inspector's). `follow: key` and
    `follow: none` for a whole scene stay with the clips' own Follow and
    with agents; the check is not the whole of `follow`. **Write harmony to
    the context track** sends `write_context`: the clips' own key and
    chords go onto the context track under each section that has none. A
    pick toggles its check and closes the menu.
  - **Lay out scenes…** opens a dialog for `arrangement.build`: every scene
    in pane order, each with a check (on) and its bars (its longest clip's
    whole bars where it would land after the ones before it), **From bar**
    (the first whole bar at or after the end of the arrangement), and the
    same two checks, which read and write the same state as the menu's.
    **Lay out** sends the checked scenes in order (no repeats; an agent can
    repeat a scene); with none checked it is disabled.
  - A row's bars follow the rows before it until edited by hand: unticking
    or ticking a row, or editing a row's bars or From bar, works out each
    later row not edited by hand again where it would now land (so a meter
    change between them counts). An unticked row takes no bars. A row edited
    by hand keeps what was typed, and is never worked out again while the
    dialog is open. A From bar that is not a whole number from 1 to 100000
    changes no row.
  - A field is a whole number when it is digits, with spaces only at its
    ends. One that is not, or is 0 (the commands' own lower limit), is said
    in the dialog by its row ("Verse: give its bars as a whole number from
    1", "From bar: …") and nothing is sent. A whole number of any length is
    sent (held at a billion), so every other limit is the command's.
  - A refusal shows in the dialog (and in the status line) as the command
    says it, with names for ids (below), the first listed
    error when the arguments' form was refused, and the hint after. The
    error's path names the entry (`/sequence/<i>/…`, the i-th checked row)
    or `/bar`: that row's name goes first unless the message already says
    it, and a dot in `armed` marks the row (or From bar). The text wraps to
    the dialog's width. The dialog stays open with its entries; done, it
    closes.
  - A refusal of `scene.insert` (items already in the span, an empty
    scene, a looping clip whose period is not its content) shows its
    message in the status line and changes nothing.
  - **Names, not ids** (§4.1). The header draws an unnamed scene as
    "Scene N", the words its refusals use; an unnamed clip's cell draws no
    name (its row and column say it). Every launcher refusal reaches the
    user (the status line, the Lay out dialog) with each id in its message,
    hint and listed errors said by `views::objectNames`: the pane's
    commands (`ArrangeView::runLauncher`), items dropped into cells, the
    menu's Delete, Capture's refusals and the ruler's Capture as scene.
  - What laying did goes to the status line (`views::followNotice`): each
    clip that follows or was laid as written in another key, and, with
    write_context, a section whose harmony was not written ("Verse's harmony
    is not written: the context track has points there", "… its clips
    disagree at bar 9"); `arrangement.build`'s head names the scene, or
    counts them ("3 scenes from bar 5").
  - A last header cell, **+**, adds a scene (`scene.add`).
- **Arr.** A narrow last column, 28 units, holds per track a dot that is lit
  in `playing` while the track follows the arrangement. A click on an unlit
  dot returns the track (`launch.arrangement {track}`).

**Cells.**
- **Where.** Only a channel's row has cells. Busses, masters and automation
  lanes show ground across the scene columns. Clips are on channels only.
- **An empty cell** shows a small square in quiet ink, its stop zone, on a
  track that has clips (a track without any always follows the
  arrangement, so it has nothing to stop and its cells are all select
  zone). A click on the square stops the track (`launch.stop {track}`) and
  changes nothing else. A click elsewhere in the cell selects the cell (drawn as
  a selected clip's outline), so that a clip can be created or pasted
  there; it stops nothing. A double-click makes an empty one-bar MIDI clip
  there (`clip.add`) and opens it in the piano roll, one undo step. No
  text is drawn in it.
- **A clip** is a small item: a name bar in its colour (the track's when it
  has none) and its content drawn by the shared item-body functions
  (`views::drawAudioBody` / `drawMidiBody`, §4.3) over one period. A clip
  with a key at its start shows it short (`views::clipKeyMark`: "Dm", "F#",
  "G dor", "Eb hm") right-aligned in a 12-unit strip at the foot of its
  body, under the preview, with "→" before it in full ink when the clip
  follows the key or the chords, in quiet ink when it plays as written; a
  body lower than two strips shows no key. A modulated FX of its active
  take (ADR-0096 M5) marks the name only with `views::kTakeNameMarksShown`
  on, as an item's (off by default): the mark after the name, alone where
  the clip has none (`LauncherPane::Stats::marks`). An audio clip's own fades
  (`fade_in`, `fade_out`, schema 2.22) shape every pass, so the cell draws
  one pass's over its body as an item's are drawn (`views::drawFadeCurve`,
  shared with `Lanes::drawFades`): the gain curve from the period's start
  and to its end, and the shade over what it takes away, above the key
  strip and cut at the Arr column. A fade longer than the period is accepted,
  as the engine accepts it, and the cell shows only the share a pass reaches,
  as the engine plays it: a fade-in of L on a period P ends at
  `fadeGain(P / L)` at the pass's end, and a fade-out starts the pass there.
  Each fade is shown on its own: fades that overlap draw two curves, as an
  item's do. A fade is drawn only where there is room:
  a body at least `LauncherPane::kFadeRoom` (8 units) high and the part shown
  at least 2 units wide. A MIDI clip has no fades and draws none; no text is
  drawn for a fade. A muted clip is dimmed, as a
  muted item is. The pane dims what a press would be refused for right now, as
  the engine answers it (`EngineApp::launchRefusal`, `sceneLaunchRefusal`; the
  app hands the views a `views::LaunchRefusals`): a clip as a muted clip is
  dimmed, a scene's ▶ in quiet ink at the same 0.45. A clip is refused when
  its track is frozen (`track.frozen`, with the engine running or not), when its
  audio did not fit the prepared-audio budget (`launch.memory`), or while the
  latest published plan does not hold it yet (`launch.clip`: a clip just added
  waits there while audio is prepared, which holds every load). A scene's ▶ is
  dimmed when `launch.scene` would refuse: nothing it holds can play, frozen
  tracks' and memory-skipped clips left out as the command leaves them out
  (`launch.scene`), or a clip it would launch with the rest is refused
  (`launch.clip`); a scene holding one memory-skipped clip
  launches the rest, so its ▶ stays bright and only that clip dims. Refusals
  that depend on the transport (no engine running, a relocation, a full queue)
  are not shown. While the pane is shown the app asks again, every clip and
  scene in one call (`EngineApp::launchRefusals`, one pass over the clips),
  only when `EngineApp::launchRefusalGeneration` moves (a published plan, an
  edit, an engine started or stopped, a project opened; `gui::RefusalWatch`,
  each frame), at most once a frame, so a fader drag, which edits every frame,
  asks once a frame; while it is hidden nothing is asked, and the first frame
  it is shown asks if anything moved meanwhile. No text is drawn for a
  refusal, and the code gives it no look of its own; a click still asks, and
  the refusal's message reaches the status line.
  - **Launch zone:** a ▶ at the left of the name bar, always drawn (in the
    name bar's ink while idle).
  - **Playing:** the ▶, an outline, and a progress line along the bottom
    edge, all in `playing` (telemetry, `launch.state`). The playing ▶, a
    clip's and a playing scene's, sits on a small square of the theme's ink
    or ground, whichever `playing` contrasts with more, so it reads on any
    clip colour in either theme.
  - **Queued:** a dashed outline in `playing` until the boundary.
  - **Held silent** (a `once` clip that ended): the outline in `playing`,
    the ▶ in the name bar's ink.
- **While a clip holds a track,** or a launcher stop leaves it silent, its
  items dim as muted ones do (their labels at 0.45) and its Arr dot is
  unlit (`TrackLayout::heldTracks`).
- **Telemetry.** The app reads `EngineApp::launchState()` each pass and
  gives it to the view (`ArrangeView::setLaunchState`, `views::LaunchView`
  per track: what it plays as heard, the clip, its position in its period,
  what is queued); the pane redraws only when it changes.

**Gestures.**
- **Click the ▶** of a clip: launch it (`launch.clip`). It does not change
  the selection.
- **Click the body** of a clip: select it (Ctrl adds to the selection). It
  never launches. A click on the lanes clears that selection.
- **Double-click the body**: open it in the piano roll (MIDI) or the
  bottom pane's audio form (audio: its waveform and clip-time lanes, §4.7). The editors and content commands take the clip as
  they take an item (ADR-0097, "The take owner").
- No click does two things: a clip's ▶ only launches and its body only
  selects; an empty cell's square only stops and the rest of the cell
  only selects.
- **Drag** a clip to another cell to move it (`clip.move`), or with Ctrl to
  copy it (`clip.duplicate`; the copy becomes the selection). An occupied
  cell refuses the drop: the pointer says so and the cell is outlined in
  `meter-clip` (a cell that takes it, in `focus`).
- **Drag a clip onto the timeline** to lay a copy there (`item.add {clip}`),
  on a channel's own row, snapped as an item drag (Shift: free); the item
  ghost layer shows where it lands while it is held
  (`ItemGestures::showClipGhost`). **Drag an item into a cell** to make a
  clip from a copy of the pressed item's takes (`clip.add {item}`); the item
  stays where it was, the new clip is selected, and the cell is outlined
  while the item is over it (an occupied one in `meter-clip`, refusing it).
  With other items selected, each makes a clip on the row at its offset
  from the pressed item's, as a move offsets rows. Items on one track
  take the scenes from the dropped one in time order (the first in time
  the dropped scene, the next the scene after it, each track's run its
  own; the pressed item need not be first). One `clip.add` each, in one
  transaction (one undo step, "Clips from items"), ordered by row and
  position, and every target cell is outlined while held, `focus` if it
  would take its clip (empty, on a channel; the centre's stop square of an
  empty cell counts as empty) and `meter-clip` if not
  (`LauncherPane::showDrop`'s cells). Cells out of view (scrolled past
  the pane's scene columns or rows) are counted as "+N" in a small tag at
  the edge most of them lie beyond, on the pointer's row or column; the
  pane does not scroll. The new clips are selected
  (`ArrangeView::selectClipsIn`, at the next sync). A refusal of any
  (a taken cell, `clip.occupied`; a row whose track holds no clips) refuses
  them all with `clip.add`'s message. These refuse the drop before
  anything is sent (`gui.launcher.drop`), and the cell under the pointer
  is outlined in `meter-clip`:
  - an offset that lands above the first row, below the last or on an
    automation lane (naming the item);
  - a track's run longer than the scenes from the dropped one ("Keys's 3
    items need 3 scenes from Verse, and there are 2", the hint saying how
    many to add); a drop creates no scenes;
  - a selected item on a track without a row, a collapsed folder's child
    or a hidden track ("<item> is on a hidden track"), as such an item
    refuses a move.

  A drop on any cell of a scene column, taken or not, goes to `clip.add`. A refused drop shows the
  error's message in the status line (a warped take, `clip.unsupported`).
- **What laying did with the keys.** A clip or scene laid on the timeline
  from the pane (a drag, Lay on timeline at playhead, Insert at playhead or
  at end) says in the status line, without a dialog, what its clips' keys
  did, read from the answer's `followed` blocks (`views::followNotice`,
  routed from `ArrangeView::runLauncher` through
  `LauncherCallbacks::onNotice`). The notes are laid as written and sound
  as the place says (ADR-0098 amended, "following is playback"):
  - a clip that follows: "Riff follows: sounds in E minor, by degree"
    (one run of bars whose notes sound moved: its key and the interval
    "+2", or "by degree"); "Riff follows: sounds in E minor, then G major
    from bar 9" for several runs (more counted); "Stabs follows the chords:
    sounds in E minor"; notes folded into range counted;
  - a clip laid as written under another key or, in the same key, over
    another chord (`followed.mismatch {kind}`, with the `context.mismatch`
    warning): "Keys is laid as written: its key C minor differs from D minor
    at bar 21", "Pad is laid as written: its chord Am differs from F at bar
    5";
  - a clip that could not follow (`copied`): "Beat is laid as written:
    drums don't follow", "… audio doesn't follow", "… it has no key to
    follow from", "… it has no notes to follow";
  - a scene: "Verse at bar 21: " and each such clip's phrase ("Root sounds
    in F minor, +3"), joined by "; ", or, past 110 characters, how many
    follow and how many were laid as written, with up to three names each.

  A clip with nothing to say (no key change, its key the song's, or
  already in the key: a run moved by 0 or by degree into its own key) says
  nothing, so the last note stays.
- **What a context edit moved.** A key or chord edit made in the GUI (the
  ruler's `key.set`, `key.remove`, `chord.set`, `chord.remove`) says in the
  status line which items that follow the song now sound otherwise, found
  by comparing `model::soundingNotes` before and after
  (`views::contextFollowNotice`): "Riff follows the new chord at bar 6",
  "Bass and Keys follow the new key at bar 9: G major", "3 items follow the
  new chord at bar 6"; where a following note now finds no key to read
  (`context.no_key`), "Riff sounds as written from bar 17: no key there".
  An edit that moves nothing says nothing, and an agent's edit only redraws.
- **What a bake wrote** (`take.bake`, from the inspector or the Item menu):
  "Riff baked: 6 notes written as they sound", or, when the answer says
  `unrolled`, "Riff baked: its 4 passes written out, each as it sounds"
  (`views::bakeNotice`); several items, "3 items baked: their notes written
  as they sound".
- **Right-click** a clip: Rename, Colour…, Mode: Loop / Mode: Once,
  Quantize… (Project, Bar, Beat, 1/2 … 1/32, None), Duplicate (into the next
  empty cell to its right; none left is an error in the status line), Lay on
  timeline at playhead (`item.add {clip}`), Take FX… (the FX window on the
  active take's chain, which plays when the clip does; `FxWindow::openTake`
  opens a clip's take on the clip's track), Delete (the selection, one undo
  step). A right-click on an unselected clip selects it first. A row that
  opens a second menu ends in "…", as elsewhere. The clip and scene menus,
  their Colour… and Quantize… menus and the Rename field open at the
  pointer, as the track and item menus do, never in the window's centre.
- **Delete** removes the selected clips (`clip.remove`), one undo step,
  while a cell was clicked last, as Delete takes points after a lane click
  (§4.3; `UiState::clipsFocused`, set by a clip or cell click and cleared
  by a track, item or lane click). With only a cell selected it removes
  nothing: never the timeline items selected before.
- **Copy and paste** (with the launcher's keys, as Delete): Ctrl+C copies
  the selected clips; Ctrl+V pastes them from the selected empty cell, each
  as far from it as it was from the copied clips' top-left cell, in the
  view's channel rows and the scenes' order (`clip.duplicate`), one undo
  step, and the copies become the selection. A cell past the last channel
  or scene, an occupied one, or a copied clip that is gone refuses the
  whole paste, with its message in the status line (`gui::pasteClips`).
  Ctrl+X marks the clips instead of removing them (a clip has no place to
  wait in) and says so in the status line; the next paste moves them
  (`clip.move`), front first, so a layout pasted over its own cells is not
  refused by its own clips. The clipboard holds clip ids, which restart in
  each project, so it empties when another project opens (as the timeline
  clipboard does), and a paste there refuses.

**Elsewhere.**
- **Render dialog.** While any track is held by a clip, it says in one line
  that renders play the arrangement only (§4.8; built with L2).
- **Inspector.** After a launcher click it shows the selected clip (before
  tracks and items): its header (name; "MIDI clip on Bass, Verse"; its
  colour) and its fields, each one `clip.set` and one undo step: Name,
  Colour, Length (beats, or seconds for an audio clip), Gain, for an audio
  clip **Fade in** and **Fade out** (each a length in seconds, 72 units
  wide, and a shape: Linear, Slow, Fast, Slow, then fast, Fast, then slow,
  Equal power, Exponential; `fade_in`/`fade_out` and their `_shape`; a MIDI
  clip shows neither row), Plays (Loop / Once), Launch (the
  project's quantize, Bar … 1/32, At once), Follow (None / Key / Chords,
  ADR-0098: Key and Chords are disabled, their labels saying why, unless the
  clip is MIDI with a key at its start) and Mute, then while a route
  reaches an FX of its active take the Modulation row
  (`inspector.clip.modulation`, as an item's; ADR-0096 M5). Several clips show only
  their count. A refusal (a negative fade, say) goes to the status line and
  the field shows the clip's value again.
- **Status line.** It counts scenes beside tracks only when there are some
  ("4 tracks  2 scenes  version 9", `gui::countsText`).
- **Sections.** A section's right-click menu captures it as a scene
  (`scene.capture`, §4.3). There is no dialog for `arrangement.build`;
  agents use it.

**Tests (L3, L4)** (`test_launcher.cpp`, the ruler's in `test_ruler.cpp`,
and the inspector's, the piano roll's and `edit.delete`'s in their suites).
- Golden images of the pane with playing, queued, held, empty and selected
  cells and Capture lit, in Slate and Linen (`launcher-dark.png`,
  `launcher-light.png`), and a playing clip in every track colour
  (`launcher-playing-dark.png`, `launcher-playing-light.png`), and an
  audio clip with an equal-power fade-in and fade-out
  (`launcher-fades-dark.png`). Its fades are drawn where there is room:
  one fade one curve, none under 2 units wide or in a body under
  `kFadeRoom`, none for MIDI clips; an 8 s fade-in or fade-out on a 2 s
  pass of silence shades the top of the body at the pass's end (or start)
  and not its foot (gain 0.25 there), and two overlapping fades draw two
  curves (`test_launcher.cpp`). The inspector's
  Fade in and Fade out each run one `clip.set`, one undo step, undo takes
  back one, a refusal reaches the status line, and a MIDI clip shows
  neither row (`test_side_panel.cpp`).
- Capture with the dummy engine: armed, a launch, a stop committing the
  performance in one undo step and arming the next; refused without an
  engine; off with nothing played writing nothing. A commit refused by a
  locked item: dark, the performance kept in the engine, a click refused
  again and still kept, then after unlocking a click committing it in one
  undo step and arming; refused twice, a third click drops it. After a
  commit at stop the tracks are back on the arrangement, or queued to it.
  An agent's capture lights the cell, and a click on it while playing ends
  it on the next launch quantize boundary, the cell lit until then, and
  commits it. Off while playing ends on the next bar, then commits; the
  cell is dashed meanwhile, and a second click ends it at once and commits.
  An agent's quantized end dashes the cell too, and a click then ends the
  capture at once and commits it. A take kept across Restart audio is
  committed by the pane's next pass; after Stop audio, the pass with no
  engine commits it and says so, and nothing is armed after Start; a device
  restart (`DummyBackend::requestRestart`) commits it the same way, said as
  the device's. A refused take kept across Stop audio shows kept (the
  outline dot, the hint with the refusal and no hint text of the engine's);
  a click while still locked is refused and arms nothing, and after
  unlocking a click commits the kept take, then arms. A take whose commit
  was undone is not shown kept; a click arms without committing it, and the
  status line says once that it was replaced when the new capture hears a
  frame (`test_launcher.cpp`). Quit commits a launcher take before the
  usual question; a refused one is named on a clean project, Cancel keeps
  it, and after unlocking Quit commits it; a take whose commit was undone is
  not counted; a capture an agent starts, or a take refused, while Open's
  dialog is open is asked about again before the project opens; an edit,
  or an agent's capture, while the safe-load question is open asks the
  discard decision again on the next pass with the overrides set back, and
  then the plug-in question again unless it was answered "normally"; with
  nothing to save the plug-in question comes back from the normal load and
  the project never opens overridden (`test_app.cpp`, a rig that answers
  modes and settled reports as the engine does). A refused take's words are
  driven per launch: two locked items, a locked item on another launched
  track, a loop window, and a locked item under a fade-out's tail, also
  when the run's first launch is another clip (`test_launcher.cpp`).
- The pane against the engine (step E): at every step the clips drawn dimmed
  and the scenes whose ▶ is dimmed are exactly those
  `EngineApp::launchRefusal` and `sceneLaunchRefusal` refuse, by the code the
  view holds. Stopped, running, and at a rate that moves the pitch nothing
  dims, nor keeping the pitch, where a plain audio clip and one with a take
  envelope both launch, as does a MIDI clip; a
  clip with new audio just added dims with `launch.clip`, and the scene
  holding only it, until its audio is prepared and loaded; a frozen track's
  clips dim with `track.frozen` from the edit on and a scene left with nothing
  to play with `launch.scene` (golden `launcher-refused-dark.png`), whose dimmed ▶ click is refused with
  `launch.scene`, and stopped the frozen clips stay dimmed while no scene
  does. A clip whose audio did not fit dims alone with `launch.memory` while
  its scene's ▶ stays bright and launches the rest; any code set on the view
  dims the same way. A fader drag asks for the refusals once per frame that
  moved the head while the pane is shown, never while it is hidden, and once
  when it is shown again, each ask one `EngineApp::launchRefusals` call (a
  count, not a time).
- The clip menu's Take FX… handing the app the active take, and the FX
  window opening a clip's take chain.
- A scene dragged onto the lanes (its ghost, the command, the section and
  items after), refused on an occupied span; the menu's inserts at the
  playhead and the end; an empty scene refused; the bar arithmetic.
- Laying with following: a clip dragged to the timeline that followed the
  key, one copied under another key from its menu, one with nothing to say,
  and a scene inserted from its menu, each as the status line's words
  ("laying clips on the timeline says in the status line what their keys
  did"); `followNotice`'s wording of runs, degrees, chords, folding,
  copied reasons and a scene too long for the line; and in `test_app.cpp`
  the app's status line after a scene insert (snapshot
  `launcher-follow-status.png`).
- Paste in the clipboard's layout, refused past the last channel and onto
  occupied cells, and a cut's paste moving the clip; a diagonal cut pasted
  over its own cells; the clipboard emptied by another project.
- Every gesture above, through the dispatcher, checking the commands run
  and the session after; the engine's launch state reaching the pane with
  the dummy backend.
- The click zones: a click on a clip's ▶ launches and keeps the selection, a
  click on its body selects and never launches, a click on an empty cell's
  square stops and selects nothing, and a click beside the square selects
  the cell and stops nothing.
- `arrange-items.png` stays byte-identical with the pane hidden.

## 5. Agent panel (removed)

The app has no built-in agent (ADR-0043). Agents drive it from an external
harness through the MCP server (`command-bus.md` §4), with the same commands,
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
  the learn dialog of §4.5 with the CC mode and input choice, and soft
  takeover for a "(MIDI CC)" action that sets a value from a knob's
  position: the selected tracks' volume and pan, the master's volume and the
  playrate; with it, an absolute knob moves each value only once it reaches
  it, per track). The list shows
  a bound control after the keys. A press (note on, CC above 0, program
  change, an encoder step) runs the action once; the "(MIDI CC)" actions
  follow the value instead — the selected tracks' volume (the fader's
  travel) and pan (an encoder step is 1 %), the master's volume, a beat
  jog of the play cursor, the master playrate (§4.1), the **last touched
  send** (the level or pan the routing matrix moved last, §4.6; soft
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
- **Macros:** a sequence of actions (or a Lua script) run as one batch (one
  undo step), with typed prompts; the values given reach every step, each
  taking the ones its own prompts name. Macros nest up to 16 deep.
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
  still in View) moved to the track panel's header (§4.3). So a file from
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
  (§4.2).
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
  here but goes with the follow mode (§4.3); a saved `wheel.zoom` context
  (its former single setting) is ignored on load.
  TCP wheel defaults are plain scroll, and Ctrl and Alt resize all; over the
  lanes Alt resizes too, so Alt+wheel resizes every track wherever the pointer
  is over the arrange view. Each modifier combination can be rebound.
  Saved `zoom_height` bindings are ignored on load, retaining current defaults
  and unrelated customizations without changing the mouse file schema.
- **Preferences** (Edit > Preferences…): app-wide settings, never project
  state. A preferences file from a newer version (`engine::preferencesSchemaNewer`)
  is not read: `Preferences::load` refuses it as `preferences.newer` (path
  `/schema`), the app starts on the defaults, and it says so in the status line
  at start and in a line above the settings (`prefs.file.note`,
  `PreferencesDialog::fileNotice`), as well as on stderr; the hint says to
  rename the backup back to `preferences.json` to use it in the newer version.
  The file is kept beside itself as `preferences.json.<label, '/' as '-'>.bak`
  (a later, different copy as `….2.bak` and on; never overwritten) before a
  save writes this version's (`engine::keepNewerPreferences`; engine.md). The default monitoring of new channels (off, on — the default — or
  auto; `preferences.json`, supple.preferences/1.6, sets
  `EngineApp::defaultMonitor`, so the agents' track.add follows it too), and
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
  sizing (engine.md §2.2, ADR-0023, ADR-0024, ADR-0114). A note, shared with the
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
  `hybrid_scheduling` in `supple.preferences/1.12` (engine.md §2.2, ADR-0120)
  defaults to true for older files. The dialog calls `EngineApp::setHybridScheduling` at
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
  scope and that turning it off also drops plug-in locks (engine.md, Optional
  host-process controls); a third says how to grant the permission it needs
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
  `Shell::engineEvents`, which joins the messages of its `record.warning`
  events, each once, by "; " (`Shell::statusNote`). A `record.error` in the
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
  **Remembered load choices** (1.10, topic 7d): `plugin_overrides`, written by the safe-load question
  (below, "Safe-load question") and read back by it. The last section of the dialog is its list, "Plug-in choices": a heading
  in bold `small` over a rule with the count in quiet `caption` after it and a quiet **Forget all** at
  its right (only with rows), then one row of 24 to a choice on the form's grid: the plug-in in bold
  `ink` with its maker and version after it in `ink-quiet` on one line ("Unknown plug-in" when no
  name was recorded), what was chosen in `ink` where the other rows' controls start ("In a
  separate process", "Disabled", "Normally"), and a quiet **Forget** at the right edge. With none,
  one quiet sentence says nothing is remembered. More than six rows scroll. Forgetting is
  saved at once (`PreferencesDialog::setRememberedLoads`) and takes effect the next time a project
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
  `EngineApp::deviceReadout()` to show the running backend, rate, block, device
  period and output latency, a needed restart ("The device changed or went away.
  Restart audio."), or why audio is stopped. While running cleanly, the status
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
  `gui::refreshHeldBy`). A kept take does not hold it: the stop keeps the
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
  shows; the full error with its hint goes to the log (`onLog`: stderr), once
  until a start succeeds. The status lines wrap at plain spaces only; a number and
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
the engine's error code, which carries the cause (engine.md, the codes of a
failed start), and the audio system; the error's path only says which device.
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

[ADR-0158](../decisions/0158-appearance.md) defines four built-in designs.
[ADR-0159](../decisions/0159-transport-bar.md) keeps one transport bar in
every design. Four rising mint blades on graphite identify the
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
Slate and Top. Older palette settings, other schemas and unreadable files
use both defaults.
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
  the same ending at a bar for a master (§4.2). No box, bar or colour says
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
  as the colour of the track's items in the arrange view (§4.3). A new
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
  `docs/benchmarks/gui.md`; the gates of
  ADR-0005 §5 are acceptance criteria.
- Telemetry for long main-thread tasks in debug builds (a watchdog that
  logs any task over 2 ms with its command name).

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

## Platform directory roots (2026-10-14, ADR-0035)

Configuration, data and peak-cache defaults share core-base's paths helper.
Linux retains its XDG/HOME locations. macOS uses Library/Application Support and
Library/Caches; Windows APPDATA and LOCALAPPDATA. User Documents/media defaults
use paths::home(). Product slugs and explicit file overrides remain caller-owned.
Windowing portability is specified in ADR-0039; native
plugin-editor embedding is integrated through ADR-0040. Editor integration tests
build on all platforms; actual editor display tests still require the exact
SUPPLE_GUI_DISPLAY_TEST=1 opt-in. Linux pipe/poll injection fixtures remain
Linux-only alongside portable waitable coverage.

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

**Native fixture coverage (2026-10-15):** socket-agent and screenset Python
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

### Track groups and VCA controls (ADR-0052)

The track context menu's **Groups…** submenu creates a named group from the
selected tracks and opens existing groups. A group menu edits its name, color,
linked attributes, membership and active state, and adds/removes its VCA.
Defaults link volume, mute and solo. Headers show small colored membership tabs;
the mixer adds named tabs that open the group menu. Suspended groups are dimmed
in headers and marked with a dot in the mixer.

Linked volume and pan gestures preserve relative offsets, including peers
outside the selection. A selected peer is changed once per gesture even when
several selected tracks share a group. A value reset applies the requested
value to the first selected member of each independent group (the touched
member first in its group), preserving that group's other offsets. Alt/Option held at the start of a fader
or pan gesture changes only that member. Group suspension disables links,
including selection and matched-span item edits, but leaves VCA sound active.

A group's optional VCA appears after audio strips and before pinned masters in
the existing mixer. It has a name/color, member count/menu ("1 member", "2
members"), envelope button,
fader, mute and solo; it has no audio meter, pan, inserts, inputs or routing.
A right-click on its fader, mute or solo opens that control's parameter menu
(§4.2): MIDI learn (§4.5, `vca.learn.set`, ADR-0058), the volume or mute lane,
and on the fader Reset to 0 dB (`vca.set`); elsewhere on the strip, the
group's menu.
Members' fader handles continue to show their own levels. VCA volume/mute
lanes use the normal arrange automation editor and appear before the audio
track lanes. Nested VCA membership is available through typed commands.

Selection links select track peers together. Edit links select items on other
member tracks with matching project-sample start/end and the same lane token.
Move, trim, fade, mute, split, duplicate and remove reuse the typed linked
commands; batches with explicit peer operations bypass implicit propagation
so each target changes once. Take/MIDI-content edits stay local. Cross-track
moves require explicit destinations for every selected peer or command bypass.

### Frozen channels (ADR-0054)

Track-header and mixer context menus offer **Freeze** for channels and
**Unfreeze** while frozen. Freeze runs `track.freeze` as a background job
(`job: true`) through the command bus and does not follow it: the GUI shows
no progress and offers no cancel. Only a refusal to start reaches the error
line; a job that fails later leaves the channel unfrozen without a message.
The markers appear when the job's edit lands. Agents follow and cancel the
job with `job.get` and `job.cancel`. Headers and mixer
strips show a small snowflake (before the header's name, under the strip's name);
original items remain visible, dimmed with a small hatch and a snowflake before
their label. Existing fader/pan/mute/solo/send controls remain live. FX slots,
add-FX, polarity, mono, arm and monitor controls are disabled while frozen.
Frozen items can be selected; gestures cannot edit or move their content, and
opening an editor explains `track.unfreeze`. Commands enforce the same rule for
pooled edits and other callers. No additional panel or mode is introduced.

### Audio warp editing (ADR-0053)

Audio items display dim ticks for detected transients and solid handles/vertical
lines for authored stretch anchors. Waveforms use the same source-time map as
playback. Drag a hit to create an anchor, or drag an interior anchor to move its
item time; the source coordinate stays fixed. The overlay previews the destination,
current grid snapping applies (Shift frees it), and release commits one command.
A changed project/version cancels the marker gesture. Bundle anchors move together.

The menu bar's Item menu offers Detect hits, Add stretch marker at cursor,
Quantize audio, Slice at hits and Remove warping. Add stretch marker at cursor inserts an identity
anchor into each selected audio item whose interior contains the edit cursor,
using `take.stretch.add` without `source_pos`; existing anchors are not duplicated.
MIDI items are skipped. The entry is disabled unless some selected audio item
contains the cursor, is unlocked/unfrozen and nonlooped, and uses valid
Signalsmith pitch-preserving warp settings. It is one
undo step, independent of the menu pointer/grid, and preserves existing source
timing. Warp peers receive one edit per bundle; locks, frozen items and unsupported
loop/rate modes refuse the transaction as with other warp edits. Ordinary edit
groups do not propagate take-content changes.
Detect hits analyzes selected audio takes. Quantize audio uses the current arrange
grid and full strength; Slice at hits uses strength zero (split only). Both detect
missing or stale hits automatically, then apply the edit after the detection result
commits; this workflow has two undo steps. Explicit detection is still available
for inspecting candidates first. Changing the target items/takes while analysis
runs cancels the follow-up edit. There is no new panel or editing mode. The existing
status line displays detection, preparation and command errors.

## Crash reports and safe startup (ADR-0083; staged)

**Restart notice (topic 7b; delivered).** When an earlier run ended unexpectedly and the user has
not yet seen it, a banner (`crash.notice`) sits under the transport, above the arrangement: two
sentences of text (`crash.notice.text`) and the buttons (`crash.notice.show`, when there is a
report and a viewer to open it, and `crash.notice.dismiss`). It is not modal, takes
no focus and blocks nothing; recovery (ADR-0078) is its own offer and may show at the same time.
The text is the diagnostics library's `lastRunNotice` (diagnostics.md, "Restart notice"): that the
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
announce, and Dismiss acknowledges only the incidents the banner covered and hides it; no report or
marker is deleted. The banner reads the folder once, at start, reading the newest few reports to
learn their role (`kNoticeRoleReads`, 8). It is hidden, not built, when there is nothing to say, and under `--workdir`
it reads `<workdir>/diagnostics`. Wording is provisional (P12).

The paragraph is `ui::RichText`: runs of words that differ in weight or ink, broken at spaces
across runs.

**Crash report viewer (topic 7c; delivered).** Help > Crash reports… (`ui.help.crash_reports`; the
banner's "Show report" opens it on the incident it names) is a popup, `crash.viewer`, 12 units of
padding and 16 between groups, at most 980 units wide and as tall as its content up to the window (the
list and the report each scroll in a `ui::ScrollView` past that). Its header is the title and Close. Under
it is one quiet line saying that reports stay on this computer and nothing in them is ever sent (it is
also where the message about an action shows) with Open folder and Delete all… at its right; then a
list at the left (240 units), a 1-unit `rule` with 16 on each side, and the shown report. The list is every
report whose run is over and every run that left none (`listReports`), newest first, each a row 40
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
report's `capture` is `bridge`; topic 6c) the page says that, after "kept running": "The process wrote down where it
stopped itself: inside *the plug-in's* code. A plug-in runs in that process and could have written that account too, so
it points at the plug-in but does not prove it" (`fault_in_image`; for `active_token`, "a clue, not proof"; with no plug-in
named, "It names no plug-in"), and the threads' note adds that the process wrote them itself and could read only the thread
that stopped; the headline names the plug-in as for any report of that kind. The technical detail is below, every
section folded: a heading with the title in bold over a `rule`, its count quiet after it and Show or Hide at
the right (the whole row takes the click), and a body that starts at the heading's left edge, with the data (plug-ins,
frames, commands) in the mono face and full `ink` on an inset in the `well` colour, and the explanations as `caption` lines: the plug-ins the program had loaded (by their own names;
a frame in a plug-in's file is named by the plug-in), the separate processes (`bridges`), the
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
diagnostics folder in the file manager. Wording is provisional (P12).

**Safe-load question (topic 7d; delivered, `safe_load.{h,cpp}`).** Before the app's own File > Open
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

*Nothing reaches the engine until the open is about to happen* (round 6b). The check only reads and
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

*Two limits of the check* (round 6b; known, not closed). (1) It reads the head of every branch, not the
history steps behind them (`project.plugins`' description says so): a plug-in that only an older step
names loads without the question when the person undoes or restores to that step. (2) A project
template is checked at its path but loaded by name, and `project.template.load` takes no hash: a
template file that changes between the check and the load is loaded as it then is, unchecked. File >
Open and the two recoveries are bound to the checked bytes (`expect_hash`, `autosave_file`); templates
are not. Closing (2) means `project.template.load` taking the path or a hash; closing (1) means
checking the steps too.

*Remembering* is a preference, opt-in per question: `plugin_overrides` in `preferences.json`
(`supple.preferences/1.10`; absent and older files mean none) is an array of `{format, id, build_id,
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

**Disabled and failed plug-ins are marked (topic 7d, delivered).** Disabled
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
and `EngineApp::loadOverridesVersion()` on its regular tick or sync pass and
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

Recovery (ADR-0078) stays its own offer. No upload or global OS-reporting changes. See
diagnostics.md and STATUS for delivery scope.
