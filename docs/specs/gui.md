# The app and its toolkit

The app as a program: its thread and loop, what it saves, its toolkit, its
windows, the transport bar and status line, actions and keys, the designs, and
how it is tested. The code is in `daw/gui/`. What is inside the windows has specs
of its own: the [arrange view, launcher, mixer and routing](gui-arrange.md), the
[editors](gui-editors.md), the [side panel](gui-side-panel.md) and the
[dialogs](gui-dialogs.md), which includes project files and preferences. What a
person does with all this is in the [manual](../guides/manual.md).

Why the toolkit is our own and how fast it must be is
[ADR-0005](../decisions/0005-gui-and-windowing.md); what it measures is in
[benchmarks](../benchmarks.md#gui).

## One process, one thread

The app is the engine with a window. The interface runs on the model thread
([ARCHITECTURE.md](../../ARCHITECTURE.md)), which also runs the command bus, owns
the session, serves what plug-ins ask of the main thread and shows their editors.

- **Every change is a command**, the same one an agent or a script sends. There is
  no other way into the session, so what a test does through the app an agent can do
  too. All windows send them through `UiCommands` (`daw/gui/app/shell/ui_commands.h`). An
  edit of several steps is one transaction, and the commands of one drag carry the
  same gesture, which makes them one undo step.
- **Painting only reads.** A paint, and what it asks (whether an action is checked
  or enabled, the context of an action), never services the engine. That runs the
  timers of plug-ins, and an editor that draws in one leaves its own GL context
  current in the middle of our frame. The playhead comes from
  `Engine::transport()`. "app actions: the context reads the playhead without
  servicing the engine" holds this.
- **Nothing here takes long.** Scans, renders, waveforms, analysis and scripts run
  on workers or as [jobs](command-bus.md#jobs), and their answers come back as
  events of the loop. A task over 2 ms is counted, and `--bench` reports it.
- **`Application` makes everything and joins it** (`daw/gui/app/shell/application.h`). A
  window is given what it shares with others (`UiCommands`, the selection, a
  settings store) and knows no other window. How one reaches another is written in
  `application.cpp` and nowhere else.

## The loop

`FrameLoop` (`daw/gui/app/shell/frame_loop.h`) makes one pass at a time:

1. Plug-in editors get their descriptors, posted work runs, the engine ticks, and
   what it published goes to the windows and to agents.
2. The project's interface file is written if it is due.
3. Every part reads the model, in the order the parts were added. A part compares
   versions first, so a pass without news costs nothing.
4. Windows that are due draw. Then the loop sleeps.

- **Nothing polls.** A part with something to do later gives a deadline. Without a
  deadline or an event the app sleeps for good: meters stop asking once they are at
  rest, and the playhead asks for frames only while it moves.
- **One thread waits on descriptors** of the engine, the plug-ins and the loop
  itself (`FdWatcher`), and wakes the app. A descriptor that is ready is left out
  until it was served, and what was ready never reaches a later one with the same
  number. If this wait fails, the app says so and ends, since nothing would wake it.
- **One careless label keeps the app awake.** What is set to what it shows already
  must not invalidate itself.

**Frames.**

- The rate is the display's, divided by the smallest whole number that brings it to
  120 or below.
- Only the window that had the keyboard last waits for the display. All windows draw
  on this thread, and the wait of a covered one can take a second and hold up the
  rest. The others are paced by time. A wait of more than 250 ms ends the waiting
  for that window too, until it gets the keyboard again. "only the window
  last focused waits for vsync when it presents" holds this.
- An editor of a plug-in changes the GL context behind SDL's back. A window
  therefore makes its own current by force before each frame and again before what it
  drew is flushed.

## Observing the model

- A view draws a version of the session that never changes, and holds it as long as
  it likes. It compares the project's generation and the version with those it
  showed last.
- **Another project starts from nothing.** Its ids and version numbers can be the
  same as those of the last one, so the generation decides. Menus, prompts, drags
  and pending answers that belonged to the old project are dropped. "same-version
  project replacement resnapshots the arrange" and "project replacement clears the
  item clipboard" hold this.
- **A merge or another branch can give an object another id, and its id to something
  else.** A window that holds ids is told of it (`HeldIds` in
  `daw/gui/app/shell/noted_ids.h`) before anything shows the new head, and goes on with
  the same objects: drags end, menus close, and what is being typed stays. A prompt, a
  dialog or a clipboard notes the ids when it begins (`noteIds`) and asks for the
  present ones when it writes. For an object that isn't there it says so and writes
  nothing. `daw/gui/tests/test_application_ids.cpp` holds this.
- The branch's name can change without its version. What shows the branch compares
  that too.
- Within one project, what changed comes from the change list or from comparing
  shared objects ([arrange view](gui-arrange.md#the-views-know-the-model-not-the-engine)).

## What is saved, and where

The session never holds interface state, so moving a window is no undo step and no
difference in the project.

| File | Holds |
|---|---|
| `<project>.ui.json`, beside the project | selection, open panels and editors, window places, zoom, scroll, row heights, the playrate knob's range, screensets |
| `keymap.json`, `controls.json`, `mouse.json`, `menus.json` | the user's keys, MIDI controls, mouse map, menus and toolbar |
| `appearance.json`, `preferences.json`, `favourites.json` | the design and the transport bar's place; [preferences](gui-dialogs.md#preferences); favourite plug-ins |

All but the first are in the user's configuration folder and hold for every project.

**The project's interface file** (`daw/gui/app/shell/ui_persistence.h`; its sections are
registered in `daw/gui/app/shell/application_state.cpp`):

- Input or a command arms one comparison about a second later, and more input does
  not put it off. A worker writes. Switching projects and leaving flush first, and a
  background write never overtakes a flush.
- A file that is missing, or lacks a section, gives that section's defaults, not what
  the project before it had.
- **A file we cannot read is not ours to write.** With another major version, a
  read error or a failed lookup, the defaults are used and the file stays as it is,
  byte for byte. A file without a `schema` is read as 1.x.
- Save as keeps the layout on screen and writes it beside the new file, under the
  same rule.
- A saved window place counts only if a corner of the window is on a display that is
  there now.
- **A screenset** holds the docks, the side panel and the arrange view's layout, not
  the floating windows. It leaves out the two checks of the scene menu
  (`arrange.clips.follow_song`, `write_context`), which say what laying a scene does
  and are no layout.

`daw/gui/tests/test_persistence.cpp` covers these.

**Settings files** are read as [core-json](core-json.md#settings-files) says: an
entry that cannot be used is skipped, a damaged or newer file gives the defaults, and
the file as it was is kept with `.bak`. The status line and the top of Preferences
then name the file and its first problem; the log has all of them
(`Notices::settings`). A keymap and a mouse map hold only what the user changed, and a
menu file says which defaults it has seen, so new defaults reach everybody.

## Toolkit

`daw/gui/ui` is a small retained-mode toolkit of our own ([ADR-0005](../decisions/0005-gui-and-windowing.md)): a tree of nodes with an id, a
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
- **Continuous controls are coalesced** ([ADR-0060](../decisions/0060-live-edits.md)). While a fader, pan, slider or knob
  holds the pointer, only the latest motion is kept and delivered once a frame, just
  before it is drawn. Any other input delivers it first. Item and envelope drags take
  every motion. A control in hand ignores what the model reads back.

**Text.** Inter for the interface, IBM Plex Mono for values and code, Fraunces for
display. Both are bundled as subsets, and a character that is missing would be a gap:
a test checks the interface's strings against them. Numbers that change have figures
of equal width.

**Tests** render into an offscreen framebuffer and compare with the pictures in
`daw/gui/tests/golden/`. A picture that is missing fails.

## Names, not ids

No id (`tr_3`, `it_4`) is ever shown. An object drawn in its own place needs no name.
Where something refers to it from elsewhere (a title, a list, a menu, a message, the
file name offered for an export) it is called by `views::objectName`
(`daw/gui/views/include/supple/views/object_name.h`, whose comment has the table):
its name, else words that say where it is, such as "Bass's item at bar 9".

- Two takes of one item with the same name are told apart by their place, "Stabs,
  take 2". A copied effect says which take it is on.
- What is gone is "a removed …".
- Every status line passes its text through `views::objectNames`, which puts names
  for the ids in an engine's message. A message that already names the object with the
  id in brackets says the name once.
- Commands, their errors, the command log and what agents see keep the ids.

**Words.** What the user reads says **track**. Channel, buss and master are the
types of track and are named only where the type matters. "Strip" is the code's word
and is shown nowhere: "the GUI's strings say track, never strip" reads the string
literals of the interface.

## Windows

**The main window** has the menu row, the transport bar, the work area and the status
line. The work area is the arrange view with the editor and the mixer docked below it,
and the side panel at the right (`daw/gui/app/shell/workspace.h`).

- Docks share the height, and a shortage comes off both. When their smallest heights
  no longer fit, tabs switch between them, and when even one would leave the arrange
  view no room, that becomes a tab too. "workspace keeps open editors accessible at
  laptop and desktop sizes" holds this.
- A dock behind a tab stays open: it keeps its height, its selection and its edits,
  but takes no input and shows no playhead, outline or drag. Opening it, or an item in
  it, brings it to the front (`revealDock`).
- The transport bar can sit below the work area. Moving it changes nothing else.

**The FX, routing, rack and music windows** are `FloatingPanel`s: utility windows of
the main one, with a tree, focus and popups of their own.

- They are made when first opened and kept while hidden. A hidden one draws nothing.
- Escape closes a popup, ends a gesture or takes back a value half typed first, then
  the window. Closing one never quits the app.
- A key they don't use goes to the app's keymap, so shortcuts work in all of them.
- A popup brings its window forward only when another window of this app has the
  keyboard. The app never takes it from another program, and a window that has it
  already is not raised, which would cover a plug-in's editor on macOS. Opening a
  window again on purpose does raise it. "native floating shortcut activates the main
  popup owner" holds this.
- Their places are kept by kind, whichever track they show.

## Transport bar

- The keys, the display and the playrate stay on one line in every design, at every
  width from 480 units up. What else fits joins them: the master's meter, the
  project's name, Render. "transport keeps its controls separate as the window grows
  in every design" holds this.
- Position, time, metre and tempo are one display and are never split. The playrate
  keeps room for four decimals, so nothing moves while it changes.
- **The tempo form** takes 1 to 1000 BPM. Tap takes the mean of the last eight taps;
  a gap of two seconds starts again. It fills the field and changes nothing until Set
  or Enter.
- **The playrate knob** has 1.0 at the top in each of its ranges and is logarithmic on
  both sides, out to the chosen range's ends (`daw/gui/app/transport/playrate_range.h`). The
  MIDI action uses the same travel, with the middle of a controller exactly 1.0.
  Changing the range changes no rate: the knob stops at its end and the number stays
  true.
- **The metronome's button** turns the click on and off; its right click opens the click's
  level, -60 to +6 dB. The level is a preference and holds for every project.
- With an envelope on the playrate, the knob shows the rate that is heard while the song
  plays, not the curve's value, which can already be ahead. While it stands, the knob
  shows the curve's value at the playhead.
- **External sync** shows EXT over the tempo that is heard, for MIDI clock the
  master's: green while locked, the accent while it looks for the signal, red without
  one. The bar goes on refreshing while stopped, since the master changes then too. Its menu and dialog are
  under [timecode and sync](gui-dialogs.md#timecode-and-sync).
- **The device's rate and buffer** are at the right of the menu row, and before them
  what went wrong since the engine started (`engineReadout`): "Audio stopped",
  dropouts, render gaps, processing errors. A count of none is not shown. A click
  opens the audio device.

## Status line

It shows how many tracks there are (channels and busses; a master is not counted),
how many scenes, the version, and then one of these, the first that applies:

1. The name of the control under the pointer with every key of its action, "Transport:
   go to start (Home, W)". Names and keys only, never instructions.
2. "Preparing audio…", or why that failed.
3. The last note: what an edit did, or why it was refused.
4. The save that goes on in the background, "Saving Song.json… 42%".

- A note that arrives while the pointer rests on a control is shown at once, and stays
  until the pointer moves to another.
- A note goes after 8 seconds (`StatusNote::kLife`) or when another project opens. One
  said while that project opens stays.
- **A refusal is said once**, begins with what was asked for ("Tempo: …") and has the
  interface's words. Its code, path and hint go to the log. When a step of an edit is
  refused, the whole edit is rolled back and said once. `Notices` and `UiCommands` do
  this; `daw/gui/tests/test_ui_commands.cpp` holds it.
- **What runs in the background** says how far it is while there is nothing newer to say,
  and has a Cancel button (`AudioEdit::underway`). Several may run at once.
- **A recording that failed** is said first, then each warning of what it committed,
  once, whoever ended it (`recordingNote`). "the status line shows a recording's
  warnings, whoever stopped it" and "recording writer errors stay visible while healthy
  targets continue" hold this.

## Actions and keys

An action is a command with arguments, or something only the interface does (`ui.*`).
Each exposed command of the registry becomes one, so what an agent can do is in the
actions list too. `$selection…` in an argument is what is selected when the action
runs. An action that still needs a value asks for it in the same form, wherever it was
run from.

Every action is there before the window is built, and nothing leaves a key out because
its action is missing: that is a mistake in the app, and a test of the whole window
looks for it. Only the ids in a user's own menu file are skipped when unknown.

- **All keys belong to actions**, so they can be seen and changed in the list. A
  panel keeps only the keys of a gesture or a focused control: Escape ends a drag,
  Enter confirms, arrows move in a list.
- **A key acts on what is under the pointer** (`gui::keySections`). It is looked up in
  the section of the panel there (MIDI editor, mixer, FX window), or of the one with
  the focus when the pointer is elsewhere, then in `arrange` and last in `global`. In a
  text field, `text` comes first and plain keys type.
- **Space plays, also after a click on a button.** Buttons and tabs take Enter only, and
  a rename that ends gives the keys back. A list of choices that has the focus may take
  Space.
- A new key goes to `global`. An `arrange` binding of the same keys gives way, since
  it would be found first, and the list says which action had them.
- Ctrl in a keymap means Cmd on macOS, and labels say so. `Super` is the other of the
  two there.
- The defaults follow common habits of other programs. No file of another program is
  copied.

**MIDI controls** bind an action to a note, controller, program change or encoder
([ADR-0027](../decisions/0027-midi-learn.md)).

- A press runs the action once. Only the actions named "(MIDI CC)" follow a value, one
  undo step per movement. Learning a knob for any other says that its position is not
  passed on, and names the action that would.
- One control drives one action. Learning it for another moves it.
- With soft takeover a knob moves a value once it has reached it, for each track or
  parameter apart. The two "last touched" actions always use it, since the knob rarely
  stands where the parameter does. An encoder moves at once.
- One learn dialog is open in the whole app, and nothing learned moves while it is.

**Menus and toolbar** list actions, and are changed from the actions list or by a
right-click on a button (`daw/gui/app/shell/chrome.h`).

- The file says which defaults it has seen. A default that is new since then appears
  in its place; one the user removed stays away.
- Loading maps or drops what older versions listed. A toolbar that still is an older
  default becomes today's; one that was changed keeps what it has.
- The Item menu is built when it opens, the same entries as a right-click on an item;
  actions the user added to it follow.
- An entry that does not apply is grey, and one that is on is ticked. Both are asked
  when the menu opens.
- **What is grey in a menu runs by its key all the same, and says what it needs**:
  "select items first", "no automation points are copied". In the lanes, the launcher and
  the piano roll no key does nothing in silence ("the arrange view's commands say what
  they need where nothing is selected or copied").
- Menus and tools that do not fit move to **…**. What is wrong with the audio keeps
  its room before the device's format does.

**The mouse map** says what a drag, a click and the wheel do with each combination of
modifiers, by place. A view asks it for a behaviour and never tests a modifier itself.
Where the wheel zooms is no entry: it goes with the
[follow mode](gui-arrange.md#time-zoom-and-follow).

## Designs and colour

[ADR-0158](../decisions/0158-workspace-designs.md) describes the four designs. A
design changes colours, type and the drawing of controls, never where something is.
It is one choice for every project and window, and switches them all in place: "a
populated session switches designs without reopening the workspace". Plug-in editors
keep their own look; a rack module's display is drawn in the design's colours.

- Widgets read named tokens (`daw/gui/ui/include/supple/ui/theme.h`) and no colours
  of their own.
- `appearance.json` holds the design and the transport bar's place, apart: one that
  cannot be used does not reset the other. `--theme` is for one run and is not saved,
  and an offscreen run saves nothing.
- **A track's colour is the user's**, for finding things: a stripe on the row, a bar
  on the strip, its items. A new channel or buss gets the colour that the fewest have
  (`track.add`), whoever adds it. Choosing one colours every selected track when the
  track is among them.
- **A strip's type is a line mark** and no colour, except in the routing matrix.
- **Cables and jacks** have a colour for each kind of signal (`signal-*`), none of them
  a colour that means a state.
- Recording and overload keep their own warning colours in every design. The keyboard
  focus is visible on a lit control too.

The pictures of the README and the manual are made by `tools/gui/mockups.py`, which
builds a project over MCP and runs the app offscreen in a profile of its own.

## Starting, and the command line

`daw/gui/app/shell/options.cpp` has the options.

- **An interactive run** has a window and no count of frames. Only it starts the saved
  audio device, asks about unsaved work, and opens dialogs unasked. An offscreen run
  neither reads nor writes the user's preferences, and `--workdir` keeps what the
  engine writes inside one folder.
- **The launch folder means nothing.** Finder starts apps in `/`, and launchers in
  someone's home. Without a project, relative paths start at the user's data folder.
  `gui.launch-dir` holds this.
- A project named on the command line that cannot be opened is an error in a counted or
  offscreen run. Otherwise the app starts with an empty project and says what
  happened. That project is opened before there is a window to ask in, so no
  [safe-load question](gui-dialogs.md#before-a-project-loads) comes first.
- Unsaved work of earlier runs is offered once the project is there, then each
  `--action` runs in order. One that fails ends the run with an error.
- `SIGTERM`, `--frames` and closing the window all end in the same way: the interface
  file is flushed and the last picture written. Only a person at the window is asked
  first.

`--bench` prints one line of JSON (`supple.gui-bench/1.1`): time per frame, tasks over
2 ms, idle CPU with `--idle`, and the time from the start of the process to the first
frame. `--script` moves the view on every frame.

## Tests

- **Tests press what a user presses.** `gui-app.tests` finds a node by its id, clicks
  or types, and checks the session that results. Each of its files is a CTest entry of
  its own.
- **They wait for nothing by the clock.** A test hands the loop its times, and the
  engine runs with dummy audio or none.
- **Pictures** are compared on Linux with Mesa's software renderer, on one thread and
  without a shader cache, so that they do not depend on the graphics driver and
  ThreadSanitizer sees no driver threads. `daw/gui/CMakeLists.txt` sets this for each
  test. The other platforms draw and check size and content.
- `asan` runs with leak checks off where a test opens GL: a driver keeps what it
  allocated. `tools/ci/tsan-gui.supp` names the one library whose locks are reported
  and are not ours. `rtsan` builds no interface, which has nothing on the audio path.
- Building a test target builds what its tests load: the skill, the MCP helper, the
  bridge, and the few stock plug-ins they name.
- A plug-in's editor inside a real window is checked by the
  [editor probes](../../plugins/README.md#editor-probes), only where
  `SUPPLE_EDITOR_PROBE_TEST=1` allows a window on the screen.

## On each platform

- SDL draws on X11, Cocoa or Windows. X11 also under Wayland, because the editors of
  plug-ins are X11 windows inside ours. Offscreen is EGL on Linux and a hidden window
  elsewhere.
- Layout is in design units; the display's density and scale give the size in pixels
  and map the pointer, dropped files and the text cursor back. A picture has pixels.
- A snapshot is opaque: blending leaves holes in the framebuffer's alpha that no
  screen shows. A floating window that is open is written beside it, `out.fx.png`.
- Rectangles drawn in bulk end on whole pixels on macOS, whose software renderer
  covers half of one differently when a part is redrawn.
- Folders come from `supple::paths`; fonts, the skill and plug-ins are found as in
  [distribution](distribution.md#where-the-app-finds-its-parts).
- Quit, Cmd+Q, the window's close button and the system's own request are all
  `ui.quit`.
