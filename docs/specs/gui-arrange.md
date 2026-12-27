# Arrange view, clip launcher and mixer

What these views promise and what keeps them right: `daw/gui/views/` and the
mixer and routing windows in `daw/gui/app/`. What each gesture does for a
musician is in the manual ([items](../guides/manual.md#editing-items),
[clips](../guides/manual.md#clip-launcher), [mixing](../guides/manual.md#mixing),
[routing](../guides/manual.md#routing), [automation](../guides/manual.md#automation)).
The toolkit, threads, keys and saved interface state are in [gui](gui.md), the
other editors in [gui-editors](gui-editors.md).

"Clip launcher" is said in full in documents and interface text. "The launcher"
alone is the process that starts the app ([ADR-0083](../decisions/0083-crash-reports.md)).

## The views know the model, not the engine

`daw/gui/views/` draws a `model::Session` and sends commands. It links neither
the engine nor the app. What it needs from them comes through callbacks
(`TcpCallbacks`, `RulerCallbacks`, `LauncherCallbacks`, the hooks of
`ItemGestures`), and what only the engine knows is handed to it each pass: the
playhead, what each track plays, modulation offsets, launches that would be
refused. An unset callback turns its feature off; nothing depends on it being
set.

`ArrangeView::show` takes a session with the changes that led to it.

- Only what changed is laid out and drawn. Sessions share structure, so two
  versions of an object are the same when they are the same pointer; the change
  list is a hint, and a wrong or missing one costs time, never correctness.
  "unrelated FX edits in 200 tracks and 2000 items have bounded invalidation"
  holds this.
- A session of another project generation is never compared with the one shown.
  Ids and versions restart in each project, so equal numbers mean nothing.

## One row model

`TrackLayout` decides the rows: which tracks are visible, their order, depth,
heights and automation lanes. The track panel, the clip launcher and the lanes
all draw its rows, so they line up at every scroll and height ("the TCP column
and the lanes stay aligned through scroll and height changes"). A view never
works out a row's place itself.

- **Order.** Every list of strips uses `views::stripOrder`: the panel, the
  mixer, the routing matrix, the FX window's switcher and the follower menu.
- **A lane is a row, not a track.** Ask `TrackRow::lane()`. A lane has a target
  and perhaps an envelope: a modulated parameter has a lane without one. A lane
  never takes an item, and anything that maps rows to tracks skips it.
- **A master has a row only when it is armed or holds items**
  ([ADR-0056](../decisions/0056-master-hardware-outputs.md)). It takes audio items only. Its header has the lane mute, which
  silences its items and not the master.
- **Heights** are interface state: no command, no undo step. They stay between 24
  units, which still shows a whole name line, and 400, whatever the saved file
  says. A change over the panel or lanes adds the same amount to every row, so
  mixed heights keep their differences.
- **A closed folder hides its tracks and their lanes** in both views, and what is
  hidden is dropped from the selection, so Delete never removes what cannot be
  seen.

A track is called by `model::trackLabel` everywhere, and any other object by
`views::objectName`. Nobody is ever shown an id.

## Selection

All windows share one `views::Selection`: tracks, items, clips, and which of them
was selected or pressed last (`Focus`). The app owns it, the arrange view and the
mixer work on it directly, and a window that shows it compares `revision()` each
pass.

- **Delete, duplicate and the clipboard keys take what was pressed last.** Pressing an item,
  a clip, a track or an automation lane moves the focus there, also when it was
  selected already. Pressing an empty launcher cell gives the keys to the
  launcher with nothing in it, so Delete then removes nothing and says so.
- Selecting an item takes along the items grouped with it; selecting a track
  takes along the tracks whose group links selection.
- A press on one of several selected things keeps them all, since it may drag
  them. A release without a drag then selects that track or item alone; clips stay
  selected.
- The launcher keeps the keys when its last selected clip is deleted or taken back,
  until something else is pressed. Empty lanes count: a paste after a press there
  goes to the timeline.
- What is gone or hidden leaves the selection. Undo brings objects back, not
  their selection. Another project starts with nothing selected.
- **Automation points** are selected by position and value, not by index. Points
  that an edit elsewhere removed simply leave the selection. Those a rectangle
  took together with items go where the items go. Copied from one lane, they are pasted
  into the lane that was pressed last, and without one that is asked for. Those of several
  lanes go back into theirs.
- **What a track's automation plays over an item goes along** with it
  ([env.move](automation.md#going-along-with-items)), and so for each item that
  an edit group takes along, unless Item > Automation follows items is off
  (`ItemGestures::automationFollows`, a preference). A delete leaves it.

A strip control used on a selected track acts on every selected track
(`gui::SelectionEdit`), in both views. Switches set the same value; faders and
pans move each track by the same amount from where it began. On a track outside
the selection it acts on that track alone.

## Gestures

These hold for every drag in the arrange view, the launcher, the mixer and the
[editors](gui-editors.md). In the lanes each kind of drag is a class of its own, a
`DragTool` (`daw/gui/views/src/drag_tool.h`).

- **A drag previews locally and commits once, on release**, as one command or one
  transaction, so it is one undo step. Continuous controls (a fader, a pan, a
  knob) are the exception: they send edits while they move, and the bus joins
  those that carry the same gesture name.
- **What is in hand stays under the pointer.** A press is held as a time and a
  place in the rows, not as a point on the screen, so scrolling, zooming or
  playing on under a drag changes nothing about where it lands ("the view may
  scroll, zoom or play on under a drag"). The view does not follow the playhead
  while something is in hand.
- **It moves by the pointer's travel** from the press, not to the pointer, so a
  press off the centre of a point or a fader moves nothing.
- **Escape, a lost capture and the press of another mouse button cancel**, and
  nothing is sent.
- **A gesture commits only against what it started from.** If the project changed,
  or the points, stretch markers or automation item in hand did, the drag is
  dropped and the status line says so. It is not rebased onto the new state.
- **A pooled row pins its track.** Panel rows are reused as the view scrolls. One
  whose fader, height or name is in hand goes along with its track when that moves
  to another place. A row that is bound to another track first ends them.
- **A refusal reaches the status line** in the interface's words. Nothing changes
  and no dialog opens.

**Edge scroll.** A drag held at an edge of the lanes, the ruler, the piano roll,
the mixer's strips or the rack space scrolls that view, and what is in hand
follows. Speed and zone are one piece of code
(`daw/gui/ui/include/supple/ui/edge_scroll.h`). Each view is given the time of the
app's pass, with no default, so a test steps it by its own clock and a stalled
frame is a short step. Trims, fades and point drags do not leave their row.

## Time, zoom and follow

- The view follows the playhead by page (the default), smoothly or not at all.
  Smooth following moves the picture in whole device pixels, so waveforms and
  text do not shimmer.
- Zoom holds the playhead still while the view follows it, else the pointer. The
  start of the timeline stops the view; zooming back in returns the anchor to
  where the run of steps found it.
- Which bars the ruler labels depends on the zoom and not on where the view
  starts, so labels do not change while scrolling.
- What the wheel does over the panel, the lanes and the ruler, and what every
  modifier does on a press, comes from the [mouse map](gui.md#actions-and-keys).
  Code asks it for a behaviour and never tests a modifier itself.

## Track panel

- **A cell is a control's place.** A buss has no arm, monitor or input. Those
  places stay empty, so mute and solo are in one column down the whole panel.
- **A strip's type is a mark, not a colour**: none on a channel, joining lines on a
  buss, the same ending at a bar on a master.
- "fx" and "out" show state (plug-ins present, one disabled, one modulated)
  without a count or a text.
- "out" dragged onto a strip makes one send. A strip the track already sends to is
  no target, since the matrix shows one send for each pair.
- **Moving tracks** never changes where they are routed. Siblings reorder by drag;
  the menus move tracks into and out of busses, carrying nested tracks once, and
  refuse the whole move when the main output would duplicate an existing send.
- A right-click on a control opens its parameter menu
  (`daw/gui/app/plugins/param_menu.h`), the same in the panel and the mixer: MIDI learn,
  Modulate, its lane, its reset. The rest of the strip has the track menu.
- Every bar of a split pan sets its own field and records its own envelope. Pan
  modes and laws are copied to a selection as they are; positions move by the same
  amount.

**Show lane** and **Hide lane** act on whatever holds the lane, the envelope or
the modulation routes, in one undo step (`gui::setLaneShown`). A parameter with
neither gets an envelope with one point at its value now, so the lane starts flat,
nothing changes in the sound, and the control goes on setting it.

**A fader, pan or mute that a [drawn curve](automation.md#envelopes) plays shows the
curve** at the playhead, in both views and in the routing window
(`gui::LiveAutomation`), and a drag starts there.

## Ruler

The ruler's rows, the header beside it and the lanes' top all read
`views::RulerRows`, so showing the chord row moves everything in one place.

- The bars row holds the loop range and the time row the punch range. An edge
  dragged onto the other removes the range.
- Tempo points, meter changes, keys, chords, regions and markers are edited by
  command, one undo step each. An edit to one tempo point keeps the others and
  their ramps. The first tempo point and the meter of bar 1 do not move.
- One menu serves every row below the time row: first what the pointer is on, then
  what can start at that beat. It is the same whether the chord row is shown or
  not.
- A field that is refused stays open with its text and says why.
- **Chords** hold to the next chord, and the last one to the end of the project. A
  symbol, key or scale this build cannot read is shown with a "?" and kept as it
  is.
- A key or chord edit made here says in the status line which following items now
  sound otherwise (`views::contextFollowNotice`). One that moves nothing says
  nothing, and an agent's edit only redraws.

## Items

**Bodies.** `views::drawAudioBody`, `drawMidiBody` and `drawSoundingBody`
(`daw/gui/views/include/supple/views/item_body.h`) draw a take's content in a box
from the take and a content window. They do not know items, so the lanes, the
launcher's cells and the audio clip's editor show a take the same way.

- Offset, rate, loop passes, stretch markers, fades and curves are the engine's
  own evaluators, so the picture is what plays.
- A following take draws its notes where they sound (`model::soundingNotes`), not
  as written, and carries an arrow with its key. Other takes draw as written.
- An item or a clip whose audio file is missing is drawn as a muted one with
  "missing" in it, whatever peaks the cache still has of the file. Whether it is
  there is looked up once for each version of the project, not at every repaint.
- The number of loop passes and notes drawn is bounded, whatever the item's
  length.
- Text on an item keeps a contrast of 4.5:1 on its surface in every design and
  track colour; content keeps 3:1, or 2:1 when muted.
- The selection, ghosts and the playhead are on the overlay, so none of them
  repaints a lane.

**Editing.**

- A trim moves the same edge of every selected item by the same beats and stops
  where one of them would pass the start or the minimum length. Every take's
  offset moves by its own play rate. Extending past a take's material leaves
  silence there.
- A move, copy, paste or trim that makes audio items overlap crossfades both, and an
  edit that parts them, or removes one, takes the crossfade back, in the same undo
  step. A fade is a crossfade's when it is exactly as long as the overlap it lies in,
  and follows it. Every other was set by hand and stays, also at zero. Only an overlap
  that becomes shorter than the fade in it takes the fade along.
- A paste keeps the copied items' distances in time and in rows, skips lanes, and
  says how many items found no track. Copying pins the version, so what was copied
  can be pasted after it is changed or undone.
- Items have two menus without a shared entry: the right-click menu, for the item
  and the take under the pointer, and the menu bar's Item menu, for the selection.
  What does not apply is greyed, not hidden, except the entries about takes.
- A frozen track's items can be selected, and nothing else.

**Takes.** An item shows its takes as lanes when the row is tall enough, or for as
many as there are with Show all takes. An edit that acts on "the take" means the
one under the pointer in the right-click menu, and the heard one everywhere else.

### Waveforms

`PeakService` (`daw/gui/peaks/`) builds one pyramid of minima and maxima for each
media file on its own worker, and keeps it in the user's cache by content, never in
the project. The view draws the coarsest level that still has a value for every
pixel. An item without peaks yet draws a placeholder; editing never waits.

A file that is about to be removed or replaced must be let go first:
`holdUnder` stops the worker between two chunks, and the owner is told when the
hold ends. Windows cannot delete an open file, so the first save of a project,
which moves its recordings, depends on this.

### Comping

Every comp gesture is one `take.comp`, the command an agent uses, so both make the
same pieces ([session-model](session-model.md)).

- **No gesture sends a crossfade except the crossfade handle** and the
  inspector's field. `take.comp` without one leaves every seam it does not touch
  as it is, also one an agent set by hand. A crossfade sent rebuilds every seam of
  the comp.
- **A click on a lane** of a comp replaces that piece through `take.comp`, not
  `take.activate`, which would keep the old seam fades and could sum a source with
  itself. On an item that is no comp it is `take.activate`.
- **A seam** is drawn only where the take changes. It takes the press in place of
  the edges beside it, since trimming a piece would break the comp. A drag moves
  the shared edge and stops short of the seams beside it.
- **On a track grouped for edits** every member is comped with the same spans. A
  member that cannot follow refuses the whole gesture, and the message names it and
  offers Alt, which comps this track alone (`views::compRefusal`). A member whose
  comp differs from the group's draws its seams broken. A member with only one take
  over the stretch is passed over.
- **A looped item** cannot be comped. A swipe there splits it and switches the
  middle, with hard cuts, and its pieces trim and fade as any item's.
- Warnings are a note in the status line, never text on the lanes.

### Stretch markers

An audio item draws detected hits as faint ticks and its stretch markers as
handles ([playrate](playrate.md)). Dragging a hit makes a marker, dragging a marker moves it in
the item, and the place in the source stays. In a loop both show in every pass
that is wide enough, and any of them can be dragged. Markers of a take's bundle move
together. Quantize and Slice detect hits first when there are none; that is a second
undo step, and a change of the items meanwhile cancels the edit.

## Automation lanes

A target has a lane while its envelope is visible or one of its modulation routes
asks for one ("modulated targets have lanes keyed by target, with or without an
envelope"). It has one lane, however many routes and envelopes reach it, and its
row is under the strip that owns it: the track of an effect, a take's item or a
rack, the strip a send leaves. The lane follows when that owner moves.

- **The curve is what plays.** Mixer lanes are drawn in elapsed project time
  between anchors, and plug-in lanes interpolate in the plug-in's own domain
  ([ADR-0010](../decisions/0010-semantic-parameters.md)), from the engine's evaluator. Only visible time is sampled; loops are
  not expanded.
- **A lane's scale** comes from the parameter's description
  (`gui::PluginScales`), also for a plug-in that lists its parameters by number. A
  parameter without a description has no lane.
- **Without points** a lane draws the value its control has.
- **Titles that would be the same say what tells them apart**: the effect's place
  in its chain, or the take and its item.
- **A take effect's lane** is dimmed where its take does not play. Its points can
  be edited there; the engine plays none of them.
- **The modulation band** shows what the enabled routes can reach around the
  value, mapped as the engine applies the depth. While the engine runs, a stroke
  shows the value it makes now, and only modulated lanes redraw.
- An envelope's drag is one `env.points.set` for each envelope and one undo step.
  The point in hand alone stops at its neighbours. A point added to a switch's lane
  holds until the next (`square`).
- Points pasted into another kind of envelope keep their height on the lane.
- An automation item's points cannot be edited while its amplitude is zero: they
  could not be mapped back. The message says to restore the amplitude.

Playrate has a lane on the main master only ([ADR-0045](../decisions/0045-master-playrate.md)), on a logarithmic scale.

## Modulation in the views

A control or lane whose target is modulated shows it the same way everywhere
([ADR-0096](../decisions/0096-modulation.md), `ui::ModulationView`): what the enabled routes can reach, faint, and what
they add now, bright.

- Dragging the bar or ring changes the first enabled route's depth and never the
  value. No modifier is needed.
- **A route that does nothing now draws idle.** Whether it does is the engine's answer
  (`gui::LiveModulation`), and the control's menu says why.
- "~" (`views::kModMark`) marks a plug-in that has a modulated parameter, in its slot,
  its row and its track's "fx". It is faint when every route is off.
- A source is named as the rack window titles it. In a menu of routes no two rows
  read the same.
- **Refusals and warnings about modulation** have the interface's own words
  (`daw/gui/views/include/supple/views/modulation_words.h`), chosen by command, code
  and argument and never the engine's text. `UiCommands` applies them. A test walks
  every command that can answer such a code, and every row of
  [session-model](session-model.md)'s table of edits that can close a loop, so a new
  one fails until it has words.

## Clip launcher

The launcher is a pane between the track panel and the lanes, on the same rows. The
engine's side, what a launch does and when, is [ADR-0097](../decisions/0097-clip-launcher.md). It is shown while the project has scenes, until someone
chooses; the choice is saved with the project's interface state.

- **No click does two things.** ▶ launches and does not select. The body selects
  and does not launch. The square of an empty cell stops the track and does not
  select; the rest of the cell selects and does not stop.
- **The pane shows what is heard**, not what was asked: playing, queued and held
  come from the engine's launch state each pass, and the pane redraws only when it
  changes.
- **What would be refused is dimmed**, clip by clip, as the engine answers it.
  The app asks only when the engine says an answer may have changed, at most once a
  frame, and not while the pane is hidden ("a fader drag asks for the refusals once
  a frame while shown, never hidden"). Refusals that depend on the transport are
  not shown. A press still asks, and says why.
- A cell shows one period of its clip as it is heard: a loop of a part of the
  content shows that part each time it plays, and nothing else. With it come the
  fades a pass reaches, and the clip's key, with an arrow when it follows.

**Between the pane and the timeline.** A clip or scene dragged onto the lanes, or
laid from its menu, is copied there; items dragged into cells make clips and stay.
Several items make one transaction, and one that cannot land refuses them all, with
the cells it would take outlined while held. A drop makes no scenes.

**Files dropped on a free cell are clips**: the first there, the others in the scenes
after it, all in one undo step or none. The parts of a MIDI file are clips of one scene, on
new tracks. A file dropped beside the lanes, on the track panel, goes to the playhead.

- What laying did with keys and chords is said in the status line, clip by clip or
  summed up (`views::followNotice`, "followNotice words key changes…").
- How scenes are laid (following the song, writing their harmony) is one choice for
  each project, shared by the drop, the menu and Lay out scenes….
- Lay out scenes… works out each row's bars from the rows before it until someone
  types one.

**The clip clipboard** holds ids, and
[follows its clips](gui.md#observing-the-model) to the ids that a merge gives them. A
cut clip stays until the paste moves it, since it has nowhere to wait. A paste keeps
the layout or refuses whole. Another project empties it.

### Capture

`CaptureControl` (`daw/gui/app/arrange/launch_capture.h`) drives `launch.capture` and
`launch.commit` as recording is driven: armed while lit, committed when the
transport stops, one undo step. The engine keeps the performance; the pane asks it
and holds no copy.

- **The cell follows the engine's capture, whoever armed it.** A click ends and
  commits an agent's. At a stop only a capture armed here is committed.
- Turned off while playing, it ends on the launch quantize boundary. A second click
  ends it at once.
- **A performance is never lost by a click.** A refused commit keeps the take and
  arms nothing, since arming would replace it. The cell shows an outlined dot and
  says what is kept and why; the next click tries again. Only a further click after
  a second refusal drops it, and says so first.
- A take that an engine stop or a device restart ended is committed by the next
  pass, and nothing arms after it.
- A take whose commit was undone is declined: not committed again, not shown kept.
  Redo still restores it until a new capture hears a frame.
- After a commit made while stopped, every track returns to the arrangement, so
  play plays what was just committed.
- Quit, New and Open commit a kept take before they ask about unsaved work.

## Mixer

The strips are the track panel's rows, with the masters pinned at the right, and
their controls have the panel's names and rules.

- **Every strip has the same rows at the same heights**, whatever its type, so
  faders and meters line up. The plug-in list is the one part that follows the
  panel's height. A control a type does not have leaves its place empty.
- **An edit does not rebuild the strips.** They are built again when the project,
  its strips, chains, sends, racks or groups change; otherwise the controls are
  updated in place, and not while they are being dragged. A control that was
  touched is always read again, so a refused or undone value goes back at once.
- A plug-in list keeps its scroll position over a rebuild; another project starts
  at the top.
- A strip that leaves the project while something is dragged over it is no longer
  a target.
- The masters do not scroll. A strip held over them scrolls the others on; a plug-in
  or a send held there can be dropped, and scrolls nothing.
- **Racks** that feed a channel, and racks on it that hold a Mod Out, each have a
  line above its plug-ins that opens the rack.
- **Meters** read the engine's telemetry and repaint only themselves. A bar's
  colour belongs to the level, so a loud bar shows them all. The highest peak stays
  until a click clears it. Hidden meters are not updated, and showing them again
  starts afresh.
- Console summing is the project's choice ([ADR-0019](../decisions/0019-console9-strips.md)), set by the two menus in the
  header.

### Groups and VCAs

A group links attributes of its tracks and may have a VCA strip ([session-model](session-model.md)).

- Linked faders and pans keep their offsets, also of tracks that are not selected.
  A track in several groups moves once for each gesture. Alt at the press moves one
  track alone.
- A reset sets the first selected member of each group and moves the rest with it.
- Suspending a group turns its links off, and leaves its VCA in the sound.
- A VCA strip has a fader, mute, solo and lanes, and no audio. Members' faders show
  their own level.
- Edit links reach items with the same start, end and lane on the other tracks.
  Edits to a take's content stay where they are made.

### Frozen channels

Freeze is a background job ([ADR-0054](../decisions/0054-freeze.md)). A frozen channel keeps its fader, pan, mute,
solo and sends; its plug-ins, polarity, mono, arm and monitor are off, and its
items cannot be edited. Its racks run on for their sends but are locked, so the
windows of their plug-ins close too. The engine enforces this, so an agent meets
the same refusals. The interface shows a refusal to start, no progress and no later
failure.

## Routing matrix

One window with four grids: audio, MIDI, hardware MIDI and hardware audio. The
engine's `route.matrix` says which cells may hold a route and why not; the window
shows its rules and adds none. A cell that cannot be used says why in the status
line while the pointer is on it.

- **The selection is by source and destination**, so it survives a reload. The
  controls act on every selected send, in one undo step.
- A double click adds a send and never removes one.
- Removing part of what is one assignment refuses and says what to select: a wildcard
  MIDI input, or one side of a stereo pair.
- A channel has one input of any kind. Choosing another replaces it, and the status
  line names what was replaced.
- **A rack's Out** sends to busses and masters only, with a level and a mute, and
  follows its home channel's mute and solo.
- **Splitting a pair** into left and right is a way of looking at it. It is saved
  with the project's interface state and changes no assignment.
- An assignment the grid cannot draw in full, such as a recording input wider than
  two channels, is shown whole and never narrowed by a click.
- Several cells are checked against the map they would make together, so two sides
  can swap in one edit. One cell that cannot be part of it refuses them all.
- A device or port that is missing stays visible with its stored routes.
- The output that carries timecode is marked, and an output that sends clock has a
  clock before its name ([sync](sync.md)).
