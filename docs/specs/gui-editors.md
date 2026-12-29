# Editors: effects, MIDI, music code, racks

What the FX window, the MIDI editor, the music code editor and the rack window
promise, and what keeps them right. Their code is in `daw/gui/app/`: `plugins/`,
`midi/`, `music/` and `rack/`. What a musician does with them is in the manual
([plug-ins](../guides/manual.md#plug-ins),
[MIDI](../guides/manual.md#midi-editor), [music code](../guides/manual.md#music-code),
[racks](../guides/manual.md#racks)). Dragging, edge scroll, selection and what the
wheel does are as in the [arrange view](gui-arrange.md#gestures).

## What every editor keeps

- **An editor shows the model and holds no copy of it.** What it reads again after
  each edit is cheap: it compares versions and rebuilds only what changed.
- **It belongs to one project.** When another opens, menus, prompts, drags and
  pending answers are dropped before the new project is read, even where its ids
  and versions are the same numbers.
- **It acts on what it showed.** An edit that was prepared on one version and is sent
  on another is refused or checked again, never applied to something else.
- **Commands go through `UiCommands`** (`daw/gui/app/shell/ui_commands.h`), so a refusal
  has the interface's words and the log has the code. A window with a status line of
  its own gives its `UiCommands` its own `Notices`.
- **A job can finish after its window is closed.** Its answer goes to whatever asked
  only if that is still there and still asks for it. A write that has begun
  completes and counts as unsaved work on quit.
- **A native file dialog** checks that its owner is alive, before it posts its
  answer and again on the interface thread.
- Each floating window closes by its button, the window manager or an Escape that
  nothing inside it took, without quitting the app.

## FX window

One window shows one chain: a track's (inputs, then the main chain) or a take's.
Opening another chain switches it in place. Take effects are in clip time in a
launcher clip and on the timeline in an item.

- **The browser asks no questions.** From a strip's "+" it adds to that strip,
  from the action to every selected track. Both browsers read the favourites file
  before they change it, so two open at once keep each other's changes. A file that
  cannot be read is kept as a copy, and the browser says so.
- **Find a sound by name.** Both browsers search name, id, vendor and the stock
  family shown in the row. A match at the start of a word in the plug-in's
  description or features comes after these hits. For example, “oboe” finds
  Zephyr and “deesser” finds Scree. Each group sorts by favourite, then
  exact name, id or family, then stock before other plug-ins. Searching for
  “piano” puts Linden before the “electric piano” family in an unstarred list.
- **When an effect holds another plug-in** (a replacement, an undo), what belonged to
  the old one ends: parameter drags, typed values, menus and preset prompts. The wet
  level is the effect's, so its drag goes on. Ranges and names are read again, even
  for keys spelled the same.
- **The parameter panel is made from the plug-in's own description**, the one an
  agent reads, so both see the same names and units. A plain CLAP or VST3 parameter
  can be edited here only when it can be modulated.
- Rows, menus and learn dialogs name a parameter as the plug-in does.
- **MIDI learn** is one session in the whole app. Opening a second dialog closes the
  first, nothing learned moves while one is open, and an old dialog that is destroyed
  late cannot stop the new one. "When focused" means the FX window or the plug-in's
  editor has the keyboard.
- **A row's wet level and Bypass, and the parameter panel, show what plays**: the curve's value while a drawn one plays
  them (`gui::LiveCurves`), as the mixer's faders do. A control in the hand shows what the hand does until it is let go,
  and a value half typed stays. The right-click menu of a wet level and a Bypass has MIDI learn and the lane. The row of
  an instrument that no sound goes into has no wet level, since there is nothing to mix with.
- **A failed plug-in** says so in its row, with Restart and, when its process left
  a report, Show report. A disabled one is marked and has Enable. The mixer and the
  rack window mark both the same way (`gui::FxAttention`). One that is both counts as
  disabled, since its old failure is still reported.
- A row says where its plug-in runs, also when the preference decided it ([ADR-0081](../decisions/0081-waiting-for-bridged-plugins.md)).
  A click offers the other places, on a failed one too. Without an installed bridge those that need it are off.
  The same menu oversamples the plug-in, lets it rest in silence and runs it in parallel with the one above.
- A row also says when a surround plug-in has channels that nothing is connected to, those of its key only while
  something keys it. "All 6 channels" in its pins menu connects them, and gives the strip the channels for it, in one
  undo step. On a take or an input, which have the channels they have, it can be "The take's 4 channels", and a stereo
  one has no menu. A key wider than a pair can be given as many channels in a row there ("Key 7–12").
- **The presets menu** of a plug-in of another maker shows the plug-in's own presets too, by group, with a field
  that filters them. It opens with what the last search found and searches again meanwhile; a line under the list
  says so, or why the plug-in could not be asked.
- **Racks that feed a channel** come first in its chain as devices, with the Macro
  knobs that are cabled, named after what they drive. A Macro without a cable is left
  out; the window does not guess at other controls. The knobs follow the module's
  telemetry, so automation moves them.

### Plug-in editors

`gui::PluginWindows` owns the windows of plug-ins' own editors ([ADR-0005](../decisions/0005-gui-and-windowing.md)). A local
editor is a child of our window. A bridged one is too, except on macOS, where the
bridge owns the window and reports what happens to it.

- Each effect's editor opens where it was, at its size when it can be resized. A
  place that is on no display any more is not used.
- **Units.** Positions are saved in design units. Editor sizes are pixels on Windows
  and X11 and points on macOS. A window moved to a display with another scale tells
  the plug-in and takes the size it answers; this is not a resize by the user, so
  the editor keeps its logical size.
- Showing and hiding keep the editor and its timers. Close wins over both.
- **Keys the plug-in doesn't use are the app's**, but only the global shortcuts (`Space`,
  undo, save): `Delete` over a plug-in must not take the items selected behind it.
  They are the keys that come to our window itself, because no view in it took them,
  and those an editor [hands over](editor-keys-extension.md), as every stock one does.
  They run on the next pass of the frame loop, since a shortcut may close the window.
- When its window loses the keyboard or closes, a state the plug-in changed without
  saying so becomes an undo step ([session plug-ins](session-plugins.md)).
- On macOS a bridge's window is ordered just above ours when it opens and when our
  main window is activated, without taking the keyboard. Its focus does not count
  for MIDI learn, and such a step is made when it closes.
- An editor that needs file-descriptor service cannot stay open without it, and the
  failure is said. Watches are suspended before a command can close a descriptor.

## MIDI editor

One panel with four views of a take's notes: the roll, the lanes under it, the
notation and the event list. It opens items and launcher clips. Every edit is one
`midi.edit` or `midi.write`, one undo step, and pooled takes say that they are
shared.

### What the roll shows

- **The axis is item beats.** A looped item draws its content in the bars where it
  plays, also when it starts whole loops into its source. `midi.get` counts without
  that wrap, so the roll adds the difference to what it reads and subtracts it from
  what it writes ("a looped item's roll wraps start_offset"). The event list shows
  the roll's positions.
- **Anchors are exact.** A drag is measured from the model's own timing, not from the
  rounded times of a query, so a snapped drag on a fast take lands on its exact tick.
- **Names agree everywhere.** A note is spelled by the key and chord where it sounds
  first, at the place `midi.get` names it by. The roll, the event list and the
  notation use the same names; the keyboard's C labels do not change.
- Rows outside the key are darker. A note outside the key is outlined and counted in
  the title.
- A clip has no place in the song: its roll starts at beat 0 and reads the clip's
  own key and chords, never the project's. Its bars are the song's from bar 1.

**The selection stays** through any edit that leaves the take and its notes as they
were, also one made elsewhere, and is cleared by any other.

### Following takes

A take that follows the song sounds elsewhere than it is written ([ADR-0098](../decisions/0098-clip-context.md)). The
roll draws both: by default where the notes sound, with the written pitch in outline,
or the other way round with **Written**.

- Where a note sounds is `model::soundingNotes`, what the engine plays. A place
  without a note yet uses the same rule (`model::placeAt`).
- **Edits act on written notes.** A drag previews where the note will sound. The
  pencil writes the pitch that sounds as the row under it, and writes nothing and
  says so when there is none. When two written pitches sound as one there, the
  status line names both.
- The notation and the event list always show written notes and say so.
- The strip has two chord rows, the song's and the take's. The take's row is edited
  as a clip's.
- When the passes of a loop sound differently, the roll shows one, chosen in the
  header. Edits change every pass.

**The key button** makes drags and arrows move by scale degrees. The preview uses the
function the commit uses, so what is shown is what is written, each note in the key
at its own start. It goes off when the key does.

### A clip's key and chords

They are edited in the strip above its roll, each edit one `clip.set {context}` (or
`take.set {context}` on a following take). The points are printed as a lead sheet
and the engine reads and checks it, so the window has no rules of its own. A looped
clip's context is read through its loop, as the engine reads it, and a point outside
the loop is refused.

### Lanes

The Lanes menu owns every lane: velocity, one controller, finger pressure, one knob's
turns, and a clip's envelopes.

- **A clip's envelopes are edited here** and not on the timeline, because they are in
  clip time. They have the timeline's gestures, menus, modulation band and drawing
  code (`views::EnvPointDrag`), and their own clipboard. A press on a lane gives it
  the keys and clears the note selection, and the reverse.
- **An audio clip** opens in the same panel with its waveform in place of the roll and
  the same lanes in seconds. Its hits and stretch markers are drawn and dragged as
  [an item's](gui-arrange.md#stretch-markers), in every pass of its loop. Snap is to the
  panel's grid of seconds, which follows the zoom, and Alt drags free. An audio item does
  not open: its lanes and markers are on the timeline.
- **Finger pressure** ([ADR-0133](../decisions/0133-playing-a-turn.md)) is addressed by the key in the sequence, so two
  unisons on one channel share it and the lane says so. A stroke stays strictly inside
  its note, since a message on the attack belongs to earlier notes. It is one exact
  curve and one edit.
- **Knob turns** ([ADR-0133](../decisions/0133-playing-a-turn.md)) belong to the note. A gesture owns the selection it
  started with and is cancelled by a change of project, version or selection. One that
  would make two strikes the same warns first. A stored turn whose knob now has
  another name or range is shown inactive, kept and not edited.
- Plain notation cannot write turns, so it is read-only while there are any, and a
  draft in progress stays to be copied.

### Notation

The text beside the roll is what an agent writes. It compiles while typing and is
written after a pause, counted in the time of the app's passes.

A draft never overwrites MIDI that was changed elsewhere after it was loaded: the panel
says so, and Ctrl+Enter applies it on purpose. Whether the MIDI changed is judged on
the default spelling, so a new chord does not hold a draft.

### Hearing

Hear selection and the word popup ([ADR-0133](../decisions/0133-playing-a-turn.md)) play through `midi.preview`, on the
note's own track, and change nothing in the project.

- A sound belongs to who started it. A new choice, a changed selection or closing
  stops that sound only; one started later elsewhere goes on.
- The word popup starts with nothing chosen and edits only on Apply. Any change of the
  song, the selection or the pass makes its proposal invalid.
- A marked passage belongs to the notes it was made for. It stays through pressure
  edits and their undo.

## Music code

`MusicEditor` edits one draft: a [score](music-code.md), or an instrument opened from a
track, a rack or a file. What a musician can do in it is in the
[manual](../guides/manual.md#music-code).

**One draft, outside the widgets.** `music_draft::Draft` (`daw/gui/app/music/music_draft.h`)
holds the text, its material and destination, its undo history and what counts as
unsaved. It knows neither widgets nor the engine, and outlives the window.

- It is pinned to a project, a branch, a destination and a take. Changing the
  selection never moves it. Opening something else offers to keep, move or replace
  it.
- A draft whose destination is gone, or was changed by someone else, is a conflict. It
  stays readable and cannot write until it is reloaded, given another destination or
  copied to a new track.
- Undo is the draft's own: text, controls, material and destination. It never brings
  back an earlier recording, an earlier MIDI part or notes edited in the piano roll,
  and the choices about the performance (Keep, Use code for this lane) are not in it.
  A drag is one step.
- A draft that moves to another project or branch loses references that could mean
  something else there.

**Jobs are apart from what they carry.** `MusicJobs` (`daw/gui/app/music/music_jobs.h`)
stamps each request with the draft's revision. An answer applies only to the
revision it was asked for. Measurements have a slot of their own, so inspecting a
note never takes the audio device from a preview.

- What the window knows about a score comes from its last `music.check`. The window
  never evaluates or parses one.
- Checks, previews and measurements write nothing. Only the buttons that say so
  (write, update, install, draw) change the project, each one undo step.
- **A write takes the draft as it is when it starts,** and finishes when the window is
  closed. Typing can go on; the newer text stays unsaved on the take that was written.
  Writes and installs count as pending work on quit, checks and measurements do not.
- **An answer from elsewhere is a conflict, not an overwrite.** Updating an
  instrument, a take or a drawing sends the hash of what the draft was made from. A
  change to its sound conflicts; a renamed effect or another mix does not, and
  neither does a sound that has returned to what it was.
- Notes edited in the piano roll are kept over a new take when the original can be
  verified. Turning Keep off leaves them on the earlier take.
- The newest audition of the whole program wins. Closing or stopping releases only what
  this window started.
- An error stays visible above hover hints. One that comes after the window closed goes
  to the main window.

**Trying something is not editing it.** A [word](music-code.md#trying-a-word), another
[wave or filter](music-code.md#changing-one-stage), drawn harmonics and other numbers are
heard on one strike. The change is offered for the draft only after it has been heard, and
only while the text, the strike and the settings are those it was heard with. It lands as
one undo step.

- A test key keeps its instrument, word, touch, hold and pressure. They are the
  editor's own and are not saved with the project.
- The signal path shows measured values with their real peak and RMS. It says when
  a sum was clipped or a level corrected for listening.
- A C++ component's source is shown byte for byte and cannot be edited there.
- Numbers in the code can be dragged (Ctrl). The written precision is kept, and text
  that is not a plain decimal is left alone.

**The list pages.** Scores (one control across a song, or scores to update from what they
read) and Project instruments share `MusicSheet` (`daw/gui/app/music/music_sheet.h`): rows to
tick, one check of exactly the ticked rows, one write.

- A selection is never split. A row that fails says why and keeps the write disabled. A
  draft with changes is left out; a clean one follows the update of its take.
- Any change of the project, branch or head makes a check old, and the page asks for a
  fresh one. Including whole recordings must be allowed again after every change of the
  selection.
- Undo of the update is offered only while nothing came after it. The page notices an
  undo made elsewhere; a redo makes it old like any other change.

**From the arrangement.** An item, lane or instrument that a score made is marked `</>`.
Double-clicking opens the code of audio and the piano roll of MIDI. An instrument file
dropped on the main window opens as a new draft and imports nothing.

**Racks.** Add to rack installs a voice as a module and shows it; the module's menu opens
the voice again. A new score can write for a Notes module, on the channel
[`music.write` works out](music-racks.md#write-notes-for-a-rack). A module that was removed
is never replaced by another one.

**Decisions are apart from widgets,** and `gui-music-draft.tests` checks them without a
window: `music_draft`, `music_requests` (the command and arguments of each action) and
`music_view` (what every button, label and status line says). The other `music_*` files
each build one part of the page. A part owns its widgets, drops its pointers when the
panel closes, and reports a choice through a callback; the editor decides whether it
still counts.

## Racks

The rack window draws the racks of [rack](rack.md): their modules, cables and levels.
Each rack is a tab. Its view is saved with the project's interface state; the place of a
module is in the model.

- **Every gesture is a command with one undo step**: moving a selection, a knob's
  drag, a stroke on a display, a pasted group with its cables, a module added at the
  end of a new cable.
- **A module's face comes from its type**, stock, library or project. No name on it
  runs into another or under a control, whatever the layout, down to a size at which
  it is cut. A test holds every stock and host face to this.
- **A module of an unknown type is kept**, with its cables, and says what is missing.
- **Displays** are drawn by the module's own `draw()` with the state its telemetry
  carries. A hook that runs too long stops and says so on the module; the window
  goes on. A module with `pointer()` gets the mouse on its display. The rest of its
  face, the right button and the middle button stay the window's.
- **What moves is telemetry.** Only visible modules are watched, about 30 times a
  second, and a module that two windows show is read once (`racks::Watchers`). A cable
  from a source out of view glows from its block peaks.
- **A knob turns along the travel MIDI learn uses** (`rack::knobPosition`), so a
  controller and the mouse agree. A modulated knob shows the range its cables span
  and the value it has now, and one with a drawn curve the curve's at the playhead,
  from where a drag starts.
- **A plug-in module** shows In 3+ and Out 3+ where its plug-in has channels past the pair, Key L and Key R where it
  can be keyed and Key 3+ where its key is wider, and any of them that a cable is at.
- **A cable on a plug-in module** picks one of its modulatable parameters, by the
  plug-in's semantic key or its number.
- A cable that closes a loop reads the previous frame and is drawn dashed.
- **The clipboard is the engine's**, shared with agents. It holds the modules as they
  were at the copy, with plug-in state and learned controls. A cut deletes only
  after its copy succeeded.
- **Refusals about a knob** are said in the interface's words, from the command, the
  code and the argument (`racks::knobRefusalWords`). A test walks every code the
  commands can answer.
- **Latency** appears only when nonzero: the status bar shows the rack total in samples
  and milliseconds, latent modules show their sample cost (or `PDC off` when ignored),
  `Align` shows the delay applied to each lane, outputs (`Out`, `Note Out`, `Mod Out`)
  show their arrival, and hovering a latent module, `Align` lane or port shows the full
  samples and milliseconds detail.

**Search** in the browser and in the list at the pointer is one function. Exact names
and short keys come first, then prefixes, tags and other words; "LPF" and its like find
the spelled-out name. The browser stays where it was scrolled when the rack changes.

**A patch loaded into an empty rack** uses the rack's own In and Out, so it keeps its
layout and the rack stays connected.

**Source.** A library module's code can be edited, and a mistake is marked on its line.
A stock or project module offers a copy instead.

**With the transport stopped**, a rack that follows the song says to press play. The hint
comes from the module types; a sequencer clocked by a free-running module plays anyway.

### Captures

Capturing a module's notes to a track is a job and one undo step, and keeps a link
([ADR-0156](../decisions/0156-linked-rack-captures.md)). Linked captures lists the links of a rack and compares their stored
fingerprints. It never renders to find out, and nothing refreshes by itself.

- Notes edited by hand are never replaced here. Those links are listed and cannot be
  picked. Overwriting them, or dropping a link, takes the command.
- A refresh sends the state the list showed. A take, a rack or a tempo that changed
  since refuses it before anything renders.
- The status bar follows the job, also when the window was closed meanwhile.
