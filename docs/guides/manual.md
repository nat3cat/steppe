# Steppe manual

This manual covers using Steppe once it is installed ([Installing
Steppe](installing.md)) or built ([Building Steppe](building.md)): starting
the app, audio devices, projects, plugins, and connecting an AI agent.

The workflow follows REAPER's, so most of the arrange view, mixer, FX chains,
routing and actions list will feel familiar from it. The actions list includes
the public commands and GUI actions (`Shift+/` or `Ctrl+Shift+P`,
`Cmd+Shift+P` on macOS).

## Contents

- [Starting Steppe](#starting-steppe)
- [Audio](#audio)
- [Projects](#projects)
- [Tracks and items](#tracks-and-items)
- [Editing items](#editing-items)
- [The song's key and chords](#the-songs-key-and-chords)
- [Music code](#music-code)
- [The MIDI editor](#the-midi-editor)
- [Plugins](#plugins)
- [Mixing](#mixing)
- [Routing](#routing)
- [Automation](#automation)
- [Modulation](#modulation)
- [Timing audio with hits and stretch markers](#timing-audio-with-hits-and-stretch-markers)
- [Racks](#racks)
- [MIDI controllers](#midi-controllers)
- [Sync](#sync)
- [The clip launcher](#the-clip-launcher)
- [Rendering](#rendering)
- [Agents (MCP)](#agents-mcp)

## Starting Steppe

Start Steppe from the application menu, the Start menu or Finder, or from a
terminal:

```sh
steppe                 # a new project
steppe song.json       # open one
steppe --help          # every command-line option
```

Command names follow the product name. In a build tree, the app is
`build/<preset>/daw/gui/steppe`.

A new project opens on an empty timeline. Drop audio or MIDI files onto it
to make a track for each file. The buttons in the centre let you **Add
track**, **Import** files or **Open project**. **Add track** above the track
list also offers a choice of track types. The **Browser** (press **B**) lists
plug-ins, saved FX chains and files to add.

Use the four buttons above the track list to open the **Mixer**, **Racks**,
**Chords** row or **Clips** launcher. They light up when open. On a short
screen the mixer and MIDI editor share the space below the timeline. Choose
**Editor** or **Mixer** to switch between them. When the timeline also needs
that space, **Arrange** takes you back to it. Making the window taller brings
the stacked views back.

Use **View > [Appearance…](#appearance)** to choose a design. In a narrow
window, look under **…** for menus and toolbar actions that no longer fit.
The status bar has shortcuts to the Inspector, Browser, History and zoom.

The last of the transport buttons sets how the view follows the playhead.
Click it to go round the three modes: by page (the default: when the playhead
leaves the view, the view jumps ahead), off (the view stays where you put it),
and smooth (while playing, the view scrolls with the playhead held in the
middle). The button is lit while it is off or smooth. The mode also sets where
the mouse wheel zooms: on the playhead while the view follows it, under the
mouse pointer when following is off. The actions list has the same choices
under "View: … playhead", for binding keys. Each project remembers its mode.

## Audio

Steppe plays through JACK on Linux (PipeWire's JACK support works) and
through the system's audio device on macOS (Core Audio) and Windows (WASAPI
by default, or ASIO).

**Edit > Audio device…** (also a row in **Edit > Preferences…**) chooses the
audio system, the output and input devices, the sample rate and the buffer
size. Steppe remembers the choice and starts with it next time. Each change
restarts the running engine at once. Plugged in a device while the dialog is
open? On macOS and Windows, **Refresh** lists the devices again; audio stops
for a moment while it does, so it is off while you record or while the
launcher's Capture is on or still holds a performance.

**Edit > Preferences…** holds the settings that apply to every project, in
sections: **Audio**, **Recording and import**, **Plug-ins** and **Editing**.
Each takes effect when you change it. The low-level tuning (how many threads
process audio, hybrid CPU scheduling, locking memory, keeping CPUs out of deep
idle) is under **Advanced**: click **Show** beside it. You do not need those to
get started.
Under **Audio processing threads**, **Automatic** adjusts the number of
helpers to the workload. A fixed **Limit** caps each pool. A limit of 1
runs audio processing on one thread per pool.
Under **Hybrid CPU scheduling**, **Automatic (where supported)** (the default)
prefers performance cores for live audio on supported Linux and Windows hybrid
CPUs and uses Core Audio's workgroup width on macOS. **Leave to the operating
system** lets the OS place audio threads while preserving audio thread
priorities and any fixed thread limit. While audio runs, the note under those
two rows shows which placement policy is active. Changes to either setting
apply on the next engine start.
Locking memory and the CPU idle setting work on Linux only, and are listed
only there.
In a low window the settings scroll under the dialog's heading.
If your preferences file was written by a newer version of Steppe, this
version does not read it: it uses its defaults and says so at the top of the
dialog. The first time you change a setting it keeps the newer file beside the
new one, as `preferences.json.supple.preferences-<version>.bak` (a later copy
gets a number, `….2.bak`; none is ever overwritten). The newer version reads
only `preferences.json`: to use its settings there again, rename the `.bak`
file back to `preferences.json`.

- **Linux:** the rate and buffer size are requests to PipeWire, which shares
  the graph with other apps. It changes the rate only while no other client
  is playing, and only to a rate it allows. Choose **Force** to hold both on
  the whole graph while Steppe's engine runs. Other apps then run at Steppe's
  rate and buffer size too, and the device can keep them after Steppe quits.
- **macOS:** a chosen rate switches the device's own rate, which it keeps
  after Steppe quits. The buffer size is
  the device's I/O size. Allow microphone access when macOS asks, so that
  recording can use your input.
- **Windows:** WASAPI shares the device with other apps and converts other
  rates. ASIO uses one device for input and output, and its driver may round
  the buffer size.

On Linux, while the engine runs, Steppe keeps its own memory out of
transparent huge pages, except where a plug-in asks for them. With the
system set to `always`, the kernel otherwise merges memory in the
background, and audio can stop for a fraction of a second while it does. This
applies to Steppe and its plug-in bridges only: it changes no system setting,
and ends when Steppe stops the engine. macOS and Windows do not merge memory
this way, and nothing changes there.

If the device is missing or busy when Steppe starts, the app still opens. It
tries the default device instead, and the Audio device dialog opens and says
why. When the default device runs, audio keeps going on it. The dialog and the
status line say so, for example: The output device "Interface" was not found.
Audio is running on the default device at 48000 Hz. The choice is kept for
when it returns. The rate is named only when it differs from the one you
chose; the default device keeps its own rate. The missing device's row reads
**Interface (not found)**. Changing the rate or buffer size meanwhile keeps
audio on the default device, and your choices stay saved. Once the device is
back, **Refresh** or **Restart audio** runs on it again. If the default device
fails too, audio stays stopped: choose another device, or **Restart audio**
once the device is ready. The dialog's status lines show the running backend,
rate, buffer size, device period and output latency. **Callback load (99th
percentile)** shows how much of each buffer's time the engine used. A reading
of **60%** means 99% of callbacks since startup finished within 60% of their
allotted time. The display tops out at **200% or more**. The count beside it
includes every callback that ran over budget, even when you heard no dropout.
Steppe adapts to device period changes while audio runs. Use
**Restart audio** if the new period exceeds the available buffer space, the
sample rate changes, or the device disconnects.

When audio cannot start, the dialog says why and what to do. On Linux, "The
JACK server did not answer" means PipeWire's JACK support (pipewire-jack) or a
JACK server is not running: start it, then **Restart audio**. On Windows, an
ASIO driver that does not start is often held by another app, and an app using
a device in exclusive mode keeps it from others: close that app, then
**Restart audio**.

The right end of the top bar, beside the sidebar button, shows what the
device is running at, for example **48 kHz · 256 samples**. It stays quiet while all is well. If
something goes wrong, an amber note appears beside it and stays until the
audio engine restarts:

- **Audio stopped** means no device is running. Open **Edit > Audio device…**.
- **dropouts** appear when the device asked for audio and did not get it in
  time, or a live bridged plug-in missed its callback deadline. A larger buffer
  size helps.
- **render gaps** appear when Steppe had not finished rendering a stretch of
  the project in time. A larger buffer size or fewer heavy plug-ins helps.
- **processing errors** can mean a plug-in refused to start, reported an
  error or returned invalid audio. They can also mean Steppe removed
  invalid samples from the signal feeding an effect. Check the FX window or
  rack for failed plug-ins and use **Restart** to try them again.

Agents and scripts can inspect `engine.status` for callback timing, oversized
blocks and the number of invalid samples removed at the device output.

## Projects

A project is a JSON file. Its media lives in the `media/` folder beside it.
Project and FX chain files accept oversampling factors 1, 2, 4 or 8. If a
hand-edited file uses another factor, loading reports the field and allowed values.

A project file keeps every branch, not just the one you are on: an agent's
branch you have not merged yet is still there after quitting and reopening,
with each of its steps (**View > History and command log**, a tab of the
side panel), and it can be undone step by step or
merged into main as before. The file opens on the branch that was current when
it was saved. Main's own undo and redo steps are kept only when you save
with **File > Save with undo history** (agents use
`project.save {"history": true}`); after a plain save, undo on main starts
from the saved state when you reopen. Autosaves keep branches too.

If a program that does not know about branches (an older Steppe, a script)
changed the file's main project, the saved branches no longer fit it: Steppe
opens main alone and says so, and the first time you save over that file it
keeps a copy of the old one beside it as `<file>.pre-branches.bak`.

Until a project is saved, its recordings go to a folder of its own under the
data folder (below), in `unsaved/<start time>-<pid>/media/rec`. The first
save moves them into `media/` beside the project file; a file that could not be removed from
the unsaved folder afterwards stays there, and the save warns with its path (the project
already uses the copy; delete the old one by hand). On Windows that is a file something still
has open: the waveform display of a recording you saved at once, a render or freeze still
running, or another program. After you quit and start Steppe again,
that file is in the earlier run's unsaved folder, which the list of unsaved projects to recover
shows; recover it or delete it there. While a recording runs, a
project cannot be saved for the first time, or saved as into another
folder: stop recording first, and its files move or are copied then.
Saving in place works while recording. Quitting, or starting
another project, without saving deletes that folder after the app has asked.

If an audio recording cannot be written, the status line shows the failed
file and error immediately. That target keeps every complete sample frame
written so far and stops writing; other armed targets and playback continue.
Stop and save the retained takes, then check free space and storage before
starting another recording.

You can record more than 4,096 passes in a loop. If the disk writer falls
4,096 wraps or seeks behind, the next transition stops capture for all
armed tracks. The status line reports the error immediately. Stop the
transport to keep the audio and MIDI already captured.

An unsaved project is autosaved into that folder every minute while it
changes, like a saved one. If Steppe stops without you saving or discarding
(a crash, a power cut), the folder stays, with its autosaves and recordings.
Audio and MIDI recordings are kept as they are played. With storage keeping
up, a program crash loses about the writer's last pass; a power cut retains
the last completed file checkpoint, at most about five seconds behind. Storage
failures are shown immediately for audio, with the written prefix kept.
On Windows file data is flushed without elevation, but a power cut can still
lose newly created file or folder names; the file checkpoint does not promise
that stronger namespace guarantee. A failed save that reports the project may
already exist keeps both original and copied media; check storage before retrying.
The next time Steppe starts without a project to open, it lists what was left
behind: each with its name, when it was last autosaved, how many tracks and
recordings it has, and its size. **Recover** opens it (after asking about any
unsaved changes in the current project), still unsaved: save it to keep it.
**Delete** removes it for good, after asking once more. **Later** closes the
list and keeps everything; File > Recover unsaved work… shows it again. A
Steppe that is still running keeps its own folder to itself, so two copies
of the app never offer each other's work.

The same list appears when you open a saved project that Steppe autosaved
after its last save, or whose recordings were not added because Steppe
stopped while recording. **Open autosave** replaces what you opened with
those later changes; the file itself is not changed until you save.
**Put back** adds the recordings where they were recorded, as one step you
can undo.

New, Open and Quit (including File > Quit, Cmd+Q on macOS and closing the main
window) first stop an active recording and add its takes to the
project, then ask whether to save the changes. Cancel keeps the recorded takes;
Undo removes that recording. If stopping fails, the error is shown and the
requested action does not continue. A launcher capture is finished the same
way: its take is written to the timeline (one step you can undo) before the
question. If it can't be written (a locked item is in the way, say), the
question names the take and says it will be lost, even when nothing else
changed; then the buttons are just the action (Quit, say) and Cancel. Cancel
keeps the take, so you can fix what it names first. A take whose
writing you undid is left out: you turned it down. If an agent starts another recording or
edits the current project while that question or its Save As dialog is open,
the app stops the new recording and asks again before saving or leaving.
A changed branch also requires a new decision.

If another project replaces the current one while the save-changes question is
open, any button cancels the old request with a notice, leaving the replacement
project untouched. File and folder dialog results are also ignored with a notice
if the project was replaced; open the dialog again. If edits arrive
while Open is waiting, Steppe asks about unsaved changes again before opening.
The same holds while it asks how to load a plug-in that crashed before: if
the project changes or a launcher capture runs meanwhile, it checks for
unsaved changes again (asking if there are any), then asks again about any
plug-in you chose to run in
a separate process or not to load (one you chose to load normally is not
asked about again).

**File > Import…** (Ctrl+I) brings in audio files (WAV, FLAC, MP3) and MIDI
files (`.mid`) at the playhead: one file onto the selected track, several onto
new tracks named after them. Dropping files on the arrange view does the same.
A MIDI file's notes keep their beats and play at the project's tempo (the file's
own tempo is not applied). Imported MIDI
plays through its channel's instrument, so add one to a new track to hear it.

Renders go to `~/Documents/steppe-media` unless you choose another folder in
the render dialog. The folder you choose is remembered and is shared by all
projects (see *Rendering*).

### Where Steppe keeps its files

| | Settings (preferences, menus, controls, appearance) | Data (unsaved projects, DSP scripts, rack modules, render presets) |
| --- | --- | --- |
| Linux | `~/.config/steppe` (`$XDG_CONFIG_HOME`) | `~/.local/share/steppe` (`$XDG_DATA_HOME`) |
| macOS | `~/Library/Application Support/steppe` | `~/Library/Application Support/steppe` |
| Windows | `%APPDATA%\steppe` | `%APPDATA%\steppe` |

Uninstalling Steppe leaves these folders and your projects in place.

### Local crash reports (staged, ADR-0083)

Crash diagnostics are being added separately from autosave and recording recovery.
Reports remain on this machine under the app’s local data folder/diagnostics,
limited to 20 reports or 50 MB, oldest removed. They exclude your project, audio,
MIDI and command arguments. Steppe never uploads them; your OS crash reporting
continues under your own OS settings. After an unexpected close, the next start shows a
banner under the transport that says so (naming the plug-in the report points at, when it
points at one, or saying no report was written); Dismiss hides it for good. It is about the
app's own earlier closes only: a headless engine service that an agent started has its own line
on standard error (naming itself, "Steppe engine"), and dismissing one never dismisses the other.
It is a note, not a question, and project recovery is offered separately. An agent connected over MCP can list, read,
acknowledge, settle and delete these reports (`crash.list`, `crash.read`, `crash.acknowledge`,
`crash.settle`, `crash.delete`, `crash.clear`); a report names plug-ins and commands, never project
content. Before opening a project, or recovering one (`project.plugins` with `session` or `autosave`),
`project.plugins` says which of its plug-ins a recent
report points at, and `plugin.override` loads a plug-in on a bridge or not at all for the
run (`bridge`, `disable`), so the project can be opened safely; `project.open` and `project.recover` warn of such a plug-in
and load it normally unless one of those was set first. **Help > Crash reports…** lists
what earlier runs left, newest first (a bar marks a report you have not marked as seen), and shows one in plain
words: what stopped Steppe, which plug-in the report points at and how far to trust that, and, folded away, the
plug-ins that were loaded, the threads, the last commands and what the report could not record. You can copy a text
summary, save a copy of the report file wherever you choose (it is never sent anywhere), mark a report as seen, delete one report or all of them (each asks for a second click), or open the folder.
The banner's "Show report" button opens the same window on that report. 
**When a plug-in may have closed Steppe.** If a recent report points at a plug-in your project uses, Steppe
asks before it opens the project (File > Open, Recover, or starting from a template) how to load that plug-in
this time: in a separate process, so that a new fault stays there (the suggested choice); disabled this time, so that
its tracks pass audio through and the project keeps the plug-in; or normally, which also marks the reports as dealt
with. Choose one and press Continue; nothing is saved in your project by this choice. A plug-in that comes with
Steppe offers the last two only, since a fault in one is Steppe's own. Cancel, or Escape, cancels the open. Tick
"Remember my choice" to have Steppe apply the same answer the next time without asking; it is kept for that exact
version of the plug-in, so an updated plug-in is asked about again, and a remembered "normally" is dropped if that
plug-in closes Steppe again. Remembered choices are saved in the preferences file.

Two limits of that question. It looks at the project as saved, at the latest step of each branch: a plug-in
that only an older step of the history uses is not asked about, and loads normally if you undo back to that
step. And a project template is checked and then loaded by its name, so a template file that is changed
between the question and the load is loaded without the question.

A plug-in you disabled shows an amber left bar and dimmed name in the mixer,
"disabled after an unexpected close · audio passes through" in the FX window,
and an amber left bar, faint jacks and "disabled" in a rack. Right-click it in
the mixer or a rack, or click **Enable** in the FX window, to load it again for
the rest of this run. A plug-in that failed (from a bridge crash or hang, a
processing error, non-finite output, or a refused reactivation) gets a red left
bar in the mixer and in a rack, where its module says "failed" and keeps its
jack colours while passing latency-compensated dry audio. A disabled override
takes precedence over a failed mark. A track's **fx** button turns amber in the
mixer and track list whenever its chain holds a disabled or failed plug-in.
Clicking a failed slot or rack module reports why it failed. Restart a failed
plug-in from its row in the FX window (where **Show report** also appears when
a bridge crash left a report) or by right-clicking its module in a rack and
choosing **Restart**.

#### Stopping Steppe from a script or a service

Steppe runs as two processes, a supervisor that you start and a worker that does the
work. Stop it the ordinary way: close the window, or send the program `SIGTERM` or Ctrl-C
(on Windows, Ctrl-C in its console, or close the window). Ending only the process you
started, with `kill -9`, Task Manager or `TerminateProcess`, stops the program too: the
worker notices that its supervisor vanished and shuts down as if it had been sent
`SIGTERM`, ending hard if that has not finished within ten seconds. It then frees its
control socket, so starting Steppe again works. A window closed this way does not ask
about unsaved changes, as with `SIGTERM`. If Steppe's supervisor itself crashes, the worker
keeps running without crash capture.

## Tracks and items

### Colours and names

Every new channel and buss gets a colour: the one the fewest of your tracks
use, starting with red. The colour marks the track's left edge, the top of
its mixer strip and every item on the track, so you can find a part in the arrangement
by its colour. An underline marks each selected track in both the
track list and the mixer.
To change the colour, right-click the track in the track list or the
mixer and choose **Color…**, then one of eight colours or **None**. A track
without a colour has blue items. A track's automation lanes draw their
curves in the same colour as its items. Projects made before colours were
given automatically keep their tracks as they were.

An item shows its name on a bar across its top. The name is its take's. An
item made from an audio file that has no name of its own shows the file's
name. Where an item fades in or out, the faded part is shaded and the fade's
curve is drawn over it. A selected item is brighter and has an outline in the
accent colour.

### Appearance

Choose **View > Appearance…**.
Each preview shows a transport and three tracks. Click one, or use the arrow
keys and press Enter. Escape leaves the current design in place.
Select a name below to see the same mix in each design.

| Design | What you see |
|---|---|
| [**Slate**](../images/gui.png) (default) | Graphite panels, mint transport keys and solid clips with high-contrast detail |
| [**Linen**](../images/gui-linen.png) | Cream paper, blue highlights, serif headings and lightly tinted clips |
| [**Ion**](../images/gui-ion.png) | Violet and lime, round transport buttons and luminous notes |
| [**Ochre**](../images/gui-ochre.png) | Walnut panels, burnt orange highlights, copper controls and tape labels |

The change also applies to your open FX, routing, rack and music editor
windows. Steppe remembers the choice in your settings across projects.
Older accent and palette settings are ignored. To try a design for one
launch, use a command such as `steppe --theme ochre`.

To move the transport, open **Edit > Preferences…**. Under **Workspace**,
set **Transport bar** to **Top** (below the menus) or **Bottom** (above
the status bar). Top is the default. The bar moves immediately and stays
where you put it when you change designs or open a different project.
The transport buttons sit to the left of a central display. It shows the
measure, elapsed time, time signature and tempo together. The playrate
control sits to its right.
Widening the window gives the project and branch names more room until
the Save button lines up with the right edge of the track column.

### A track's buttons

The ring arms the track for recording. The speaker sets input monitoring.
A faint speaker is off, a solid one is on and green means automatic (you
hear the input while the track is armed). **M** mutes the track and **S**
solos it. **Ø** inverts polarity and the overlapping circles sum left and
right to mono. An active state uses a filled key.

Rest the pointer on a button and the status line under the arrangement says
what it is called, and the keys that do the same when it has any: "Mute",
"Transport: play/stop (Space)". This works for a track's buttons, fader and
pan in the track list and the mixer, the transport bar and the toolbar.

Right-click a track's fader, pan or button, in the track list or the mixer,
for its menu. It is the same in both places: **MIDI learn** binds the control
to a controller (see MIDI controllers), **Modulate** offers an LFO, a
random source, a macro or a follower of another track's level and sets it
up in one step (greyed on a switch or a frozen track). When a modulation
there is idle, say because nothing is cabled into its source or the
envelope that carries it is off, the control shows no live movement and a
greyed line under **Modulate** says why. **Show lane** opens
its automation
lane under the track (a new lane starts at the control's value; **Hide
lane** puts it away, even when a modulation is what shows it), and on a fader or pan **Reset** sends it home, as a
double-click does: 0 dB, or the centre.

In the track list the first four are at the right of the track's name, at
any row height. Under them is a line with **Ø**, **mono**, the fader and
the pan, and then a line with the input, **fx**, **+**, **env** and **out**.
A new project's rows are just tall enough for all three lines; drag a row's
bottom edge to make it taller, or lower, which hides the lines from the
bottom up.
Each mixer strip shows its name, **fx** and **+** above the plug-ins,
then sends, input and **out**. The pan dial sits between **Ø** and **mono**.
Its pointer and arc show the pan position. Split modes show two dials side
by side. Arm, monitor, **M** and **S** sit directly above the fader.

A buss has no arm, monitor or input, and their places stay empty. A buss is
marked by a small sign of lines joining before its name, and a master by the
same sign ending at a bar; a channel has no mark.

### Group tracks into a buss

Select Kick and Snare in the track list or mixer. Right-click either name,
choose **Group into new buss…**, type **Drums** and press Enter. Drums
takes the first selected position. Both tracks now play through Drums by
default, so its fader controls the kit. An existing send to a reverb
stays separate. A track whose main output was off keeps that setting.

- Click the arrow beside Drums to hide or show its tracks in both views.
  They keep playing. The project remembers the fold.
- Drag Drums to move the kit. Channel and buss numbers match across views.
  Masters have no number, so arming a master leaves all those numbers alone.
- To add a new part, right-click its track and choose **Move to buss…**
  then **Drums**. If it already sends to Drums, check the routing matrix
  before moving it. Remove the redundant send or disable the main output.
- Choose **Move out of buss** on a member to take it out one level.
  **Ungroup tracks** on Drums moves all its direct members out and keeps
  the empty buss, including its effects and automation. Undo restores the
  group in one step.

You can put one buss inside another. For a new group, select tracks at
the same level under the same buss or master. **Groups…** links controls
such as faders and mute without changing the routing.

### Levels in the mixer

Each mixer strip has a meter beside its fader. The numbers along the meter
are decibels: **0** is full scale, and 12, 24, 36 and 48 are that
far under it. Each number has a line that runs across the meter's two bars,
so you read a level where a bar crosses a line. A bar is green low down
and turns yellow, then orange as the level rises, and red from just under
0 dB up. The number under the fader is the fader's own setting. The number under
the meter is the highest peak the track has reached since you last cleared
it; it turns red when the peak went over 0 dB, as the light at the top of
the meter does. Click that number or the meter to clear both.

### The side panel

A panel at the right of the window holds the **Inspector**, the **Browser**
and the **History**. It stays closed until you ask for it:

- **View > Inspector**, or the **I** key, opens it on the Inspector. The
  Inspector names what is selected: an item with its track, a track with its
  kind, or how many of each. Press **I** again to close the panel.
  With one item selected it also shows the item's settings, and you can
  change them there: its **Name**, where it **starts** (bar.beat, for
  example `3.2`, or `3.2.5` for half a beat after it), its **length** in
  beats, whether it **follows** the beats
  or the clock when the tempo changes, its **gain**, its **fades** in
  seconds, and **Mute**, **Loop** and **Lock**. Type a value and press
  Enter, or click elsewhere; Escape leaves it as it was. Each change is one
  step for Undo. A locked item cannot be changed until you turn Lock off.
  An audio item also has **Speed** (`0.5` is half speed), **Pitch** in
  semitones and **Keep pitch**, which holds the pitch when the speed
  changes. An item with several takes lists them; click one to hear it.
  With several items selected, the Inspector shows the settings they can
  share. A field is empty and says "mixed" when they differ; what you type
  goes to all of them as one step for Undo.
  With a track selected it shows the track's **Name**, **Colour** (click a
  swatch, or the empty square for none; from the keyboard, Tab to the row,
  Left and Right to move, Enter to pick), **Volume** and **Pan** (`-30` is
  30% left), and **Notes**, a few lines of your own about the track: Enter
  starts a new line, and the notes are kept when you click elsewhere or
  press Ctrl+Enter. With several tracks selected, a change goes to all of
  them.
- **View > Browser**, or the **B** key, opens it on the Browser: the list of
  your plug-ins, with the stock ones and your favourites first. Choose
  **All**, **Instruments**, **Effects** or **Favourites** and type to search
  within that list by name, maker or kind ("reverb"). Select one or more tracks, then
  press Enter, double-click a plug-in or click **Add** to put it on them.
  **Add** lights up once a plug-in is chosen: click one, use the arrow
  keys, or search (the first one found is chosen).
  The Browser stays open, so you can add another. You can also drag a
  plug-in from the list onto a track, in the arrangement or on its mixer
  strip; the track it will land on is outlined. **Favourite** keeps a
  plug-in at the top; **Rescan** looks for newly installed ones.
  **Chains**, beside **Plug-ins** at the top of the Browser, lists the FX
  chains you saved with **Save chain…** in a track's FX window. Add one or
  drag it onto a track the same way; it is added after the plug-ins the
  track already has.
  **Files** lists the audio and MIDI files of a folder, starting in your
  project's folder. Double-click a folder to go into it and click **Up** to
  go back. Double-click a file, or select it and click **Add**, to put it
  on the selected track at the playhead (on a new track when none is
  selected); or drag it to the spot in the arrangement where you want it.
  Drop it under the last track to make a new one.
  To hear an audio file before you add it, select it and click **Play**;
  the button reads **Stop** while it plays. It plays on your first two
  outputs and is not part of the project: it does not pass your tracks or
  the master, and is never in a render or a recording. It stops when you
  click **Stop**, choose another file, add it or leave the page. A long
  file takes a moment before it sounds, and only its start is played: the
  first ten minutes at 48 kHz, less at higher sample rates (two and a half
  minutes at 192 kHz). MIDI files cannot be played this way.
  **Media** lists the audio your project already holds, each file with its
  format and length, so you can use a recording or an imported file again
  without looking for it on disk. Add it or drag it as you would a file;
  the project keeps one copy however often you use it. A file that is no
  longer where the project expects it is marked "missing"; the page looks
  for the files when it opens and when the project's audio changes.
  **Play** hears one here too.
- The **sidebar button** at the far right of the top bar, **View > Sidebar**
  or **Alt+S** opens and closes the panel. It reopens on the tab you last
  had in view, or on History the first time. The button is lit while the
  panel is open.
- **View > History and command log**, or **Ctrl+H**, opens it on the History:
  the versions you can step back to, the branches, and every command with who
  ran it.

Click a tab to switch, **Close** to put the panel away, and drag the panel's
left edge to make it wider or narrower. Steppe remembers per project whether
the panel was open, which tab it showed, how wide it was and which kind the
Browser showed.

## Editing items

An item is a piece of audio or MIDI on a track. Every edit here is one step
of undo: while you drag you see a ghost of the result, and the project
changes when you let go. Where this section says Ctrl, use Cmd on macOS.

### Selecting

Click an item to select it. Shift-click adds an item to the selection and
Ctrl-click adds or removes one. A drag from empty space, or a drag with the
right button from anywhere, draws a selection rectangle: it takes the items
and the automation points inside it, on any track, and with Shift or Ctrl
held it adds them to what is selected. `Ctrl+A` selects every item.

### Moving, copying and trimming

- **Move:** drag an item by its middle, in time or onto another track.
  Ctrl-drag leaves the item where it is and drags a copy.
- **Trim:** drag an item's left or right end. Every selected item is trimmed
  by the same amount.
- **Fade:** drag one of the item's top corners inwards. Ctrl-click a fade to
  step through its shapes.
- **Slip:** Alt-drag an item to move its audio under it while the item stays
  where it is.
- **Stretch:** Alt-drag an audio item's right end, and the audio plays
  faster or slower to fit the new length.

**Crossfades** make themselves. Move, copy or trim an item so that it
overlaps another on the same track, and the earlier item fades out while
the later one fades in over the overlap, as part of the same step of undo.
An item placed wholly inside another gets no fades. Two audio scores made
in **Music** can overlap with their original release and attack intact.
That lets a chord ring under the first beat of the next section. If you
cut through a note and overlap the pieces you get the usual crossfade.
Drag the two fade corners to adjust either transition by hand.

Drags land on the grid, which follows the zoom: as fine as a sixteenth of a
beat when you are zoomed far in, as coarse as 32 beats when zoomed far out.
Hold Shift to place something off the grid.

The pointer shows what a drag would do. Over an item's left or right end,
or its top corners where the fades are, it becomes a pair of sideways
arrows: drag there to trim the item or draw a fade. Over the middle it
stays an arrow: drag to move the item. The same sideways arrows show at
the ends of the loop range in the ruler and of a note in the piano roll,
and up-and-down arrows at a track row's lower edge and at the top edge of
the mixer and the MIDI editor, which set their height. While you carry
something to drop it (a plug-in out of the browser, a mixer strip, a track
row, a module for a rack), the pointer is a four-way arrow where letting go
would put it, and a "not allowed" sign over a place that will not take it.
The routing matrix shows the same sign over a cell that cannot be connected.

To drag something further than the window shows, hold it at the edge of
the arrangement: the view scrolls that way, faster the further out you
hold it, and stops when you bring the pointer back in. This works for
items, their ends and fades, automation points, a selection rectangle,
and the loop range, markers and regions in the ruler. An item being moved
also scrolls the tracks up and down. The piano roll does the same for notes:
hold a note or a selection rectangle at an edge and the roll scrolls in
time, or up and down the keys. So does the mixer, sideways, for a strip, a
plug-in or an output you are dragging to a strip that is out of view, and
the rack window, for modules, a cable or a selection rectangle. A plug-in
held at the top or bottom of its own strip's list scrolls that list, when
the chain is longer than the list shows.

### Splitting, copying and deleting

| Key | What it does to the selected items |
| --- | --- |
| `S` | Splits them at the cursor (the playhead) |
| `Delete` or `Alt+C` | Deletes them |
| `Ctrl+C`, `Ctrl+X` | Copies or cuts them |
| `Ctrl+V` | Pastes at the cursor |
| `Ctrl+D` | Duplicates each one after itself |

A right-click on an item opens its menu, with the same actions (**Paste**
there pastes where you clicked) and with **Consolidate items**, **Heal
splits**, which joins the pieces of a split audio item again, **Split item
at prior zero crossing**, **Mix to new track** and **Edit MIDI**. The
**Item** menu in the menu bar has the rest: exporting an item to a file, its
timebase, warping and its takes.

### Takes

An item that holds several takes shows their number on its name bar; click
the number to hear the next take. **Item > Show all takes** lays the takes
out as lanes inside the item: click a lane to hear that take, or drag across
part of a lane to use that take for that stretch only. Ctrl-drag from below
the name bar pulls a take out into an item of its own.

Dragging across a lane makes a **comp**: the item is split where the take
changes, and each seam between two takes gets a short crossfade (10 ms at
first). A line with a small notch at its foot marks each seam. Drag the line
to move the seam, or drag the top of it to make the crossfade longer or
shorter; Ctrl+click there switches between an equal-power and a linear
crossfade. One crossfade length and shape serves every seam of a comp, and
the inspector shows it as **Crossfade** for a selected piece: type 0 for hard
cuts. Changing the crossfade there or at a seam's top sets every seam. Moving
a seam, or comping again elsewhere, leaves the other seams as they are, even
one an agent shortened or reshaped by hand. Clicking a lane of one piece
switches just that piece. To make a comp
one plain item again, select its pieces and use **Consolidate items**. On a
track grouped for editing, every track of the group follows: a drag, a click
on a lane or the take number comps each of them the same way. If one of them
has been changed on its own since, its seam lines are drawn broken and the
inspector's **Group** row says which track it differs from. Other comp edits
leave its own seams as they are; dragging the top of a seam (the crossfade) on
the group, or setting the **Crossfade** in the inspector, brings it back in
step. A track of the group with a single take there (a bass beside
the drum takes) is left as it is. If a track cannot follow (a looped or locked
item, or one that starts or ends elsewhere), the status line says so and nothing
changes: hold **Alt** while you drag, click or pick a take to comp this track
alone. An item whose Loop is on is comped with hard cuts (no
crossfades) until you turn its Loop off.

**Recording over an item** adds a take to it instead of laying a second item on top: arm the
track, put the playhead (or a punch-in) inside the item and record, and the item keeps its place
and gains a take, which you hear where you recorded it: punch into bar 5 of an eight-bar item and
bars 1 to 4 and 6 to 8 go on playing what they did, with the new take in bar 5 (the item is split
into pieces there, with a short crossfade, as **take.comp** makes them; one undo puts it back). A
pass over the whole item is heard whole. The older takes stay and **Show all takes** (or
`take.comp`) lets you pick between them. A pass that starts before the item, or into a locked or
looped item, still makes a new item, and the recording says so. If the pass runs past the item's
end, the rest stays in the take, hidden; lengthen the item to hear it. If the item was a comp
(several pieces of one set of takes), every piece gets the take. If you record only some of the
tracks of an edit group, the others do not get a take, and the recording says so: arm every track
of the group to keep their takes level. A pass inside a comp leaves the comp's other seams exactly as they were, ones you set by hand
included. Agents turn this off with
`record.set {stack_takes: false}` (every pass is then laid as items, as in older versions);
`record.get` reads it. In the app it is **Edit > Preferences > Recording and import > Record over
an item**: **New take** (the default) or **Layer on top**, kept with your other preferences; an
agent's change shows there and lasts until Steppe quits. When a pass became a new item instead of a
take, or other tracks of an edit group were left without a take, the status line says so when the
recording stops, whether you stopped it, an agent did or the audio engine did.

**Take FX** attach an FX chain directly to a single take (on a timeline item or
a launcher clip) rather than the whole track. Open a take's FX from the item
or clip inspector (or with `fx.add {take}`), add plugins and take envelopes,
and they run before the track's chain with full delay compensation.

### Changing what the mouse does

**Edit > Mouse modifiers…** lists these gestures (dragging an item, dragging
its end, clicking it, pressing a fade, dragging in empty space, the wheel)
and lets you choose what each does with Shift, Ctrl and Alt held.

## The song's key and chords

A song can say what key it is in, and where the key changes. Key changes
show in the ruler's tempo row, under the tempo, beside the time signatures,
as "F major" or "D dorian". To set one, right-click in that half of the row
and choose **Key change here…**, then type a note name and a scale and press
Enter: "Eb major", "C# minor", "F dorian". The scales are major, minor,
harmonic minor, melodic minor, the modes (dorian, phrygian, lydian,
mixolydian, locrian), major and minor pentatonic, blues and chromatic.
Double-click a key change to edit it, drag it to move it, or right-click it
to delete it. Tempo and time signature changes work the same way: right-click
anywhere in the rows under the time row and choose **Tempo change here…** or
**Meter change here…**; double-click one (or right-click it and choose
**Edit tempo…** or **Edit meter…**) to change it, and drag it to move it.
The first tempo and bar 1's time signature stay where they are.

Chords have a row of their own in the ruler, under the regions. It appears
when the song has its first chord (**View > Chord row** shows it before that).
To start one, right-click in the ruler and choose **Add chord here…**, then type a chord as
you would write it in notation, such as "Am7", "Bbmaj7", "F#7#9" or "C/E", and
press Enter. Press Tab instead of Enter to go on to the next bar. Each chord
lasts until the next one. Right-click a chord's name to change or delete it,
and drag it from anywhere in its box to move it (with Alt, to copy it).
Double-click inside a chord to end it there, or right-click inside it and
choose **No chord from here**.

Agents read and write the same thing. `context.get` returns the key and chords
of a range as a lead sheet (one line per bar, such as `3: {Fm7}:h {G7}:h`),
`context.write` writes one back as a diff over the bars it names, `context.at`
says what holds at a bar, and `key.set` and `chord.set` change one point.
The key also decides how notes are spelled: the same pitch reads as `Bb` in F
major and `A#` in D major in the MIDI editor and in `midi.get`. Under a chord a
chord tone is spelled by its degree instead (the third of E is `G#`, never `Ab`;
the seventh of C7 is `Bb`; a diminished seventh on C has `Bbb`), in `midi.get`
and in the MIDI editor alike (the roll's note names, the notation panel and the
event list, whose pitch cell takes `Bbb4` or `F##4` typed in). The scale-aware
editing commands (`midi.edit` with `snap_to_scale`, `transpose_degrees` and
`fit_to_chord`) read the key and chord at each note. A **section** is a region
the song names (a verse, a chorus): `context.at` names the one that holds,
and `scene.insert` and `arrangement.build` add one for each scene they lay out
(see The clip launcher).

## Music code

Try **Item → New music code…**. Start with **Rain glass** and press
**Preview** (Ctrl+Enter, or Cmd+Enter on macOS). Increase **Ring** and
listen for the notes starting to overlap. Bring up **Edge** to hear the
brighter partials in the first instant of each strike. Double-click a slider
to return to its starting value. **Vary** gives the same rules a new seed.
Build [Seven studies](../demos/seven-studies/) to hear the pieces on
one offline page and take an instrument from each. For a full session
to take apart, try [A House on the Water](../demos/house-on-the-water/).
One piano recording supplies the reed, drums, bass, bows and backwards swells.
[The Skater](../demos/house-on-the-water/skater.md) lets you play a
whole bow stroke on a single key, then edit the duet in the piano roll.
[Glasshouse](../demos/glasshouse/) has a whole song and twelve instruments
you can open separately. Start with **Mouth** at bar 13.
In [A Show of Hands](../demos/show-of-hands/), switch to **Silver**
to hear what happens to eight players when you put a coin in a clap.
[After Hours](../demos/after-hours/) brings seven instruments from seven
pieces together on live MIDI tracks. Switch to **Your-turn** to take
the singer's solo in bars 5–8.

- The window starts with the current loop, or one bar at the playhead.
  Right-click empty space on a channel to start at that point instead. Set
  **Length in beats** to include the end of the last note and any room tail.
- Choose **Examples → Little round**. The line starting with `1:` is a
  bar of the same notation you can use in the piano roll. Change `C5` to
  `D5`. Both hands play the new note. **Answer after** moves just the
  lower hand. Click a note in either hand to find the written bar.
  For a longer duet, try [The Stolen Eighth](../demos/stolen-eighth.lua)
  in a 7/8 project at 126 BPM. Give it 56 beats starting at bar 1.
- Click a note below the code. You'll hear that strike on its own and land
  on the line that played it. Try changing a pitch in `tones`. Turn on
  **Loop** to keep the full phrase playing as you try new settings. The
  preview normally goes straight to outputs 1 and 2. Turn on **In mix** to
  hear the proposed part with the other tracks, sends and effects. Switch
  it off to hear the score alone again. You can do this during playback.
- Turn a control to give the bridge its own sound. If you later change the
  default in the code, the bridge keeps your setting, even if the two
  values happen to meet. Double-click the slider to follow the code
  again. Write the take to keep your choice.
- Choose a channel or **New track…** and click **Create item**. Change the
  code or a control and click **New take**. Switch takes to compare them.
  Each write is one project undo step. Undo in the code window works on
  the draft. Close the window and use **Resume music draft** in the actions
  list to return to it. Write a take before saving to keep the code in
  the project.
- Double-click a generated audio item to reopen its code. Double-clicking
  generated MIDI opens the piano roll. Use **Edit music code…** on its
  item menu to return to the program. The solo MIDI preview uses a reference
  voice. In the mix you need an instrument on the channel.
- Try moving a note a little late in the piano roll. Return to the code.
  **Keep piano-roll edits** is on, and your note is orange. Turn a score
  control and listen. Your note keeps its timing, length and touch.
  Try switching Keep off to compare with the score alone. Click **New
  take** to keep the version you like. The earlier take is always there.
- Add `pedal(0, 3)` to a four-beat MIDI score. The thin tails in the
  preview show which notes ring after the keys come up. Try moving
  the lift in the piano roll. The pedal under the notes turns orange.
  **Use code for this lane** lets you hear the original pedal while
  keeping your other edits. Choose another controller by name to see
  its curve. The reference voice follows the damper. Use **In mix** to
  hear the channel's instrument respond to expression or pitch bends.
- If two strikes could be the one you changed, Steppe stops and points
  to the passage. Revise it or turn Keep off to make a clean take.
  Keep is unavailable if the original notes are missing. Changes stay
  at their played times, so check them after inserting an intro.
- Try the little keyboard below the instrument name. Click towards
  the bottom of a key for a harder strike. Drag across keys to hear them
  in turn. When the keyboard has focus, Left and Right try the next
  playable note. Up and Down change the range. Space repeats the note.
  Each strike plays the dry instrument. **Hold** sets the time before
  release. Try 0.05 s for a tap and 5 s to hear how the sound develops.
  **Inside key** follows the same key and hold. Add a phrase and the
  button becomes **Inside note**. Written notes keep their own lengths.
  If **Pressure** appears beside the instrument name, try 0 and
  96 on the same key. Use Left and Right on that button for smaller
  steps. This is a steady pressure for listening. To lean into a note
  as it plays, [draw in the roll](#leaning-into-a-held-note).
  To let your touch change the tone at a steady level,
  use `velocity` in the sound and give `instrument` a third argument
  such as `{gain=.3, voices=12, dynamics="articulation"}`.
- In a four-beat bar choose **Examples → Pane**. Play C4. Use the
  arrows beside **Word** to go from a glass tap to a singing vowel or
  a breath of air. The menu shows which knobs each word turns. Choose
  **Plain key** to hear the starting sound again. So far the tune is
  untouched.
- Click the high B of Pane's last chord in the strip. Choose **ah**
  above the strip to hear how that same B would sing. **Inside note**
  shows what changed. Both notes of the chord light up because they
  share one word in the code. **Use on 2 notes** changes the draft.
  Undo it, then try **frost** on the A with **Use here**. If the code
  makes other decisions from that word you may see **Audition only**.
  You can still hear the difference and edit the code yourself.
- To reach overlapping notes, Tab to the strip. Left and Right walk
  the notes, Up and Down try words, and Space plays the note as written.
- **Make playable…** turns a named sound into an instrument. Choose **New
  track with piano-roll notes** to play and change the phrase, or **New
  instrument track** to play it yourself. The app includes Script Player
  for both. The shared effects stay on the original recording. To keep the players on
  their tracks, [take the whole band](#take-the-band-to-another-studio).
- To make just the B sing, [try a word in the piano roll](#trying-a-word-on-one-note).

### Take the band to another studio

Two tracks can play the same instrument with different knob settings.
An exported sound can be perfect for a new song. Here you want both
tracks to open exactly as they were.

1. Save the project in its own folder. Choose **File → Project
   instruments… → Collect for sharing**. You'll see the instruments on
   every branch, including muted and alternate takes. Select a row to
   see what's missing if an instrument needs attention.
2. Tick the instruments to send. Check the recording times. **Include
   whole recordings** lets Steppe copy the full sound, even if a key
   plays just one syllable. Choose **Collect**.
3. Look inside the media folder before you send the project folder.
   Earlier recordings and instruments can still be there, even if you
   left them unticked. Save again if you've changed the song.
4. In the new studio, open the song and choose **File → Project
   instruments… → Bring into this studio**. Check the list, then choose
   **Install**. One installation covers the
   band on every branch, even players on frozen tracks. You can unfreeze
   them when you're ready to play. If you restored a recording separately,
   **Reload** can reconnect it while the song is open. If a player is
   disabled, install the others first or enable it and choose **Refresh**.

Opening the song leaves the studio's library alone. Installing the band
leaves the project and its undo history alone. Check the list of other
plug-ins too. A ready set of instruments only covers the voices you chose.
For another kind of plug-in, or if a voice cannot be collected, freeze the
track or send a recording too.

For a song with custom rack modules or DSP scripts, an agent can check
the saved folder with `project.collect`. Read the list of remaining
dependencies before sharing it. If recordings live elsewhere,
`project.media.collect` can copy them into the folder and point the
active branch at those copies. Undo restores the old links. Check other
branches separately and save before collecting the whole song again.

### Find a moment in the song

Choose **View → Music scores…**, or **Scores…** beside the controls in
the Music window. Type a track, section or score name. If you can hear
the note you want, stop there, select its track and choose **At playhead**.
You might see two scores where one phrase rings over the next. Open one.
The line in the strip shows where you stopped, even on a repeat. For
recorded audio it follows the original tempo. The ring marks a nearby
strike in the current code. Click it to listen.

**Change several sections.** Open a written score. Right-click a slider
(or focus it and press Shift+F10) and choose **Set in other scores…**.
Enter the value. Check the old and new values beside each section. Similar
sections on the track start ticked. A section with its own setting stays
unticked until you include it. When you try another value, the last group
starts ticked again, leaving out any takes that have since changed.
Click the box or use the arrow keys and Enter. A score with an unwritten draft stays out of the update.

**Bring an answer up to date.** When you move a note or lift the pedal
later, the scores that read this performance keep their old copies.
Click the score count in the piano-roll header. Choose which voices and
drawings should take the new performance. You can also select an answer
in **Music scores…** and choose **Update from part…**.

**Try a different vocal take.** When you switch takes, the echo might
still answer the old one. Right-click the vocal item and choose
**Scores using this recording…**. Steppe ticks the answers that
heard a different recording or a different stretch of it. Untick one
to keep the old reply. The scores hear the original recording, before
changes to playback speed, fades and effects.

In **Music scores…**, select an echo and click **Update from recording…**.
Try searching for the lead's track name. If the lead is itself a written
score, you can also choose it and click **Update answers…**. If an echo
reads a MIDI part, you can update the recording while keeping the old
notes. A missing lead leaves the saved audio intact. Open the score
and choose a new item under **Material** to change it.

Try [The Landing](../demos/the-landing/). Play from bar 7 and undo
once. The singer gives the same long note both times. The bass comes
in under her the second time. Redo to hear it wait for her breath.

An echo can have an answer of its own. After an update, look for a count
of scores still listening to an earlier take. Choose **All scores** to
find them and decide which ones should change.

The check runs as you choose. If a drawing has been edited by hand,
untick it to leave those points alone. Update up to 32 scores together.
Press Space to listen in the song. **Undo update** puts the earlier
takes and drawings back, leaving your piano-roll edit or vocal take in place. Once
you make a later edit, use project history instead.

### Take an instrument with you

To give somebody the sound you have under your fingers, select its name
above the keyboard. Turn the knobs to the settings you want them to hear
first. Choose **Make playable… → Save instrument file…** and give the
instrument a new filename.

For a sampler, check the duration Steppe shows. You are sharing **all
the audio selected as Material**, even if your tune uses only the first
hit. Trim the recording first if it contains anything private. The file
keeps the voice and its controls. The rest of your score stays with you.

Try the [Water Piano](../demos/house-on-the-water/water-piano.instrument)
by dropping the file on the main window or choosing **File → Open
instrument…**. Play a low A. Turn **Ripple** up and play it again.
You can try the keys without installing anything or changing the song.
To keep playing, choose **Make playable… → New instrument track**.
Choose **Add phrase** to put five notes in the code starting on the key
you picked. If the instrument has words, choose one above the keys first
to give all five notes that sound. Change one pitch or drag a duration. Undo removes
the test phrase in one step. You can also write a note yourself with
`play(voice, 0, "A2", 2)` and press Preview.

For a larger audio score choose **Draft… → Background** or **Extended**.
Extended allows up to five minutes through 192 kHz. Use a dry preview
with either larger budget. Writing saves the choice with the take, so
you can reopen it and change the music later.

Opening the file this way starts a new draft. To keep the destination,
length and MIDI part of a score you're working on, use **Library… →
Open instrument…** inside Music. You can undo that change in the draft.

A sampler needs its file while you're writing. If you move it, choose
**Material → Locate instrument file…** to point to the same file again.
Writing a take brings the audio into the project, so you can put the
instrument file away.

### Change one player's sound

Suppose the same Water Piano plays on two channels. Open the left
hand's **FX** window. Choose **Code…** on the Water Piano row and
try the lowest note of the phrase. The editor starts with that player's
settings. For a knob that has been automated you get its saved setting.

Turn **Ripple** down. Strike the note again, or choose **Add phrase**
and change a few pitches. **Update voice** changes the sound on this
channel. The MIDI, effects and routing stay in place. Listen from the
arrangement to hear it in the song. Project Undo restores the old sound.
The other player keeps their original piano.

Only the selected instrument goes into the effect. A test phrase stays
in the draft. Save the full program in **Library…**, or use **Draft… →
Keep code on a new track** to write it as a separate item. Your copy can
still play the original **Track sample** if the first player changes
sounds. Local Undo brings back the recording that belonged to each edit.
When a score has several voices, check the name above **Make a copy…**
before updating. If the selected name disappears, choose the voice again.

If Steppe says a control is connected, keep its name and range. Try
**Make a copy… → New instrument track** to change it freely. If somebody
else edits the sound while you work, choose **Draft…** to keep a copy
of your work or reload their version.

### Answer the pianist

For a quick example, write **Held question** to a new track. Open the
item menu and choose **Answer with music code…**. Listen to the answer.
Return to the MIDI item's code, turn **Lift** down and write another
take. Update the answer from that MIDI item. The whistle can come in
earlier because the pedal comes up sooner.

Record a few notes with the damper pedal, then take your hands off
the keys for a beat. Right-click the MIDI item and choose **Answer with
music code…**. Press **Preview**. The echo in **After the pedal** waits
until you lift your foot, then gives you the last few notes in reverse.
Turn down **Player** to hear the whistle by itself. Turn on **In mix**
to hear it beside your original instrument.

Click **Create item**. Now move a note in the original piano roll and
listen again. The answer still has its first set of notes. To try the
change, choose **MIDI part → Update from …** and listen before writing
a new take. The earlier answer stays available. You can also use the
**MIDI part** menu with a **Material** recording, so the pianist plays
an instrument made from a sound in the song.

For an example, open [Porcelain](../demos/porcelain/). The **Partner**
track reads the pianist's notes and pedal, then answers with sounds from
**Cup**. Switch to the **Short-pedal** branch. The fingers play exactly
the same notes. Listen to what happens in the first pause.

### Follow a sound through an instrument

Right-click a note in the strip. The code gives way to the sound of
that one strike, from its first oscillator or recording to the output.
Choose a row and press **Space** to hear it. Press **D** for the whole dry
note. Echo and room stay out of both. To try a different pitch, play the
little keyboard. **Test key** means you’re hearing a new strike.

- On a filter or saturation row press **B** to hear the note with that
  step bypassed. On a sum press **A** or **B** to leave out one input.
  This affects just the connection you chose, even when the same sound
  goes somewhere else too.
- Move across the waveforms to see what each sound was doing at the
  same instant. Each row fills its own height. The peak numbers tell you
  which one was louder. A hollow dot is a reading, such as a pitch or an
  envelope. **All steps** shows the arithmetic too.
- For a closer look, click a time on the ruler or press **Z**. You can
  see the corners of a square wave soften as it goes through a filter.
  **[** and **]** move one window earlier or later. Try a different
  waveform while looking at the same instant. You still hear the full
  note. Press **Z** again to see it all.
- On a filter press **W** for **Wires**. Look for **Cutoff** on the
  left. It shows the frequency at the time printed above the inputs.
  Right-click it and choose a knob to find the slider that moves it.
  Adjust with **←** or **→** and listen to the note again.
- Click an input on the left to see where it comes from, or a use on
  the right to see where it goes. **Backspace** retraces your steps.
  You can also point with the arrow keys and press **Enter** to follow
  a wire or **K** to find its knobs. Press **W** to return to the list.
- In the list, press **Enter** to open the line that made the selected
  sound or **Escape** to return to your previous place.
- A row marked **C++** is a processor written in the score with
  `component [[...]]`. Its name, state and instruction counts appear
  when you select it. Press **C** to read its C++ source with each
  input's reading. **Space** and **D** still play, and **C** or
  **Escape** returns to the list.

To change the sound, select an oscillator and choose **Try wave…**.
On a filter choose **Try filter…**. **F** opens either comparison.
Click a sound or step with **←** and **→**. The first button plays
the original. **D** returns to it and **Space** repeats your choice.
You hear the whole dry strike. Watch the waveforms change further down
the path too.

The line above the buttons tells you how many notes and instruments
share that sound. **Use in draft** or **Enter** replaces the function
and selects its name in the code. If you were also trying a word,
the written word stays as it was. **Back** or **Escape** leaves the
comparison without editing. If one call builds several different
oscillators, make that change in the code.

Try the [bow in The Skater](../demos/house-on-the-water/skater.md#give-the-bow-a-different-body)
on B3. You can turn it into a reed with one change and hear the
original again with Undo. Listen to the phrase before writing the take.

You can also draw the sound of an oscillator. Open
[Ovation](../demos/show-of-hands/ovation.instrument) from **File →
Open instrument…**. Set **Palm** to 1, play A3, and choose **Inside key**.
Pick the middle **Harmonics** row (line 43) and press F. Look for the
tall second bar. It's an octave above the note you played.

Press Right, then 0 to silence that octave. Compare D (**Original**)
and Space (**Drawing**). Try dragging across a few bars. When you let
go, you hear the whole note. The short lines mark the old levels.

- Click a number to select a bar. Up and Down move it, with Shift for
  fine steps. Backspace or a right click restores it.
- **Use in draft** keeps all your changes together. Undo takes them
  all back. The instrument file stays as you opened it. The comparison
  repeats the same pitch drift each time. On a live track the motion
  varies from one strike to the next.
- The bars show the levels before high frequencies roll off. You may
  hear a change more easily on a low key. If the score calculates the
  levels from a recording, use **Go to code** to see how, or export
  and open the instrument to draw on a separate copy.

Try **Ctrl+drag** on a digit in the code (**Cmd+drag** on Mac). Grab the
last digit in `2.02` to change it in hundredths. Hold **Shift** for
thousandths. Dragging the first digit changes the whole number. Release
to hear the result, press **Escape** during the drag to cancel or undo
the change in one step. A minus sign stays where you wrote it.

With Loop and In mix off, try this after jumping from a note to its
source. You’ll hear that note again. Undo and redo to compare the two
sounds. If the note now belongs to another line, the whole phrase
plays. Press **Ctrl+Enter** to put the
change back in the context of the phrase.

### Write a processor in the score

Paste `rainbell.lua` from [Rainbell](../demos/rainbell/) into an
18-beat draft at 92 BPM and press **Preview**. The bell between `component [[` and `]]` is a small
piece of C++: fields that keep their value from sample to sample and
one `process` function. Change `2.76` to `2.0` for a rounder bell and
preview again. If the parser refuses a line, the message gives the line
and column inside the component. It has no `if` or loops; use `min`,
`max` and `clamp` to choose. **Make playable…** puts the bell on Script
Player keys, and its instrument file and a collected song carry it to
another studio. The [music guide](../../skill/guides/music-code-components.md#write-a-small-processor)
compares components with computed buffers, which play only offline, and
with DSP scripts for spectral effects. To reverse or convolve a note, render
it into a buffer first with `buffer.render(voice, seconds, {key = "E5"})`.

### Make room for a voice

Show the backing track’s **Volume** lane. Right-click the lane at the
start of a vocal phrase and choose **Draw with music code…**. Press
**Preview mix** to hear the backing drop and return. Turn **Depth** down
to 3 dB. Move **Turn** to catch the singer's first syllable. The dotted
line shows the original fader moves. Hover over a new point to compare
the two levels, or click it to find the line that put it there.

For a whole verse, set the length in beats. Choose **Make room** from
**Examples** and the vocal recording from **Material**. Start both at the
same beat. Try **Look ahead** at 0.05 to let the backing ease down 50 ms
before a loud syllable. The drawing follows the recording before effects.
Consolidate the vocal first if you want it to follow timing edits.

Click **Draw item** to put the points on the lane. If the original curve
moves here, listen and choose **Cover original curve** first. Remove the
item to hear the original again. Right-click the item and choose **Edit
music code…** to revise it. **Update points** replaces its points in one
undo step. Once you've moved a point by hand, **Copy to free span** lets
you try another version while keeping that edit. **Detach code and keep
points** leaves an ordinary automation item.

### Keep a sound for another song

Open **Rain glass**, set **Ring** to taste, then choose **Library… →
Save current draft…**. Name it *Two rims*. Even an unfinished score can
be saved here. Press **Copy folder path** in the library to find the
`.lua` files on disk. Each one includes the source, the settings and any
description you wrote. Choose the recording separately in each song.

In a new score, open **Library…** and select *Two rims*. **Open copy**
brings back the phrase and your settings. **Keep 4 beats** (or your own
length) fits the code to the current span where it uses `beats`. A new
take always keeps the item's original period.

To borrow just the instrument, start a blank score, choose **Insert
functions** and add `play(rainGlass(.45, .3, .02), 0, "D4", 3)` at the
bottom. Try changing `"D4"` to `"D3"`. The glass is yours to change here.
No earlier recording will change with it. In your own programs put a line
containing only `-- @example` just before the demonstration notes and
control declarations. Insert copies everything above that line.

**Replace** updates the file you opened. The save dialog shows the example
length and whether you used a recording. You can keep a nine-beat example
even while trying it on a four-beat take. Choose another name to keep both
versions. A library save is independent of project undo. Use **Create
item** or **New take** to keep the performance in the project.

### Play a recording as an instrument

Right-click an audio item and choose **Make music from audio…**. Press
**Preview** to hear **Turning tape**. Move **Start** until a small detail
catches your ear. **Reverse** brings in the same sound backwards. Use
**Make playable…** to put it on a keyboard. Alternatively, choose **Follow
the hits** from Examples for bass notes in the rhythm of your recording.
The **Material** menu lets you try a different recording.

The keys in **Music** give you a short preview. To hold or bend a note,
choose **Make playable… → New instrument track** and use a MIDI keyboard.
Try bending a note on **Turning tape**. The tape changes speed without
skipping ahead. In the code, `travel(rate)` keeps track of how far the
tape has moved since you pressed the key. For a tape that winds down
under your finger, change `local at = travel(rate)` to
`local at = travel(rate * decay(.25))` before making the track.

Or make the tape catch on one syllable. Choose a recording with at
least half a second of sound. In **Turning tape** replace the same
line with `local at = .08 * wrap(travel(rate) / .08)`. Turn **Reverse**
all the way down and **Ring** up. At C4 the first 80 ms of the slice
repeat. Move **Start** between strikes to find different vowels. If
you hear a click, the two ends have different levels. The
[recordings guide](../../skill/guides/music-code-recordings.md#write-from-a-recording) shows how to
fade one repeat into the next.

For a voice with no recording, choose **Mouth**. Right-click a note
in the phrase and listen to one **Formant** at a time. Make a new
instrument track and try E4 on your keyboard. Press softly, then play
the same note harder and hold it for a second. The vowel opens and
brightens. Turn **Word** to stretch the syllable or **Scoop** to change
the slide into the note.

To give the high F♯ a deeper slide in **Mouth**, add
`turn=key=="F#5" and {Scoop=2} or nil` inside the braces beside
`velocity=touch`, separated by a comma. The F♯ starts two semitones
lower. Moving **Scoop** still moves the whole phrase. Point at the note
to see its turn. Right-click and select **Scoop** in **All steps** to see the
sum and whether it hit a limit. Play E4 on the keyboard to hear the
plain instrument again. Choose **Make playable…** and **New track with
piano-roll notes** to carry that slide onto the F♯. The track's **Scoop**
knob still moves every note. Double-click the item and choose
**Turn · Scoop** below the piano roll to change that one slide by ear.

Choose **Lintel** and try a handclap, a drum loop or a speaking voice.
Turn **Touch** down to zero. Each hit in the recording sets strings
ringing in the current chord. **Ring** controls how long the strings
remember each hit. Turn **Air** down and **Touch** back up to pluck
them yourself. Right-click a note and select **Resonator**. **Listen
here** plays just that ringing mode. **Bypass** sends its drive straight
through, which can be loud and distorted. To hear the note without one
of its modes, select the sum that adds it and use **Mute A** or **Mute B**.

To make a kit, choose **Pocket kit**. The first eight keys from C2 play
separate attacks from the recording. A dot marks each playable key.
When the recording has few attacks the remaining keys start at even
intervals through it. Adjust **Tune**, play a few keys and choose **Make
playable… → New track with piano-roll notes**. Move a note up a row
to swap its sound. Even a short tap lets the pad ring.

Choose **Pollen** for a spray of little fragments. Each has its own
starting point in the recording. Adjust **Scatter** to change how far
the grains wander. Keep that performance as audio. A piano-roll note
can remember a pad number but has no place for a grain's starting time.

For a different kind of instrument, try **Afterimage**. Choose a pitched
recording and move **Listen** from the first strike into the ringing tail.
Each position gives you a new keyboard sound made from the frequencies in
that quarter second. Choose **Report** above the notes to see the likely
pitches and measured overtones. A bass note and its octave can be hard to
tell apart. Listen as you move the control. The exported instrument keeps
the measured tuning and levels, so you can play it without the recording.

A written take remembers the selected audio. Changing the original item
later leaves that sound alone. Material reads the original recording at
its own speed, starting at the source offset and wrapping once for a loop.
To include a timing edit or several repetitions, consolidate the item first.
Keep the recording to run the program again. A playable sampler also needs
the WAV placed beside its library script. A new instrument track loads the
WAV for you. On another machine, select that file again in the instrument.

The source belongs to its take. You can cut and loop the item, and the
editor will still show the whole original phrase. A fresh performance uses
the project's current tempo and chords. For code examples, controls and
synthesis functions, see the [music code guide](../../skill/guides/music-code.md).
Scores can use `pairs`, `print`, `string.format`, `table.sort` and
`math.random` as in ordinary Lua. `pairs` visits keys in sorted order,
`math.random` follows the take's seed, and **Report** shows what `print`
wrote, so a score sounds the same every time.

## The MIDI editor

Double-click a MIDI item to open it in the MIDI editor, a panel along the
bottom of the window (`Ctrl+E` opens the selected item; `Alt+E` shows or
hides the panel). To start a new part, double-click empty space on a
channel: that makes an empty MIDI item a bar long and opens it. Drag the
panel's top edge to set its height; a double-click there puts it back.

The panel's main part is the **piano roll**: time runs left to right, the
keys are at the left, and each note is a bar drawn in its item's colour,
fuller the higher its velocity. The strip along its top numbers the song's
bars, as the arrangement's ruler does, so you can see where in the song the
part plays, and under the numbers it names the song's chords over the part
(see [The song's key and chords](#the-songs-key-and-chords)). Double-click a
chord there to change it, or double-click between chords to add one. When the song
has a key, the rows of the notes outside its scale are drawn darker, and
note names are spelled for the key and chord where each note starts
(B-flat, not A-sharp, in F major; G-sharp under an E chord). With
no key the rows follow the black keys, as on a piano.

The button in the header after **Quantize** names the key where the part
starts. Click it to light it: dragging notes up and down then moves them
along the scale, a step at a time, and so do the `Up` and `Down` keys. A
note you drag goes to the scale note nearest the pointer, in the key that
holds where you drop it. Click the button again to move by semitones.

### Notes

- **Add:** double-click empty space. The note is as long as the last one you
  clicked or sized, or one grid step.
- **Delete:** double-click the note, or select notes and press `Delete`.
- **Move:** drag a note, in time or to another pitch. Selected notes move
  together.
- **Change its length:** drag either end of a note.
- **Select:** click a note; Shift-click adds or removes one; drag from empty
  space for a selection rectangle. `Ctrl+A` selects every note and `Escape`
  none.

| Key | What it does to the selected notes |
| --- | --- |
| `Up`, `Down` | Moves them a semitone (with Shift, an octave); a step of the scale while the key button is lit |
| `Left`, `Right` | Moves them a grid step earlier or later |
| `Q` | Quantizes them to the grid (every note when none is selected) |
| `A` | Hears the selected notes through their track, or stops the audition |
| `Ctrl+C`, `Ctrl+X`, `Ctrl+V` | Copies, cuts, and pastes at the cursor |
| `Ctrl+D` | Duplicates them |

A right-click opens a menu with Delete, Copy, Cut, Paste (where you clicked)
and Duplicate.

### The grid

The buttons in the panel's header choose the grid: **1/4**, **1/8**,
**1/16**, **1/32** and **1/8T** (eighth-note triplets). **Snap** turns
snapping to it on and off, and **Quantize** does what `Q` does.

### Leaning into a held note

With an instrument that responds to finger pressure, play a chord
and let one of its notes grow over the others. You can draw this on
an ordinary computer. Try [Nobody Moves](../demos/nobody-moves/).
Its seven notes last the whole piece. On **main**, the first swell
on F4 is the third note of the tune.

1. Right-click a long note and choose **Draw finger pressure**. You
   can also open **Lanes → Finger pressure** and select one note.
2. Drag up and back down inside the shaded span. The bottom means no
   pressure and the top is full pressure. The line moves freely even
   with Snap on. Release the mouse and play the chord.
3. Retrace a part of the line to change it. Right-drag to erase
   messages. The last value holds until the next message or the end
   of the note. Escape cancels a stroke. Undo takes back one stroke.

Check the key and channel at the left of the lane. Every sounding
unison there gets that pressure. A shared clip changes with its pool.
Press **Hear** to check that finger on its own, then select the
whole chord and press **Hear** again. `A` or **Hear selection** on
the note menu also works with the lane closed. You can do this with
any MIDI instrument. Press `A` again to stop.

To hear the middle of the note, select it and **drag across the bar
numbers** above the piano roll. In *Nobody Moves*, try dragging from
9 to 11. The player presses the key and plays the lead-in out of
earshot, so you hear the note as it reaches bar 9. A long lead-in
can take a moment. Hold Alt to ignore Snap.

Redraw a curve and press `A` to hear the same stretch again. Click
**Clear** beside the bar numbers to hear whole notes on the next
play. Changing the selected notes also clears the mark.

The pressure stays at that time and pitch if you later move the note.
An item following the song's harmony uses the key you hear on the
pass shown. A clip that follows when launched uses its written pitch,
which may differ from what you hear.

### Trying a word on one note

In the Music window, open **Examples → Pane** in a four-beat bar.
Both notes of the last chord have the word *frost*. Let the E keep
its breath of air and make the B sing above it.

1. Choose **Make playable… → New track with piano-roll notes**. Open
   the new MIDI item in the piano roll. Right-click the high B and
   choose **Try a word…**.
2. Choose **ah**. Press `A` for the B as it is, `B` for the same B
   singing *ah*. Listen to the beginning of the note. The table shows
   how far each knob turns on that B.
3. **Fog** returns to its base setting. Turn on **Keep other turns**
   to keep the air from *frost*. Compare again. **Apply** changes only
   the selected notes in one undo step. Play the whole chord to hear
   how the two voices fit together.

You can also select several notes and choose **Lanes → Try a word…**.
Up and Down try the words in order. Space stops the sound. Escape
closes the window without applying anything. If audio is off you can
still read the changes and apply a word.

You'll hear the selection through its track, even with the track
or its group muted. The fader and effects still count. Other notes and
incoming MIDI sends stay out. Play the song to hear the returns and
master effects too.

The instrument supplies the words. The piano roll keeps the amounts,
so changing the instrument’s definition of *ah* later leaves these
notes alone. Knobs outside its vocabulary always keep your turns.
If several instruments play these notes, choose whose words to use.
The same turns reach every layer with matching knobs. **Shared**
means other items or clips use the same notes and change too.

### Turning a knob for one note

On a track with an instrument made in the Music window, click **Vel**
below the roll and choose a knob. **Lanes → Turn a knob…** opens the
same menu. A part that already uses turns opens with one of those
knobs showing. A dot on a note in the roll means it has a turn.

Try **Turn · Scoop** on **Mouth**. Drag one point up and play the phrase.
Only that syllable starts lower. The centre line means no change.
An offset of +2 with the knob at 1 gives that note 3. Move the knob to
2 and the note gets 4. **At limit** means the note has reached the end
of the knob's range. The full offset stays on the note.

- Select notes in the roll and drag one of their points to change them
  together. Hold Shift for fine movement. For a chord, the points sit
  side by side. Point at one to see its note.
- Right-click a point to type an offset for all selected notes.
  Double-click to clear this knob on the selection. Click **Turn**
  to choose another knob, clear all turns on the selection or go
  back to **Velocity**.
- **Inactive** means the note still has its turn, but no matching knob
  can play it here. Move it back to the original instrument to hear it
  again. Each note can turn as many as eight knobs.

**Shared** in the title means the same notes are used elsewhere.
Editing a turn here changes it there too. Two notes that agree on every
detail combine into one. If you see **Combines notes** as you drag,
move back a little to keep both strikes.

Copy, paste and duplicate keep the turns. Ordinary MIDI files and
notation leave them out. While the part has turns you can read the
notation and edit the notes in the roll.

### Velocity and controllers

Under the roll, the **Vel** lane has a stem for each note: drag near a
note's start to set its velocity, and the other selected notes change by
the same amount. Below it is a controller lane. Drag in it to draw values,
one for each grid step; drag with the right button, or with Alt, to erase.
The **Lanes** menu in the header picks the lanes: Velocity, and the
controller (mod wheel, volume, pan, expression or sustain). Pick the shown
one again to hide it.

On a launcher clip, the Lanes menu also offers the clip's take envelopes
(Take volume, pan and mute, once the take FX hold an instrument) and the
parameters of each effect in its take FX (**parameters…**). Their lanes
appear under the controller lane in clip beats, from the clip's start,
and work like the timeline's envelope lanes: click to add a point, click a
point to select it (Ctrl+click for more), drag to move the selected points
together (Shift to leave the grid), Alt+click to remove one, and Delete to
remove the selected. Right-drag (or Ctrl-drag from empty space) to draw a
box around points and select them. Ctrl+C, Ctrl+X and Ctrl+V copy, cut and
paste the points of the lane you clicked last. Right-click a lane for its
menu: insert a point, select all, copy, cut, paste at the pointer, delete,
give the selected points a shape (linear, square, slow, fast start, fast
end, bezier) or hide the lane. **hide** at the lane's left
hides it too; the envelope keeps playing while hidden.

### Moving around

Over the piano roll grid, the wheel zooms in time around the pointer (a
sideways wheel or trackpad swipe scrolls in time); with Shift it scrolls in
time, with Ctrl (Cmd on macOS) it scrolls up and down the keys, and with Alt
it makes the keys and rows taller or lower. Hovering over the keyboard on the
left and scrolling the wheel scrolls up and down the keys directly (Alt still
zooms the key/row height). **Edit > Mouse modifiers…** can change these.

### Notation and the event list

**Notation** in the header shows the item as text beside the roll, in the
notation Steppe's agents write. The two are one thing: edit a note in the
roll and the text changes; type in the text and, after a short pause, the
roll follows. A mistake in the text is reported under it, with its place,
and changes nothing until it is put right. If the item's MIDI was changed
somewhere else while you typed, the panel says so and `Ctrl+Enter` applies
your text over that change.

**List** swaps the roll for a list of the item's events, notes and
controller values alike, one to a row:

| Column | What it shows | To change it, type |
| --- | --- | --- |
| Position | Where the event is, as bar.beat.tick (960 ticks to a beat) | `3.2.480` |
| Type | "Note", or "CC" and the controller's number | (not editable) |
| Length | A note's length, as beats.ticks | `1.0`, `0.480` |
| Pitch / CC | A note's pitch by name, or the controller's number | `C#4` or `61`; `7` |
| Vel / value | A note's velocity (1 to 127) or the controller's value (0 to 127) | `96` |
| Channel | The MIDI channel | (not editable) |

Double-click a cell to edit it, then press Enter (Escape leaves it as it
was). A value the list cannot use is refused, and the line under the list
says what form it wants. **+ Note** under the list adds a note, and `Delete`
removes the selected rows.

## Plugins

Steppe hosts CLAP and VST3 plugins. It looks for them in this order:

1. its own stock plugins, installed privately with the app (in a build tree,
   `build/<preset>/plugins/clap`);
2. `CLAP_PATH`, then the standard CLAP folders: user before system on Linux
   (`~/.clap`, `/usr/lib/clap`, `/usr/local/lib/clap`) and macOS
   (`~/Library/Audio/Plug-Ins/CLAP`, `/Library/Audio/Plug-Ins/CLAP`);
   system before user on Windows (`%COMMONPROGRAMFILES%\CLAP`,
   `%LOCALAPPDATA%\Programs\Common\CLAP`);
3. `VST3_PATH`, then the standard VST3 folders in the same platform order.

The first copy of a plugin id wins. An older copy of a stock plugin installed
for other hosts is listed as shadowed and never loaded. `--plugin-path P`
(repeatable) replaces the whole list.

To add an effect or instrument, use the **+** beside **fx** on a track or
mixer strip, or double-click the empty part of a mixer strip's plug-in
list. The
**fx** button opens the
track's FX chain, including when it is empty. In the mixer, right-click a
plugin to rename, duplicate or delete it; a duplicate keeps the plugin's
current settings and goes right after it. Alt-click (Option-click on macOS)
also deletes a plugin. A bypassed plugin's name is dimmed and struck through
on its strip; one taken offline is dimmed inside a dashed outline.
The chain window's **<** and **>** at the top left step to the previous or
next track, bus or master in mixer order, and clicking its title lists them
all to pick from.
In the chain window, Ctrl-click (Cmd-click on macOS) toggles a row in the
selection, including the active row. Effects moved to another track leave
that window’s selection.

The chain window shows where each plug-in runs. Use **Edit > Preferences… >
Third-party plug-ins run** to choose the default for new loads and restarts.
Rows that follow it say “(default)”.

- **In-process** runs the plug-in inside Steppe. This is the default and
  the only mode for Steppe’s own plug-ins. A crash can close the app.
- **Shared bridge** runs several plug-ins in one helper process. If it
  crashes, all plug-ins in that process fail and Steppe keeps playing.
- **Isolated** gives the plug-in its own process so a crash affects only it.

If a plug-in reports a processing error or returns invalid audio, Steppe stops
using just that instance. A failed effect passes its input through with the
same delay. A failed instrument goes silent. Use **Restart** in the FX window
or a rack module's right-click menu to try again, replace the plug-in, or
change where it runs.

A bridged effect that briefly falls behind also passes its input through
and fades the effect back in when it catches up. After 50 ms of consecutive
late blocks the bridge fails. A new processing error, bridge crash or hang
during export, freeze or **Apply FX** stops that operation. Try again or
bypass or replace the affected plug-in.

Mono plugins work like stereo ones: a plugin with a mono input hears the
two sides of the track mixed together, and one with a mono output plays it
on both sides. A plugin whose main input or output has more than two
channels cannot be played: it passes the sound through unchanged, and the
`engine.status` warnings (for agents and scripts) name it. The rest of the
project plays on.

On Linux, while a plugin in a bridge process plays live, for example on a
monitored track, Steppe keeps the CPUs out of deep idle, as **Edit > Preferences… > Advanced > Keep CPUs out of deep idle** does whenever
the engine runs. A bridged plugin waits for its bridge to wake, and a CPU in
deep idle wakes late. This is a request Steppe's process holds, not a system
setting: it ends when no bridged plugin plays live, when the engine stops or
when Steppe quits, and nothing changes after. While held, the computer may
use more power and run warmer. Many systems let only administrators make the
request; the preference's note then says it was refused, audio plays
without it, and the preference's caution line says how to allow it. With the
preference on, the request is held whenever the engine runs. macOS and
Windows have no such per-process request (Windows' power plan is
system-wide, and Steppe leaves it alone); there Steppe's audio threads and
its bridges' ask for the system's audio class instead, as they always have.

## Mixing

Beyond the fader and the buttons on every track (see Tracks and items),
these are the tools for a mix that has grown: where a sound sits between
the speakers, tracks that move together, and channels frozen to audio.

### Console summing

Every channel and buss ends in an encode, and every buss and master starts
with a decode: Airwindows console curves that give a sum its analog
character. The mixer's header chooses them for the whole project: **Encode**
and **Decode** each open a menu of None, Console 9 (the default), Original,
Sin / Asin, Console 6, Console 7, BShifty and Console Zero. **None** is a
plain, linear sum.

You can pair an encode with a different decode. Every pair, matched or not,
keeps quiet signals at the same level, so switching does not make the mix
louder or softer; loud and dense passages are where they differ. A matched
pair is the console as designed; a mismatched pair is a deliberate coloring
of its own. Switching fades over 10 ms, and **Undo** takes it back. Stems of
channels and busses use the chosen decode too.

### Panning

Right-click a channel's or buss's pan, in the track list or the mixer. Under
its MIDI learn, lane and reset entries, the menu chooses how it pans:

- **Pan mode: pan** (the default) balances a stereo track and pans a mono
  one.
- **Pan mode: dual pan** splits the control in two: the left bar places
  the left input and the right bar the right input. Narrow, widen, move or
  swap the image without losing either side.
- **Pan mode: pan and width** also splits it: the left bar places the
  image, the right bar sets its width (100% as recorded, 0% mono, below 0
  the sides swapped). Panning out narrows the image so both sides stay
  heard.

Double-click a bar to send it home (centre, hard left or right in dual pan,
100% width). With the control focused, Up and Down choose a bar and Left and
Right move it.

The same menu sets the **pan law**: how much a centred mono signal is cut.
**Project** follows the project's law, set in **Project** in the menu bar;
the others (0, −2.5, −3, −4.5 and −6 dB) give the track its own. 0 dB, the
default, never cuts or boosts, so a centred signal keeps its level through
any number of busses. A cut law applies at every track a centred signal
passes. **Gain compensation (boost pans)** keeps the centre at 0 dB and
boosts the sides instead, which can clip a loud recording. A master's pan is
a plain balance, with no mode or law.

The track's envelope menu offers **Width**, **Pan left**,
**Pan right** and **Gain compensation** lanes on channels and busses. Width
and the two positions move continuously between −100 and 100%; compensation
switches on at 0.5 and overrides the current law's boost while its lane is
active. Both bars record automation in touch, latch and write modes. Pan's
lane keeps driving the position and has no effect in dual mode.

The pan group link and selection drags move all pan positions by relative
offsets, clamped at the ends. Mode and law choices copy to the other members;
masters are skipped for these extra controls.

### Track groups and VCA faders

Select the tracks, right-click a track header or mixer strip, then choose
**Groups… → Create group from selected tracks…**. Groups initially link volume, mute and solo. Open a
group's menu to add/remove selected tracks, change its color or links, or
suspend it. Volume changes preserve members' dB offsets; pan links preserve
pan offsets. Hold Alt (Option on macOS) when starting a fader or pan gesture
to adjust just that member.

Enable **Edit** to select and edit matching items across the member tracks.
Items must have the same start/end at project sample resolution and the same
lane. Moves, trims, fades, mute, splits, duplicates and deletes stay together;
notes and take contents remain independent. A locked matching item refuses
the whole linked edit.

Choose **Add VCA** in the group menu for a mixer fader that controls the
members without moving their own faders. Its mute and solo affect the group;
its **env** button opens normal volume/mute automation lanes. Suspending the
group stops linked editing while its VCA remains audible. Combined member and
VCA levels stop at Console 9's native fader top (about +12.0412 dB). Agents can
inspect requested and applied levels with `track.describe` or `track.list`,
and nest controls with `vca.members.set`.

### Freezing a channel

Choose **Freeze** from a track header or mixer strip's context menu to record its
items, take effects and complete insert chain to project media. It records in
the background; the window shows no progress and cannot stop it, and if it
fails the channel simply stays unfrozen. When it
finishes the channel shows a small snowflake, its items are dimmed and marked, and its
plugins are released. Fader, pan, mute, solo, their automation, sends and parent
routing remain available. To change the sound inside the recording, choose
**Unfreeze** from the same menu. Each completed operation is one undo step.

Agents use `track.freeze {"track":"tr_1","job":true}` (following it with
`job.get`, stopping it with `job.cancel`) and `track.unfreeze {"track":"tr_1"}`. `track.list` reports frozen state and cache
metadata; `session.describe` marks frozen channels. Work on other tracks can
continue during a freeze. Completion refuses if the source sound, input files,
project/branch or latency schedule changed; submit the freeze again.

Disarm the channel and remove external audio, sidechain/key or MIDI inputs first. Arming needs an
unfrozen channel (arming a frozen one says to unfreeze it first), and an armed channel cannot be
frozen, so a recording does not normally meet a frozen channel; arming a group leaves its frozen
members unarmed, with a warning. Should a channel be frozen under a recording anyway, nothing is
lost: the recording stops as usual, every other channel's takes are placed, and the frozen channel's
recording is kept in the project's recordings folder, named in a `record.frozen_skipped` warning.
Unfreeze the channel and `project.recover` places it where it was played, loop passes included. A
commit that is refused for any reason keeps the recordings the same way, and its error says so.
V1 requires unity master playrate without an active rate envelope. Tempo, meter,
project sample rate and master-rate edits name the frozen tracks that must be
unfrozen first. Missing plugins or unavailable media must be repaired before
unfreezing. Infinite or unsettled tails refuse capture; finite reported tails
and a one-second quiet window are retained, up to ten minutes of tail. A bridge
that discovers a longer tail after rendering asks for in-process isolation.

Freeze keeps a particular offline performance. A random or transport-sensitive
plugin may sound different on a fresh pass, seek or loop; internal live DSP
memory cannot be restored by a saved patch. Keep plugin binaries and plugin-owned sample files stable
during capture. Audio after an unreported delay longer than the quiet window
cannot be predicted. Playback at a different device rate resamples the cache.

Frozen files are kept like recorded media, including after unfreeze, because
undo, branches, autosaves and saved projects can still refer to them. Save and
Save As carry them with the project. Do not manually edit or remove those files
while any saved project or history still needs them.

## Routing

The routing window's **Audio | MIDI | Hardware MIDI | Hardware Audio** buttons select the connections to edit.
MIDI mode shows channels and rack Note Outs down the left, channels and
Notes modules across the top. Double-click an empty cell to connect them
(double-clicking a send only selects it), or select cells and use Add/Remove
(or Delete). Set the tap, Mute,
From channel (All or 1–16), and To channel (Original or 1–16) below the grid.
Post-fader follows the source's mute; pre-FX and post-FX keep sending while
the source is muted. Right-click Mute to learn a controller. A channel
can forward MIDI through several other channels without an instrument.
The selected mode is saved with the window layout.

A Notes module's Plays track menu offers None to hear only explicit MIDI
sends and its chosen keyboard. Home restores its rack's channel. **Hear MIDI
sends**, checked by default, also plays the MIDI that other channels and
Note Outs send into the track it plays; a project from before MIDI sends
opens with it unchecked wherever a Note Out sends into that track, so it
sounds as it did. A Note
Out's **MIDI channel** knob chooses channel 1–16 for outgoing notes; choose
its destination in the MIDI routing matrix.

Hardware MIDI routing is the routing window's third tab, **Hardware MIDI**.
Inputs and channels/Note Outs are rows; channels and device outputs are columns.
Double-click to connect, select and Remove to disconnect. Connecting an input
selects the channel's MIDI input, replacing hardware audio or a rack Out;
a channel has one input at a time.
Route an input through a channel to reach a device output. Taps, mute and MIDI
channel controls work as in the MIDI tab. Device connections save by name and
warn if missing on reopen.

The fourth tab, **Hardware Audio**, connects device inputs to channel record
inputs and masters to device outputs. Double-click an empty cell to assign it;
select connected cells and Remove (or Delete) to disconnect. Choosing an audio
input replaces the channel's MIDI or rack input, as the status line explains.
Channels and busses reach hardware through a master. Device channel names appear
when available; saved channels outside the current device say unavailable.
When the engine is stopped, stored channels say "engine stopped".
The actual output used by LTC is labelled `[LTC]`; if the configured channel
is absent, LTC uses the device's last output. A `!` cell warns
`LTC replaces <master>'s audio on output N`.

Right-click a stereo input, output, channel or master header and choose
**Split into L/R** to see and assign its sides, or **Join** to put it back.
**Split all into L/R / Join all** changes the whole tab. The view saves with the
project's window layout and does not change any sound by itself. A single
input channel chosen for a joined channel is mono; a single output chosen for
a joined master plays the mono sum. An outlined **M** marks a mono assignment;
hover names the input/output channel and its mono behaviour. Double-click its
joined pair cell to assign the complete stereo pair. An input with more than
two channels shows its whole map on hover; double-clicking a lit cell keeps
that map, including the extra recording channels. To change just L or R,
split both the signal and the device pair and choose the new channel. A master
needs an existing stereo pair; a record input can start mono or stereo. The
other side stays assigned. Changing one side of a mono record input keeps the
other side on its original mono input. Isolating or removing just one side
without the other is not supported by these assignments; disabled cells and
the status line explain why. To remove a split assignment, select all its
connected cells, or join its signals first. Gain, pan and tap remain on the
channel or master; this tab has no separate send controls.

Right-click a hardware input row or output column header for **Enabled** and
**Timing offset…**; outputs also have the clock items described in "MIDI
clock and MTC to other devices". Positive milliseconds delay; negative milliseconds advance.
The range is -1000 to 1000 ms. A live input can advance only within its current
audio callback. Outputs also offer **Reset notes on stop** (on by default),
which releases notes and sustain on stop or locate. Engine shutdown always
releases notes. These settings are saved for this machine, outside projects.
Output alignment can add up to one second of audio latency to make an advance
possible; this also delays live input monitoring on every channel. The timing
offset dialog previews the shared added latency; per-port `lead_ms` and engine
status report it. While lead is needed, transport changes keep its history
running, and changing the lead uses a 5 ms crossfade between delay taps.
Zero-lead projects keep no running history; adding the first negative-offset
route primes its delay with silence once. Separate device MIDI channels avoid shared
sustain/controller resets between routes.

**Add plugin…** puts a note effect (an arpeggiator, a chord or MIDI effect)
at the front of a channel's FX chain and an instrument just after the note
effects there, so the instrument plays what they send.

A plug-in that sends notes changes what comes after it in its channel's FX
chain. The instrument after it plays its notes, and so do the channel's
post-FX and post-fader MIDI sends, including sends to hardware outputs;
a pre-FX send still carries the channel's own MIDI. Its **MIDI out** button in the FX window chooses
**Replace** (the default: only its notes go on) or **Merge** (its notes and
the ones it heard). Bypass it to let the original notes through. Plug-ins
without audio, only notes, sit in the chain like any other. A frozen
channel's sends play its own MIDI again, since its plug-ins no longer run;
freezing warns about it.

Every plug-in in the chain that takes notes hears them, a second instrument
or a MIDI-triggered gate after the first one included. To keep the older
behaviour, where only the first such plug-in hears the channel's MIDI and
nothing a plug-in sends goes anywhere, click **MIDI: through the chain** beside
the chain's heading (shown when a plug-in there sends notes, or two or more
take them) and
choose **Only the instrument hears MIDI**. Projects saved before this version
open that way on every channel with two or more plug-ins, so they sound as
they did; switch it back to hear the new routing.

**View > Routing matrix**, or a track's **out** button, opens a grid of what
feeds what: a row per track (and per output pair of a multi-out instrument),
a column per destination. A square with a dot is a send; a crossed-out square
is not allowed, and hovering it says why.

Click a square to select it. Ctrl+click adds or removes squares, Shift+click
selects the rectangle from the last square you clicked, and clicking a row's
or column's name selects all of it (Ctrl and Shift work there too). Click the
empty corner above the row names, or press Ctrl+A, to select every square.

Double-click a square to put a send there. **Add** puts a send on every
selected square that can have one, and **Remove** (or Delete) removes the
sends on every selected square. On a track's parent square these turn the
parent send on and off.

Every control under the grid acts on all the sends you have selected: the
tap (Post, Pre, Pre-FX), the level fader, the pan control, the channels menu,
polarity and mute. Dragging the fader or pan moves every selected send by the
same amount, in one undo step; a double click resets them. The controls show
the send on the square you clicked last. Send moves are recorded into the
send's envelopes like the track fader's (see Automation).

A mixer strip lists its sends under its plugins, two at a time; scroll the
list (or drag its bar) to see more. Clicking a send opens the routing matrix,
like **out**. Right-click a send and choose **Delete**, or Alt-click
(Option-click on macOS) it, to remove it.

### Outputs and several masters

Steppe opens every output of the device (up to 64; with JACK, one per
playback port). The main master plays to outputs 1 and 2. A project can have
more masters (right-click the mixer's empty space, **Master**), for example
a headphone mix or a second pair of speakers: each has its own fader, effects
and outputs. Click a master's **out** button in the mixer to choose where it
plays: *None*, a stereo pair (1/2, 3/4, …) or a single output in mono. A new
master plays nowhere until you choose. Masters that share outputs add up, and
all masters reach the device at the same moment, whatever their effects'
latency. The metronome plays on outputs 1 and 2. The menu lists the outputs
only while the audio engine is running.

Use `rack.capture` with a single output in `port` to record audio or
control voltage. For a control signal, mute the destination track first.
A Music score can read the result as a recording with `buffer.input(0)`.

Agents can print rack notes with `rack.capture {async:true, ...}` and follow
`job.get`; `job.cancel` leaves the project unchanged. Completion adds one
undo step. Rack or automation edits and overlapping destination item edits
need a new capture; destination fader moves and distant item edits are allowed.
Notes source MIDI and incoming routes are snapshots from launch. The rack window
captures the same way.

Add `link: true` to keep the printed take linked to its rack.
`rack.capture.links` then shows whether the rack, its automation, the tempo or
the notes it hears have changed (`stale`) or the notes were edited by hand
(`edited`). Nothing updates by itself. `rack.capture.refresh {item}` renders
the take again in one undo step. It will not overwrite hand edits unless you
pass `discard_edits: true`. `rack.capture.detach {item}` keeps the notes and
forgets the rack.

Rack plug-in latency is compensated against the song, including oversampling.
The rack's longest routed audio or Note Out path sets its clock; shorter
routes receive padding. Parallel paths summed inside the rack keep their
relative timing; add a Delay module when the patch needs alignment.

Sends into rack In ports apply the route's level and pan without console
encoding. Existing effect patches fed by those sends play about 2.34 dB louder
than earlier builds; check their output level when updating.

A rack's Out modules can also send straight to a buss or master, beside the
channel they feed: in the routing window's Audio mode each Out has a row
under its channel ("Pad » Out 1", teal), and only buss and master cells take
a send. A rack send has a level and a mute, nothing else; pan and polarity
belong in the rack. It joins the buss after the buss's console decode,
unencoded, so it does not get a channel's summing character (route the Out
into a channel and send from there for that). Muting or soloing the rack's
channel mutes or solos its rack sends too; its fader does not move them. So
muting the channel to hear the drum rack's reverb alone silences the reverb
as well: pull the channel's fader down instead. The routing window's status
line names the channel each Out row follows; moving the rack to another
channel (or removing its channel, when another channel also hears it) makes
the sends follow that channel. Removing a rack's only channel removes the
rack and its sends; for agents, `track.remove` names them in a warning.
Freezing the channel leaves its rack sends playing live, so the rack still
uses its CPU, and locks the rack until you unfreeze: you can still move its
modules, rename them and change the sends, but not its knobs, cables,
plug-ins or MIDI learn bindings. Agents use
`route.add {from: {module: "mo_3"}, to: "tr_5"}`.

### Printing a mix onto its master

A master has an arm button in the mixer, like a channel. Arm it and press
record: Steppe records what the master plays, after its effects, fader and
pan, as the music goes. The take lands on the master itself, in a lane that
appears at the top of its tracks (a master armed or holding a take has one;
the lane goes away when it has neither). Several masters can record at once,
each its own take. Punch and loop recording work as on a channel.

A master's takes are already mixed, so they play after its effects and fader,
which do not change them; only the master's own mute silences them with the
rest. They play beside the live mix, so right after a print you hear the mix
twice. The **M** in the lane's header is the lane mute: it silences the
master's takes and nothing else, to compare the print with the live mix or to
keep it silent. While a master records, its earlier takes are silent in the
punch range (everywhere when punch is off), so an old print never ends up in
the new one; outside the punch range they play as usual. Recording while the
song already plays can let an old print be heard for a fraction of a second
before it goes quiet; it is never recorded.

Takes on a master are audio items: move, trim, split, fade and copy them as
on any channel, or drop an audio file onto the lane. A MIDI item cannot go on
a master. A render of the master includes its takes; stems of channels and
busses leave them out. Projects that use master takes or an armed master do
not open in versions of Steppe from before this feature.

Arming a channel or turning its monitoring on or off while the song plays
does not interrupt it: an instrument's notes from the timeline and an
effect's tail keep sounding, at any playrate. The exception is the first
change since audio started that sets a playrate other than 1× while the song
plays: if that same change arms a channel or turns its monitoring on, a note
the channel holds stops. Notes you hold on the keyboard end when the
keyboard stops being heard (disarmed or monitoring off) and whenever the
monitor mode changes, for example from On to Auto.

When monitoring an armed input, the latency comes from the device, input FX,
and effects on that input's route to the master. Effects on unrelated playback
tracks do not delay it. If the input feeds both a direct path and a bus with
latency, the shorter path is delayed so the two stay aligned.

Steppe fades playback over about 3 ms on stops, pauses, seeks and gaps in
rendered audio. Outputs carrying live monitoring skip the fade so you can
keep hearing your input. Playback on those same outputs can still cut
abruptly. During a seek or pause, monitoring generally continues while the
renderer moves to the new position.

## Automation

A track's **env** button lists its volume, pan and mute envelopes, then the
same three for each of its sends ("Send → Reverb · Volume"). A send's lanes
appear under the track it leaves, after the track's own. Record a send's
moves as you would the fader's: set the lane's mode to touch, latch or write
and move the send's level or pan in the routing matrix while playing.

While you write a level or pan (a track's or send's level or pan, or a VCA's
level), you hear the control as you move it rather than the envelope's older
points. In latch and write mode it keeps the last value until you stop or
pause, which is also what the envelope stores. In touch mode the envelope
takes over again half a second after your last move; holding the control
still for longer than that hands back to the old automation. Mute plays
from its envelope while you write it.

A plug-in's knob works the same way: while you hold it in the plug-in's
own window, the envelope stops moving it, and what you set is what is
recorded. In touch mode the envelope takes over when you let go; in latch
and write mode the last value holds until you stop or pause. A modulation
that reaches that parameter through its envelope pauses while you hold it
and resumes on top of what you recorded.

An item's own effects (its take FX) are automated on the item's track, in
song time, and their lanes run the whole width of the timeline. They play
only under the item, and only while that take is the one heard, so the lane
is dimmed everywhere else; you can still edit points there.

Undo, redo or switching branches while playing starts a fresh automation
pass at the current position. Earlier moves no longer override the envelope
or extend their last value to where you stop.

To edit an automation item's points, its amplitude magnitude must be greater than
0.000000001. If it is zero or too small to invert, the app asks you to restore
the amplitude first; the source curve is preserved.

If another edit changes an automation item's amplitude, baseline or geometry
while you drag its points, header or edge, the drag is cancelled with a message.
Start the drag again using the updated item.

## Modulation

A **modulation** moves a parameter or a mixer level around the value it has,
following a signal from a rack: an LFO, a random source, a macro, or the level
of another track. It adds to the value, so it works on top of the fader or
automation instead of replacing them. In the app you set one up from a
control's right-click menu (**Modulate**, below); agents use `modulate` and
`modulation.*`.

Agents can cable modulation to a plug-in parameter by semantic key or its
CLAP id (`fx_3.gain` or `fx_3.12`; `effect.12` in a named `rack.patch`).
Numeric ids use canonical decimal spelling: `12`, not `012`.
`fx.describe` lists the ids, including third-party plug-ins without semantic
keys. The target must support modulation. Numeric semantic keys take precedence.

A Mod Out module takes a rack's signals out of the rack: `modulation.add
{source: {module, input}, target: {fx, param}, depth}` routes one of its
inputs to a parameter of a plug-in on a track or in a take's chain (an
item's or a clip's), where `fx.describe {full: true}` marks the parameter
`modulatable`. Depth is the offset at a full
signal, a fraction of the parameter's range (−1 to 1); routes on one
parameter add up, and none of them writes the parameter's value or its
automation.

A VST3 parameter, or a CLAP one the plug-in does not mark, can still be
modulated when it can be automated and is continuous: `fx.describe` marks
it `modulatable_by_envelope`. Its envelope gives the base, and the
modulation is added to what the envelope sends, so it needs an active
envelope. `modulate` adds one, with a single point at the current value,
and `modulation.add` asks for one (`env.add`). Turning the envelope off
leaves the route idle (`inert: "envelope"`). Recording automation on such
a parameter writes the base: the modulation's current offset is taken off
what the plug-in reports. Switches and parameters with a few fixed values
cannot be modulated. `modulation.set` changes a route (a drag that sends one
gesture is one undo step), `modulation.remove` removes it, and
`modulation.list` shows each route's signal range, the modules cabled
into its Mod Out input and, when it cannot play, why: `source` when
nothing is cabled into that input yet. Removing the Mod Out or the plug-in removes its routes with a
`modulation.removed` warning.

A route into a take's plug-in moves it only while that take plays; for
another take of the item it waits. Copies keep their routes:
duplicating, splitting, pasting or otherwise copying an item or a clip
copies the routes into its take's plug-ins, and duplicating a track
copies every route into its faders, sends and plug-ins. A copy at another
time hears its sources at that time, so it has the same routes, not
necessarily the same sound. When a copy lands
where the route cannot follow (its Mod Out is gone, or the copy's track
feeds the rack that modulates it), the route is left out and the result
says which, with a `modulation.not_copied` warning. Moving an item to such
a track is refused. Healing a split, or joining comp pieces, needs the
pieces' routes to match. A project holds at most 4096 routes: a copy that
would pass that is refused, except a recording, which keeps the take and
leaves out the routes that do not fit.

A route can also take a track's volume (`{track, param: "volume"}`, depth
in dB, −48 to 48), pan or width (percent, −200 to 200), or the level of an
audio send to a buss or master (`{route, param: "volume"}`). The offset
adds to what the fader or its automation gives and the sum stays in the
fader's range; between the 32-sample steps it moves in a straight line,
so a fast modulator sounds smooth.

`modulate {target, source}` does all of that in one undo step. `source`
is `lfo`, `random` (an LFO set to Random Steps), `macro` (a Macro's first
knob) or `follower` with `from`, the track whose level it follows. The
command uses the first rack on the target's track that has a Mod Out,
else the first rack named Modulators. If neither exists, it adds a rack
on a new channel named Modulators. It adds the module, cables it into
the first free Mod Out input and makes the route. A follower also gets
an In module and a send from `from`. When that rack would feed back
into itself, the command uses another Modulators rack, or adds one. That
happens when the rack already drives the track the follower listens to,
or already listens to the target, and each rack it adds that way comes
on another new channel named Modulators. A follower cannot listen to the track
it modulates, or to a track that track feeds. Without a depth the
command uses a quarter of a parameter's range, 6 dB, or 50 %. The source
starts at its module's defaults: set its knobs with `module.set {module,
params}` on the module the command returns (an LFO's `rate`, `shape` and
`sync`, a follower's `gain` and `threshold`; a Macro's `macro_1` sits at 0
until moved, so a macro changes nothing at first), and the depth with
`modulation.set`. For a macro, the result's `knob` is the knob that moves
the target.
`modulation.telemetry` reads each route's live offset and how far it
can move its target, and `engine.status` counts modulation steps that
had to wait for room in a block (`modulation_deferred`).

In the app, right-click a fader or pan, or a parameter's row in the FX
window's parameter tab, and choose **Modulate**: it lists LFO, Random,
Macro and a follower for each other track, and runs `modulate` with your
choice. It is greyed where the parameter cannot take modulation. A
modulated control shows how far its modulation can move it as a violet bar
beside it, and while the song plays, where it is now; drag that bar to
change how deep the modulation goes. A plug-in without its own parameter
descriptions lists its parameters in the FX window; those it lets you
modulate have a slider there.

A violet "~" says that something is modulated. It appears at the right of
a plug-in in the mixer and after its name in the FX window when one of its
parameters is, and after "fx" on
the track (in the track list and the mixer) when any plug-in in its chain
is. Selecting the track shows a **Modulation** row in the inspector: each
modulated parameter with its source ("Marram · Filter 1 Cutoff ~ LFO"), or
"5 routes" when there are more than four. Click a line to open the rack
window with that source picked. A modulated parameter's lane has a
**mod** button that does the same (with a short list when several sources
move it), and its title names the parameter first ("Filter 1 Cutoff ·
Marram"). On a fader, pan or FX parameter, the right-click menu's **Show
modulation source** takes you there too; clicking the violet bar only
changes the depth. The same menu's **Remove modulation** removes one
route, named by its source, and leaves the rack as it is.

A plug-in in a take's own chain (**Take FX…** on an item or a clip) can be
modulated the same way, from its parameter menu in the FX window. The
item's or clip's inspector then shows its **Modulation** row. The
parameter's lane is under the item's track, or, for a clip, in the MIDI
editor's lanes under the roll, with the band the modulation can add and,
while it plays, its value now. The modulation follows the take: it
plays while that take is the one heard, and the menu says "Modulation
idle: another take of its item plays" (or "its item is muted") when it
does not.

## Timing audio with hits and stretch markers

Items have two menus. Right-click an item for the everyday edits: cut, copy,
paste, duplicate, delete, consolidate, heal, split, mix to new track, the MIDI
editor and rendering through FX. The menu bar's **Item** menu has the rest for
the selected items: export, what the items follow when the tempo changes, audio
timing (hits and stretch markers), take FX and envelopes, and the takes.

Right-click selected items and choose **Consolidate items** to combine material
per track, including MIDI items on several tracks at once.
Audio and MIDI remain separate. Audio uses active takes and bakes their item
controls, timing, take FX and envelopes into a new WAV; track processing stays
live. Gaps stay silent. MIDI items on a track become one MIDI item, with gaps
left empty and overlapping notes layered; a single MIDI item with several takes
has its takes layered into one. Progress appears in the status line; all
results publish together in one undo step.
Select complete linked/warp bundles on matching lanes and groups. Undo retains
the original takes; the new media stays available to history and project saves.
Agents use `item.consolidate {items:[...]}` and follow the returned job with `job.get`.

**Heal splits**, beside Consolidate items, joins compatible audio pieces without
making a new file. Agents use `item.heal {items:[...]}`.
Select consecutive unchanged pieces from the same source on each track, including
any linked/warp peers. Healing keeps all corresponding takes, the outer fades and
the full source/warp mapping, removing generated internal slice fades. Source
settings and stored take FX must match; moved pieces, changed fades and nonlinear
envelope seams that cannot be restored need consolidation instead. Each track
becomes one item and the operation is one undo step.
Both menu entries are greyed when the selection cannot use them.

For items with several takes, **Item > Keep only the selected take** deletes
every take but the one you hear (click a take's lane to choose it) on each
selected item, in one undo step. **Item > Delete take** removes just the take
you hear.

Right-click selected items to render them through their FX, audio and MIDI
alike (MIDI plays through its track's instrument), in one undo step. **Render
with FX, replacing the audio** puts the result in place of the take you hear;
**Render with FX as a new take** keeps that take and adds the result beside it.
**Render with FX, deleting FX** replaces the take as well and then deletes the
effects the render went through: the take's and those on the items' tracks, so
they do not process the result again. Other items on those tracks lose the
track effects too. On the item you right-click, the take under the pointer is
the one rendered.

Dragging an item's edge trims that edge of every selected item by the same
amount, on any track and audio or MIDI alike; Alt on the right edge stretches
the audio items and trims the MIDI ones. Locked items stay as they are.

Right-click an item and choose **Split item at cursor**, or press S, to split
selected audio and MIDI items at the edit cursor. Items outside the cursor stay
whole; the menu's pointer position does not set the split point. Undo restores
the entire selection edit in one step.

**Item > Mix to new track** mixes the selected items into one new audio file,
as a buss would: each item plays through its track's effects, automation, fader
and pan, and the result goes onto a new track, created muted so it does not
double what is already playing. Unmute it (and mute or remove the originals)
when you want to hear it instead; this saves CPU and joins many files into one.
Only the selected items are heard, whatever the tracks' mute and solo say;
sends and the tracks' parent busses are left out. The new file runs from the
first selected item's start to the last one's end (effect tails beyond that are
cut) and is always a stereo WAV at the project's rate; the render dialog's
settings do not apply. Progress shows in the status line, and one undo removes
the new track. Agents use `item.mix-to-track {items:[...]}` and follow the job.

Select an item and choose **Item > Export…** to save its material to a file of
your choosing. An audio item gives a WAV of its source audio exactly as recorded
or imported: no gain, fades, effects or mixer processing, at the source's own
sample rate and channels (a 16- or 24-bit WAV source stays 16 or 24-bit; others
become 32-bit float). Only the part the item covers is exported: a trimmed item
gives its trimmed part, and one piece of a split item gives only that piece. A
looping item repeats its source as you hear it. Play rate and stretch markers
choose which stretch of the source is exported but are not applied. A MIDI item
gives a MIDI file of the notes it plays, starting at zero, with the tempo and time
signature at the item's start. The entry is greyed for an empty take; the status
line says where the file went. Agents use `item.export {item, path}`.

**Split item at prior zero crossing** moves the split back to the last point,
at most 100 ms before the cursor, where the item's audio crosses zero, which
avoids a click at the cut. If there is none, it splits at the cursor. It does
nothing to MIDI items. Linked items split together at the same point.

Select audio items and choose **Item > Detect hits** to show candidate
attacks. Drag a dim hit to create a stretch marker, or drag a solid marker handle
to change timing while retaining pitch. Hold Shift for a move off the grid. Item
edges stay pinned when the first marker is added. **Remove warping** returns to the
take's original scalar rate/pitch and leaves detected hits visible.

To put an anchor at a specific time, set the edit cursor there, select the
items and choose **Item > Add stretch marker at cursor**. It inserts a marker in each
selected audio item containing the cursor, without moving its timing. Drag the
marker to change timing later. Existing markers are not duplicated; MIDI items
are skipped. The command is one undo step and keeps warp peers together. As with
other warp edits, it needs nonlooped audio in Signalsmith pitch-preserving mode.
Agents can use `take.stretch.add {take, item_pos}` with `item_pos` in seconds
from the item's start; omitting `source_pos` preserves the current timing.

**Quantize audio** moves attacks to the current arrange grid. **Slice at hits**
splits without moving them and adds short fades. Both detect hits automatically
when needed; undo the timing edit first, then detection if desired. Agents can
also quantize slice positions, choose sensitivity/strength/swing, and merge hits
from several selected items. Several aligned drum-microphone items use one set of
hit times; warp bundles process their channels together to retain relative phase.
Select the entire bundle for further timing edits or use `audio.warp.detach` to
separate it deliberately. Gain, pan and FX remain independently editable.

Use nonlooped audio with pitch preservation and the Signalsmith algorithm. Linked
items must share start/end positions, rate and pitch. Remove warping before slicing.
Quantization that would cross hits or land on an item edge refuses with a hint to
choose a finer grid or lower strength. Slicing can leave faded gaps; it does not
invent sustained tails. The previous audio continues while “Preparing audio…” is
shown. Source preparation finishes before the new timing becomes audible.

## Racks

A rack is a modular patching space that plays into a channel. **View >
Racks**, the **Racks** toggle above the track list, or **Add rack** in a channel's
right-click menu opens the rack window: a tab per rack along the top (**+**
adds one on the selected channel) and the modules on a plain space below.
Each new rack starts with an **Out** module, which becomes its channel's
input. While that is all it holds, the space says **Add a module, or start
from a patch**: click either to open the browser on its modules or its
patches. Every rack's Out is also listed in each channel's input menu, so
any channel can take any rack's sound.

To play a Music Code instrument here, open the voice in Music, choose
**Make playable… → Add to rack…** and pick this rack. The new module
starts with no cables. Connect **Pitch**, **Gate** and **Velocity** from
a Notes module, then wire the player's left and right outputs to **Out**.
Try a slow modulation cable into one of the voice’s knobs. Right-click
the module and choose **Edit in music code** to inspect a strike or
change the sound. **Update voice** keeps the module in place. Disconnect
a knob before renaming it. [Ripple Loom](../demos/ripple-loom/) shows
how to use the same gestures for a live voice and a written answer.

For a glide, right-click the instrument module and enable **Per-voice
expression**. A held note follows the pitch cable. Connect the **Pressure**
input to play each note with its own touch, even when two notes share
the same key. The switch takes effect once all keys are up and the next control update runs.

To write a MIDI draft for a patch, choose the rack’s Notes module in
Music’s target menu. Choose its channel to add a part there, or pick
**on a new track** to route a separate part to the same module. **Write
notes** creates an editable MIDI item.

Middle-drag or hold Space and drag to pan; the wheel scrolls up and down,
Ctrl+wheel (Cmd+wheel on macOS) zooms at the pointer (10 to 400 %), and
Shift+wheel or a sideways wheel scrolls across. Home shows everything, Shift+Home zooms to the selected
modules and Ctrl+0 is 100 %. Zoomed far out, each module shows just its
name, so a big patch stays readable. Each rack remembers where you left it.

The browser on the left (the **Browser** button shows or hides it) has
two views. In **Modules**, pick a family such as **Clocks & rhythm** or
**Circuit parts**. Click a tag to narrow it down. Type a few words in any
order, or the short key from the [module reference](../../skill/generated/rack-modules.md).
For example, `tube` brings up Triode and `saw sync` finds the VCO by
its jacks. Double-click a module or drag it into the space. **Plugin…**
puts any CLAP or VST3 plugin in the rack as a module. Click it to open its
editor, or right-click a failed or disabled module to **Restart** or
**Enable** it.

**Patches** groups whole racks under *Yours*, *Generative*, *Instruments*
and *Effects*. Search for a module or tag such as `convolution` to find a
patch that uses it. Hover for a playing tip, then double-click or drag
the patch into the space. In an empty rack the patch uses the rack's
own Out and fits in view. Undo takes it away in one step.

The quickest way to add a module is to start typing its name over the
space, or double-click an empty spot: a list opens where the pointer is,
and Enter puts the module there. Drag a cable from a jack and let go on
empty space, and the module you pick from the same list arrives plugged
into it.

Drag a module by its body to move it, Ctrl+click, Shift+click or drag a
box on the space to select several, nudge them with the arrow keys
(Shift: finely), and Delete, Backspace or Alt+C removes them. Ctrl+C and
Ctrl+V copy and paste the selected modules with the cables between them (paste lands at the
pointer, in this rack or another, with plug-ins' settings as they were
when you copied), Ctrl+X cuts and Ctrl+D duplicates.
To keep what a sequencer or any module with pitch and gate outputs plays,
right-click it, choose **Capture notes to track…**, then a channel and a
length: the notes land there as a MIDI item, from the bar the playhead is
in, and Undo takes them away. While it renders, the status bar shows how far
it has got, with **Stop**; if you change the rack or that channel meanwhile,
nothing is added and the status bar asks you to capture again.
The notes stay linked to the rack. Open **Capture notes to track…** again
and choose **Linked captures…** to see what changed. Pick a take to refresh
it in one undo step. Hand-edited takes stay protected. Modules without note
outputs offer **Linked captures…** directly.

A rack's performance controls are its **Macro** modules: cable a Macro's
outputs to what you want to play, and the channel the rack feeds shows those
knobs at the top of its FX chain window (the **fx** button), named after
what they drive ("Filter cutoff"), with **Open** to go to the rack. Turn
them there, right-click one to automate it or to learn a MIDI controller,
and watch them move with their automation as the song plays.
In the mixer, that channel shows the rack as a line above its plugins,
marked **rack**: click it to open the rack. A rack that holds a Mod Out
module is a modulator for the track it lives on. That track's strip shows
it as a line marked **mod** in violet, the colour of modulation, which
opens the rack the same way. In the FX chain window the
rack shows those knobs; double-click it anywhere (or click **Open**) to
open the rack.
**Tidy up** in the space's right-click menu lays the rack out by signal
flow, left to right; with several modules selected, only they move. Undo
puts them back.
Hover a module, or select some, and their cables stand out while the rest
fade back.

Drag from a jack to another to connect them. Jack colours show what a jack
carries: audio, pitch, gates, control voltages and phase each have their
own colour, and a jack and its cables glow with its level. Drop a cable on a knob to
modulate it; the ring around the knob shows how far, and dragging the ring
changes the amount. Drag a cable off an input to move it, or drop it on
nothing to remove it. A cable that loops back is dashed: it carries the
signal one sample late. Right-click a cable to see what it reaches, type
its amount, or remove it.

Some modules' displays answer the mouse as well: drag or scroll on them to
change what they show (each drag or scroll is one undo step), and move the
module by its title instead.

Drag a knob up or down to turn it (Shift for fine), double-click to reset
it, and right-click it for **Show lane**, which adds an automation lane for
it under the rack's channel, or **MIDI learn…**: move a control on your
MIDI controller and click OK, and that control turns the knob (a small
dot marks it), which moves on screen as you turn it; right-click it again
to see the binding or remove it. Right-click a module to rename, bypass,
duplicate, randomize or delete it, to load one of its presets, or to **Show
source**. A **Notes** module's menu also chooses what it plays: **MIDI
input** (None plays its channel's keyboard while the channel is armed and
monitoring; Any or a named device plays that keyboard always, armed or not)
and **Plays track** (Home, the rack's channel, or another channel's MIDI
items and keyboard). Modules from your library (in the data folder's `modules`) can be
edited and saved there and then; a stock module offers **Make editable
copy**.

To keep a patch, right-click the space and choose **Save rack as
patch…**, or select some modules and choose **Save as patch…** from
a module's menu. It is listed under **Patches**, *Yours*: double-click it,
or drag it into the space, to add its modules to the rack you are looking
at, and right-click it to delete it. **Load patch…** in the space's
right-click menu opens the Patches view. Right-click the space and choose **Add
module…** to pick a module from the column and put it where you clicked.

### Three ways into the stock library

The **Patches** dropdown separates **Generative**, **Instruments** and
**Effects**. Open each example on a fresh rack so its Out starts free.
Search the Patches tab for a module name to find examples that use it.
Hold the pointer over a patch for its wiring count and a playing tip.

- **Listen for a theme.** Open **Bellwether** and press Play. Watch Phrase
  Watch as the tune moves. A drum hits when the four notes come back in
  any key. The rim answers their mirror image and a bell marks the tune
  backwards. Paint a new interval pattern on Phrase Watch, or Shift-click
  its display to copy the last phrase. Try routing Mirror to the bell too.
  For a longer form, **Paper Theatre** plays an 80-bar score. Change a
  card in Cue Sheet and use Cast to decide who enters in each scene.
- **Draw an instrument.** Open **Ink Wash**. Play MIDI on the rack's
  channel and move the mod wheel. Zoom in on Wave Sketch, drag across a
  cycle, then undo the stroke. The two shapes are the endpoints of the
  sound you are playing. Try modulating Morph from a slow LFO.
- **Build an amp.** Open **Copper & Pine** and send a guitar or a synth
  from another channel to its In. The signal enters on the left. Follow
  the two Triodes through the coupling capacitor and Tone Stack to the
  transformer and speaker. Decrease the capacitor value to cut bass
  before the next stage clips. Both stages draw from one Power Supply.
  Turn Sag up and listen to a chord immediately after a loud attack.
  The Rail and Draw cables are part of the sound. Try a Poly Meter on
  the supply or an extra Trace Scope across a stage.

For a small patch of your own, connect **Necklace** Gate to **Guided
Walk** Clock, then connect its Pitch and Gate to **Wire** Pitch and Pluck.
Connect Wire Out to Out L and press Play. Change the length of the
necklace. For overlapping notes, put **Voice Pool** between Guided Walk
and Wire. It remembers a pitch for each ringing string. The
[patching recipes](rack-recipes.md) build on this idea and show how to
capture four parts of a score as editable MIDI.

### Rate and signal levels

All stock modules and factory presets start at the project sample rate.
Triode, Diode Pair and FM Operator each have a **4x** switch for heavier
processing. To oversample a chain of simple transfer curves, open
**Split Rail**. Its middle band goes from **4x Send** Bus through **Draw
Curve** to **4x Return** Bus. Connect Send Dry to Return Dry too. This
keeps a matched copy for the Mix knob and passes it through if the two
switches disagree. Enable both **4x** switches to hear the result.

At 4x, each voice takes four channels for successive samples. Send takes
the first four voices. Only use stages that process each sample in
isolation and keep all the channels in order. Put filters, delay lines,
feedback and voice mixing outside this pair. When adding voices or
bringing feedback up, start with the fader down. A poly cable into Out
sums every voice.

### Playback and loops

Patches driven by song time wait for Play. The status bar gives a
reminder when stopped. A clock cable can take over from the song clock.
Instruments need notes from the selected source. Effects need a send.
Pressing play, or moving the playhead while playing, starts every module
afresh, as plug-ins are reset there: an LFO starts its cycle again from
its offset, a delay or reverb drops its tail, a filter its ringing, a
cable patched back into the rack (feedback) starts from silence, and a
knob you just turned is at its new value at once instead of still
gliding. So the rack sounds the same from a given point on every play and
in every render, whatever it played before. A loop going round does not
restart them: an LFO runs on and tails carry across the loop point. While
the transport is stopped a rack runs on as it was.

### Routing between racks and channels

A rack sends audio both ways. Its Out modules are channel inputs, and an
**In** module takes sends, and the rack becomes an effect. Send a track to
it in the routing matrix (**View > Routing matrix**), where each In module
is a column named after its rack ("Shimmer » In 1"), next to the rack's
channel. A double click on a cell sends; the level, pan, tap and channel
controls work as for any send. A rack's own channel, and any track that
channel feeds, can't send into it, since that would feed back. A **Notes** module plays its channel's
MIDI (or another track's, or a MIDI input's) as pitch, gate and velocity
cables, a voice per note; **Transport** gives the song's clock. A plugin
module's own parameters take cables too: drop a cable on the module and
pick a parameter from the list (type to search). It modulates the
parameter around where its knob stands, half the range each way at first.
The cable ends in a small socket on the module's top edge: hover it to see
the parameter, and drag it up or down to change the amount. Only CLAP
plug-ins take modulation, third-party ones too, when their parameters accept
it; a VST3 plug-in's list says so.

A track has one input: audio, MIDI or rack. Choosing one replaces the previous
input. The input menu starts with **No input**, which clears any selection;
audio inputs, MIDI devices and rack Outs follow in separate sections. When a
selection-wide audio or MIDI choice replaces rack Outs, the status line names
the affected channels.

To play a rack from a keyboard, select the keyboard on another channel,
arm it and turn monitoring On (Auto listens while stopped or recording).
In the routing window's MIDI tab, send that channel to the rack's Notes
module. Keep the rack's Out selected on its audio channel. Arm the MIDI
channel to record notes; arm the rack channel to record the sound as WAV;
arm both to record both in the same pass. A new channel starts with the
monitor mode set in Preferences. Arming or changing monitoring while the
song plays keeps timeline notes sounding; held keyboard notes end when
that keyboard stops being heard.
Deleting a rack's channel deletes the rack too, unless another channel
still hears it (its input is the rack's Out, or a Note Out plays into it):
the rack then moves to that channel and keeps its name.
`module.set {device: null}` removes an explicit Notes device (`""` listens
to every MIDI input, like `"*"`), and `source: null` returns Notes to its
rack's home channel.

Older files with multiple inputs keep the rack input first; otherwise MIDI
when the track has a main FX chain, otherwise audio. A load warning names
each affected track and the dropped input, with recovery advice. Files from
2.8 or earlier whose keyboard selection had disconnected an unambiguous rack
Out reconnect that Out and drop the MIDI input, with the same warning. Other
MIDI-only selections stay MIDI. When multiple rack Outs are unrouted, a
warning asks you to choose the intended Out in the channel's input menu.
Reconnections that would create feedback also retain MIDI with a warning.

Your own modules live in the library folder, and the project you save
keeps a copy of each one it uses beside it (in `modules`), as it keeps its
media, so the project sounds the same on another computer. Rack presets
(saved in the data folder's `rack-presets`) hold a group of modules with
their cables and settings, and the source of your own modules too.
If a project copy cannot be loaded, opening the project reports the source
problem and whether a library version is used instead or a type is unavailable.

Agents can do all of this through the MCP tools: build a patch in one
step (`exec {"command": "rack.patch"}`), listen to it as numbers
(`exec {"command": "rack.probe"}` reports pitch, levels, gate rates and the
notes a sequencer plays), write and edit modules
(`exec {"command": "module.write"}`, `exec {"command": "module.edit"}`; the
modules playing one are rebuilt at once), save and load rack presets,
automate knobs and bind
them to MIDI controllers (`exec {"command": "module.learn.set"}`).

## MIDI controllers

Right-click a track's fader, pan, mute, solo, polarity, mono, arm or
monitoring button, in the track list or the mixer, and choose **MIDI learn**,
the first entry of its menu. The pan menu offers **Pan** in pan mode, **Pan left** and **Pan right** in
dual mode, **Pan** and **Width** in width mode, and **Gain compensation** in
every mode on channels and busses. The positions follow knobs with soft
takeover; compensation learns as a toggle.
Move the knob, fader or button on your controller, then click OK. Each track
can have its own knobs, so a controller with eight faders can drive eight
tracks. A VCA's fader, mute and solo in the mixer learn the same way. The
same works in the routing matrix: right-click the level, pan, mute, polarity
or a tap button to bind it on every selected send.

These bindings are saved with the project and undo like any other edit. The
menu shows what a control is bound to ("CC 7 · ch 1"); open the dialog again
and click **Remove** to free it.

- A fader or pan follows a knob (CC mode Absolute), or an endless encoder in
  one of the three Relative modes. With **Soft takeover** on, the knob only
  takes over once it reaches the current value, so it never jumps.
- A button flips on each press: a pad (a note) always does, and a CC button
  does in Toggle mode, the dialog's default for buttons. In Absolute mode a CC
  button holds it on while pressed (127) and off when released (0).
- Monitoring steps through off, on and auto; a send's tap button selects
  that tap.
- Moving a bound control records automation like moving the control itself.

Plug-in parameters learn from the **MIDI** button in the FX window, and any
action from the actions list (`?`, then Ctrl+L). Some actions follow a knob
instead of running once per press: the selected tracks' volume and pan, the
master volume, the playrate, the last touched plug-in parameter, and
**Routing: last touched send (MIDI CC)**, which moves the level or pan of the
send you moved last in the routing matrix. For the volume, pan and playrate
actions the dialog offers **Soft takeover** too, as it does for a fader (the
last touched parameter and send always take over softly). Action bindings
are your own settings, shared by every project.

### Hardware MIDI output device status

`engine.start` opens available MIDI destinations alongside inputs. Inspect
`engine.inputs.midi_outputs` for names, and `engine.status` for
`midi_output_warnings`, `midi_out_dropped` and `midi_output_latency` (signed
frames, audio output latency minus MIDI output latency). A busy device is
skipped while audio keeps running; close the application using it and restart
the engine to retry. Device topology changes are advisory and require an
explicit restart to adopt the new set. `midi.inputs.get`/`midi.outputs.get` show
per-port settings and warnings. Opening outputs alone sends no music; add
hardware routes in the routing window.

## Sync

A project has a timecode of its own, Steppe can follow another machine,
and it can send MIDI clock and MTC to other devices.

### Project timecode

**Project > Timecode…** sets the project's timecode: its frame rate (23.976,
24, 25, 29.97 drop-frame, 29.97 non-drop or 30 fps) and its start, the
timecode at the project's first beat (01:00:00:00 is common for picture
work). New and older projects use 30 fps from 00:00:00:00. Type the start
as HH:MM:SS:FF (with `;` before the frames in drop-frame) and press Enter.
The setting is saved with the project and undoable, and timecode sync and
LTC output use it.

### Following another machine (sync)

Steppe can follow a master: a drum machine or another DAW sending **MIDI
clock**, a video deck or DAW sending **MTC**, or a tape machine or video
system sending **SMPTE LTC** as audio. Right-click the tempo button in the
transport bar and choose the source; **Sync settings…** in the same menu
(or Transport > Sync settings…) chooses where it arrives:

- **MIDI clock** and **MTC** arrive on a MIDI input: choose it in **MIDI
  input**.
- **LTC** arrives on an audio input: choose the channel in **LTC input**.

When the master plays, Steppe starts at the same place and follows it
by changing its playrate slightly, with the pitch kept, so it stays with
the master even if their clocks differ. When the master stops, so does
Steppe; when it jumps, Steppe jumps too. With MIDI clock, **Follow the
master's tempo** plays the project at the master's tempo (a 126 bpm master
plays a 120 bpm project 5% faster); without it, only Start, Stop and Song
Position are followed. MTC and LTC positions use the project's timecode
(Project > Timecode…): a master at 01:00:10:00 plays a project that starts
at 01:00:00:00 from its tenth second. **Offset** moves Steppe later
(positive) or earlier against the master, and **When the signal stops**
either stops at once or keeps playing for a few frames, for signals with
gaps.

The tempo button shows **EXT** above the tempo you hear. The number turns
green when locked to the master, the design's accent colour while catching
up, and red when no signal arrives.
The project's own playrate is not changed, and renders are unaffected.
You can record while following: takes are placed where the master was.
While following, Steppe processes the whole project live, as when
monitoring an input, so very heavy projects may need a larger buffer.
When it follows the master's speed (MTC, LTC, or MIDI clock with Follow
the master's tempo), audio items play through the time stretcher, which
sounds very close to, but is not exactly, normal playback.

**LTC output** (off until you turn it on) sends the transport's timecode as
LTC on an output channel you choose (it replaces anything a master sends to
that channel), so a tape machine, a camera or another DAW can follow
Steppe. The timecode is the position of the audio leaving with it, so
plug-in latency does not put it early. If the chosen channel is not on the
current device, LTC goes to the device's last output instead, and the
dialog says so; your choice is kept for when the device has it. It is
silent while the transport is stopped.

Real devices' timing has not been measured on every system yet.

### MIDI clock and MTC to other devices

A drum machine, sequencer or video system can follow Steppe over a MIDI
output. In the routing window's **Hardware MIDI** tab, right-click the
output's column header: **Send clock**, **Send transport**, **Song Position
Pointer**, **MTC** and **Clock while stopped** (once Send clock is on) turn
each on or off, beside **Reset notes on stop** and **Timing offset…**. An
output that is sending clock shows a small clock before its name. An agent
sets the same with `midi.outputs.set`, one output at a time, for example
`{"port": "Interface", "clock": true, "transport": true, "spp": true}`:
`clock` sends MIDI clock while playing, `transport` Start, Continue and
Stop, `spp` the song position (so a device starts mid-song in the right
place), `mtc` MIDI time code at the project's timecode, and
`clock_while_stopped` keeps the clock running at the tempo while stopped.
`offset_ms` moves that output's MIDI later (or earlier, negative) to suit
the device, notes and clock alike, and `enabled: false` silences the output.
An offset earlier than the audio's own latency delays all audio by the
difference (`lead_ms` shows it), so the clock still lands on time.
The port is the output's name as `midi.outputs.get` lists it (any letter
case, as long as only one output matches). Clock and MTC are off until you
turn them on, and the settings are kept with your preferences, also for a
device that is not connected now.
The messages are timed with the audio you hear, so plug-in latency does
not put them early; nothing is sent during a count-in, and an output on
the device Steppe follows (Transport sync) does not get its own clock
back. `midi.outputs.get` and `engine.status` show what each output sends
and how many messages went out.

## The clip launcher

Besides its timeline, a channel can hold **clips**: short pieces of MIDI or
audio, each in a **scene**. A scene is a column of clips you can play
together, a section of a song before it has a place in the arrangement.
`scene.add` makes a scene, and `clip.add {track, scene, notation |
audio_file | midi_file | item}` makes a clip, from notation, a file or a
copy of an item. A MIDI clip's length is in beats and follows the tempo;
an audio clip's is in seconds and plays at its take's own rate. A clip
loops by default (`mode: once` plays it once), and a loop window can
repeat part of it. `item.add {clip}` lays a copy of a clip on the
timeline.

### The launcher pane

**View > Clip launcher** shows the pane between the track panel and the
timeline; it opens by itself in a project that has scenes. Each scene is a
column, each channel a row, so a clip sits beside its track's controls.
Drag the pane's right edge to widen it; dragged all the way, it takes the
whole view and the timeline hides until you drag it back. Its width, and
whether it is shown, are kept with the project's view settings.

Above the columns, **Stop all** silences every clip and **Arrangement**
returns every track to the timeline. Each scene's header has a ▶ that
launches the scene; double-click its name to rename it, drag it sideways
to reorder the scenes, and right-click it for Rename, Colour, Insert at
playhead, Insert at end, the two checks for how scenes are laid, Lay out
scenes… and Delete (all described below). The **+** after the last scene
adds one; until you name it, it shows as "Scene" and its place, such as
"Scene 4".

Stop all, Arrangement and Capture sit in one row. In a narrow pane they
show as small symbols (a square, two bars and a dot); rest the pointer on
one and the status line names it.

**Capture**, after Arrangement, records what you launch the way the record
button records audio. Click it so it lights, then play and launch clips and
scenes. When you stop (or seek, or change the loop) the performance is
written onto the timeline as items, in one undo step, and Capture stays lit
for the next take; click it again to finish and turn it off. If every track
stayed on the arrangement, nothing is written. Once the take is written with
the transport stopped, every track goes back to the arrangement, so pressing
play plays what you just recorded rather than the clips again. Capture also
lights when an agent is capturing; clicking it then finishes that capture
and writes it.

If the performance can't be written (a locked item is in the way, say),
Capture goes dark and the status line says why. The performance is kept, and
the Capture button shows it with its dot in outline (hover over it for what is
kept and why): fix what it names, then click Capture, and it is written before
Capture lights again. If it is refused again, the status line says so, and one
more click tries once more and, if it still can't, discards the performance and
starts a new capture.

If the audio engine stops while you capture with the Capture button (Stop
audio, Restart audio, a new device, or the device restarting), the take so far
is written to the timeline and the status line says so; Capture goes dark until
you click it again. A capture an agent started is not written at a stop: its
take is kept, and the Capture button shows it with its dot in outline. Click
Capture to write it; Quit, New and Open write it first too. If you
undo a written take and then click Capture, a new capture starts; the undone
take stays undoable until the new one begins, and the status line says when it
is replaced.

To put a scene into the song, drag its header onto the timeline: it lies
from the bar you drop it on, for as many whole bars as its longest clip
needs, with a marker showing where while you drag. **Insert at playhead**
and **Insert at end** in its menu do the same from the next bar line at the
playhead, or after the last item or section. Each makes a section named
after the scene. Two checks in the same menu say how the clips are laid,
for a drop too: **Follow the song's key and chords** lays the MIDI clips so
they sound in the key and chords of the song where they land (unchecked,
each clip keeps its own Follow, set in its inspector; following only the
key, or forcing a clip to play as written, is set there per clip), and
**Write harmony to the context track** writes the clips' own key and
chords onto the context track under the new section, unless the track
already has points there or the clips disagree about the key or chord at
some point (the status line says which). The project remembers both, and
recalling a screenset leaves them as they are. **Lay out scenes…**
lays several scenes one after the other: tick the scenes you want, set each
one's bars and the bar to start from, and choose **Lay out**. Each
scene's bars start at what its clips need where it would land, and follow
the scenes before it as you tick and change them, until you type a scene's
bars yourself. If it can't
be done the dialog says why, marks the scene it is about with a red dot,
and keeps what you entered. The other way round, right-click a section in
the ruler and choose **Capture as scene** to make a scene from the items
inside it.
When one of these cannot be done (items already lie in the way, a scene has
no clips, a section has two items on one track) the status line says why. It
names the clips, items, tracks, scenes and sections involved; one without
a name is called by where it is, such as "Scene 4", "Bass's clip in Verse"
or "Keys's item at bar 5". A clip without a name shows no name in its cell,
since its row and column already say its track and scene.

In a cell, no click does two things:
- a clip's ▶ launches it; a click on the clip's body selects it (Ctrl adds
  more) and a double-click opens it: a MIDI clip in the piano roll, an
  audio clip in the same pane as its waveform with its envelope lanes;
- on a track with clips, an empty cell's small square stops the track; a
  click elsewhere in the cell selects it, and a double-click makes an empty
  one-bar MIDI clip there and opens it.

A clip shows its notes or waveform under its name. While it plays, its ▶,
its outline and a line along its foot that shows its progress turn green;
a clip waiting for its quantize boundary has a dashed outline. A scene
whose clips all play has its header outlined. The narrow **Arr** column at
the right has a dot per track, lit while the track follows the
arrangement; click an unlit dot to return the track. While a clip holds a
track, the track's items on the timeline are dimmed.

Drag a clip to another empty cell to move it, with Ctrl to copy it; an
occupied cell refuses it. Drag a clip onto a channel's lane to lay a copy
on the timeline, or an item into an empty cell to make a clip from it.
With several items selected, each one makes a clip on its own row, kept
at the same distance from the item you hold, as when you move them.
Several items on one track go into that scene and the ones after it, in
the order they play: the first into the scene you drop on, the next into
the one after it. One undo takes them all back. Every cell they will
fill is outlined while you hold them; cells scrolled out of view are
counted in a small "+2"-style tag at the pane's edge. If any of them can't go (its cell is
taken, its row is not a channel, it would fall off the track list, there
are not enough scenes after the one you drop on, or it is on a hidden
track or in a closed folder), none is made and the status line says why.
Right-click a clip for Rename, Colour, Mode (loop or once), Quantize,
Duplicate, Lay on timeline at playhead, Take FX… (the clip's own effects,
which play whenever the clip does) and Delete; Delete on the keyboard
removes the selected clips. Ctrl+C copies the selected clips; click an empty
cell and press Ctrl+V to paste them there, laid out as they were. Ctrl+X
marks clips to move, and the next paste moves them. Copied clips stay in
their own project: after you open another one, there is nothing to paste. The inspector shows a selected clip's name,
colour, length, gain, fades (an audio clip's), mode, launch quantize, Follow and mute. Follow (key or
chords) maps the clip's notes onto the song's key or chords, when it is laid
and when it is launched; it needs a key at the clip's start. When you lay a clip or a
scene on the timeline, its notes are laid as written and the status line at
the bottom says how they sound: "Bass follows: sounds in D minor, +2" for a
clip that follows the song's key, or "Keys is laid as written: its key C
minor differs from D minor at bar 21" for one that doesn't, under a
different key ("its chord Am differs from F at bar 5" in the same key over
another chord). A Capture take laid under a different key or chord says so
the same way. A clip with its own key
shows it in the corner of its cell ("Dm", "G dor"), with "→" before it
when the clip follows. The pane draws a clip dimmed when launching it
now would be refused: an audio clip with take FX or take envelopes while
the master playrate keeps the pitch (or follows MIDI clock), a clip
whose audio didn't fit in memory, a frozen track's clips, or a clip
just added while audio is being prepared (it stays dimmed until the
audio is ready). A scene's
▶ is dimmed when the scene can't launch: nothing in it can play, or a
clip it would start with the rest is refused. A refusal that depends on
the transport, such as the engine not running, is not shown. A click
still asks, and the status line says why.

In the piano roll a clip starts at its own bar 1, and its end is marked
"end", with the time after it shaded. It has no place in the
song, so it keeps the key and chords it was written against, and the roll
shows those: the key button names its key, its chords are in the strip over
the roll (keys in a row under the chords), and the rows follow its key and
the note names its key and chords. Drag a chord or key along the strip to move it (with Alt, a
chord is copied). Right-click the strip
to set its key (**Key…**), add a chord, remove one, take the song's key and
chords at the playhead, or clear them; double-click a chord to change it.
Without a key the key button is off. While the clip plays, the playhead
shows where.

An item laid from a clip that follows keeps the clip's key and chords, and
its notes stay as written: they sound in the song's key (or chords) under
the item, so they move when you change the song's chords later. The item
shows "→D" (the key it was written in) in its name bar. To make a part you
wrote on the timeline follow the song from now on, select its item and set
**Follow** to Key or Chords in the inspector (or **Follow the song's key**
in the Item menu): it takes the song's key and chords under it as its own,
so nothing changes until the song does. **Bake** (or **Bake into notes**)
writes the notes as they sound and stops following. A key or chord change
on the ruler says in the status line which items followed it ("Bass and
Keys follow the new key at bar 9: G major"). In the piano roll such an item
is drawn where its notes sound, with the written pitches outlined;
**Written** shows the notes as written instead. The strip shows the song's
chords and, under them, the item's own ("take"), which you edit as a
clip's. With the key button lit, dragging a note steps it by the scale's
degrees, as it sounds. (Playback doesn't follow yet: for now an item plays
its notes as written, though the roll and the item's thumbnail show where
they will sound.)

Notes outside the key at their place are outlined in amber, and the roll's
title counts them ("3 outside A minor"). That is how you see a clip laid into a song in another
key without following: its notes play as written, and the ones that clash stand out.

An audio clip opens in the same pane, as its waveform: time in seconds
from the clip's start, its end marked, and under it the same **Lanes**
menu and envelope lanes as a MIDI clip's (the take's volume, pan and mute,
and its effects' parameters), placed in seconds. Points snap to a grid of
seconds that gets finer as you zoom in; **Snap** turns it off. The key
button there is
the clip's key: click it to set one, remove it, or take the song's at the
playhead. The pane doesn't edit the audio itself.

### Playing clips

A track either follows the arrangement or plays one of its clips.
`launch.clip {clip}` starts a clip on its track. `launch.scene {scene}`
starts every clip of a scene together, on the same beat. Tracks with no
clip in that scene keep playing what they play. `launch.stop {track?}`
silences a track's clip, and `launch.arrangement {track?}` returns a
track to the timeline. Without `track`, they act on every track a clip
holds.

A launch takes effect at the next quantize boundary: the clip's own
`quantize`, else the project's `launch_quantize` (a bar by default).
With `none` it happens as soon as the engine can still take it: about one
audio block ahead for a track the audio callback runs, about 0.2 s for
the others. Launching a clip while stopped starts playback with it from
the play position. A track whose clips have take FX with latency waits
that much longer, so the clip is still heard on its boundary. At the
switch, notes still sounding end and audio crossfades over 5 ms. Returning to the arrangement does not restart a
note already under way: it sounds from its next start. An audio clip can
fade in and out on every pass (`clip.set {fade_in, fade_out}`, in seconds,
with the same shapes as an item's fades; in the inspector, **Fade in** and
**Fade out**, each a length and a shape, and the clip's cell shades the faded
part as an item's fades are shaded). Its own fades replace the 5 ms
switch: a launched clip with a fade-in starts with its own fade, and a
clip launched away during its fade-out finishes that fade-out, overlapping
the incoming clip by up to the fade's length. A clip keeps its
place against the bars, so relaunching a loop of whole bars stays in
phase.

A clip's take FX and its take envelopes play as they do on the timeline
(`fx.add {take}`, `env.add {take}`), and an instrument in its take FX plays
its notes. The take's envelopes run from the clip's start, in beats on a
MIDI clip and seconds on an audio one, again on every pass, and so do the
envelopes on its take FX (`env.add {fx}`). Effects start afresh at each
launch, and their tail is cut when the track switches away.

`launch.state` tells what each track with clips plays as you hear it:
`arrangement`, `clip` (with its position in the clip), `held` (a `once`
clip that has finished, silent until the next launch) or `stopped`. It
also shows what each track has queued, and for a clip that plays or is
queued, `followed`: what it follows by (`none`, `key` or `chords`).

### Capturing a performance

`launch.capture {on: true}` starts keeping what you launch; `launch.capture
{on: false}` stops, at once, or with `quantize` (`"bar"`, `"beat"`, …) on
that grid's next line, so the performance ends on the bar. The Capture
button, turned off while playing, ends it on the project's launch quantize
and commits it there. `launch.commit` then writes the performance onto the
timeline as ordinary items, in one undo step. A capture not yet committed is
kept when the engine stops or the audio device restarts or fails: a running
one ends there, `engine.stop` (or the device's event) says so, and
`launch.commit` still writes it, with the engine stopped or started again.
A new capture replaces it once it begins, and `launch.capture` says so.
Undoing the commit makes the capture uncommitted again while it is kept, and
`engine.stop` names an uncommitted one each time it is called. It is
laid out as it ran:
from where the capture began, each launch as many seconds later as it was
heard, even if the transport loop jumped back meanwhile. On each track that
played a clip or was stopped, those stretches replace what the timeline had
there; tracks that stayed on the arrangement are left alone. Each clip
becomes copies of its takes, starting where the clip was in its loop, with
the 5 ms switch crossfades as item fades, and an audio clip's own fades on
the items where its passes start and end. A clip still fading out when the
capture ends is laid to the end of its pass, as you heard it; on that
track the items under that tail are removed and the next one starts with a
5 ms fade-in, and the commit's reply ends there. When an
item's fades cannot say what you heard (the capture began inside a clip's
fade-in, the loop jumped inside a fade, or a switch cut short a fade-out),
the commit is refused with `launch.commit.fade` and the performance kept:
set the clip's fades to 0, or capture it again. MIDI is copied, so editing the
items leaves the clips alone; `launch.commit {pooled: true}` shares it
instead. Stopping, seeking or changing the loop ends a capture, and
committing again writes the same performance over itself. Removing a clip
while it plays returns its track to the arrangement, and a capture keeps
that as you heard it: the clip up to there, then the arrangement. The
commit then refuses, naming the removed clip and keeping the capture; undo
the removal and commit again.

The render dialog's **Plays** row chooses what a mix or stems render plays:
the **Arrangement**; the **Last capture**, exactly as you heard it, on the
version it played on (the dialog says "As heard", or why not, before you
render); or the **Launcher** as it plays now, from Start to End. A
performance render plays once over its own range, and its file name gets
" performance" added to the mix's or the stems' name, which you can change
(a name you type stays when you switch between Master mix and Stems). If
the last capture changes while the dialog is open, the dialog shows the new
one. Last capture's range shows the bars it covers and how long the file
runs; a capture that went round a loop says "looped", and its file is longer
than those bars because it plays each time round. While the arrangement is chosen
and a clip is playing, the dialog says the clips playing now are not in the
render. An agent can render a performance too: `render.mix` (or
`render.stems`, `render.dry-run`, `render.queue.add`) with
`performance: "captured"` plays the capture as it ran, on the version it
began on, and says whether that is what you heard (`as_heard`, with the
reasons it is not: an edit or a playrate change during it, live input, a
dropout, a failed plug-in, an engine stop, or a start after playing
began). `as_heard: true` refuses a render that would not be. A
`captured_performance` object renders as given, and
`{from: "launcher", start_beat, end_beat}` renders what the launcher plays
now over that range. Launched clips follow the master playrate, audio
ones time-stretched when it keeps the pitch (with take FX and take
envelopes too, which then process the stretched audio). A launch then
lands at least about 61 ms ahead, plus the take FX latency, while its
stretcher gets ready (anything launched on that track meanwhile lands
after it), and a launch pressed while a playrate change takes effect, or
queued before it and not yet begun, can land a boundary later. A capture
runs under any playrate and through changes to it, and the commit plays
the same song positions, not the same durations, at another rate. While
the playrate keeps the pitch, a capture over launched audio, or over a
switch that cuts the arrangement's audio, renders exactly as you heard
it (`render.mix {performance: "captured", as_heard: true}`), but its
commit does not play that audio back exactly: the stretcher played it
with a history the committed items do not share. The commit says so
(`launch.commit.stretched`, and the Capture button's message names the
tracks).

A rack's Notes module that plays a track's notes follows that track's
launches: it plays the clip, falls silent when the track stops, and
plays the timeline again with the arrangement. The track's MIDI sends
carry the clips too.

A frozen track plays its print: `launch.clip` refuses its clips
(`track.frozen`), and the pane draws them dimmed, and `launch.scene`
skips them.

### From scenes to a song

A scene is a section of a song before it has a place in the arrangement.
`scene.insert {scene, bars}` lays a scene's clips on the timeline, one item
per track, starting at a bar (`bar`, or `at` in beats; the default for
`arrangement.build` is bar 1) and lasting `bars` whole bars, and marks the
span as a **section** named after the scene. A `once` clip lasts its length
(or the span, if shorter); a looping clip lasts the span, as one looping item.
`arrangement.build {sequence: [{scene, bars}, …]}` does that for a list of
scenes in turn, a scene as often as you like. `scene.capture {region}` goes
the other way: it makes a scene, named after the section, from the items that
lie inside it, one clip per track. Each is one undo step, and none of them
changes the audio or the sections that were already there.

They copy the MIDI, so editing a clip afterwards does not change the items it
made (`pooled: true` shares it instead), and they refuse rather than guess:

- a scene with no clips (`scene.empty`);
- items already lying in the span on a track that would get a clip
  (`scene.insert.occupied`: nothing is overwritten, trimmed or split);
- a clip that repeats at something other than its content, such as a gap after
  its notes (`scene.insert.period`; not laid out yet);
- for `scene.capture`, a track with several items in the section, an item that
  crosses the section's edge or starts after its start, or a section with no
  item (`scene.capture.items`, `.edge`, `.offset`, `.empty`). Items on a master
  are skipped with a warning. An audio item's fades go to its clip and back;
  a looping audio clip with fades goes on the timeline as one item per pass.

When you write notation into a clip with `midi.write`, the clip keeps its
length: notation longer than the clip is kept but does not play, and the
command warns (`midi.beyond_length`). Lengthen the clip first with `clip.set
{length}`. `session.describe` lists every scene with its clips, their length,
mode, loop, quantize and gain.

## Rendering

**File > Render…** opens the render dialog; **File > Mix** renders the mix
straight away with the project's render settings; its progress and the file it
wrote show in the status bar.

### One set of settings per project

Each project keeps one set of render settings. They are saved in the project,
belong to its branch and can be undone like any other edit. The dialog opens on
them and writes them back only when you press **Render** or **Add to queue** and
something changed; that change is one step in the history, *Render settings*.
Closing the dialog without rendering keeps the project as it was. File > Mix and
agents' renders use the same settings, so what you set up in the dialog is what
they render.

What a project leaves unset comes from **your default**: **Save as default**
stores the dialog's settings for every project, and values that come from it
are drawn in the quieter ink. If your default cannot be read (its file was
damaged or its permissions changed), the dialog says so and the Preset list
offers nothing until you click Save as default again. **Presets** are named settings of your own, plus
read-only factory presets: WAV 24-bit, a streaming master (−14 LUFS, −1 dBTP),
a CD master (16-bit 44.1 kHz with noise-shaped dither, −1 dBTP), a podcast MP3
(−16 LUFS), stems for mixing (24-bit, mono tracks as mono) and a game loop
(Ogg Vorbis, seamless). Choosing a preset loads it into the dialog; Render
writes it to the project. A preset of yours whose file was damaged is listed as
*(damaged)*: choose it, then **Delete preset**, or save a preset under its name
to replace it. Presets and your default are kept in the data folder
(`render-presets`, see *Where Steppe keeps its files*).

### Sources and ranges

- **Master mix** renders the main master. With more than one master, a list
  under it chooses which masters to render, each to its own file named after
  the master (`-{track}` is added to the file name unless it already has
  `{track}`). **Stems** renders each checked top-level
  track to its own file, isolated (no master processing) or through the
  master, after the fader, before it or before the effects; *Skip silent
  stems* leaves out tracks that stay below −90 dBFS. **Regions** renders each
  region, with *Handles* adding seconds before and after it. In **Matrix…**,
  choose which tracks and masters to export for each region. Move with the
  arrow keys and toggle an output with Space or Enter.
- **Version** renders the current mix, another branch's head or an earlier
  version from the history, for this render only. Every result names the
  branch and version it came from, and its menu offers *Branch from this
  version* to start a branch at that mix.
- **Range**: the entire project (to the last item's end), the time
  selection (the range drawn on the ruler, also the loop, whether or not
  looping is on), or a custom start and end, written as bar, beat and
  thousandths as the transport shows them (`3.1.000`; `3` or `3.2` will do),
  with the time beside each. A **tail** renders seconds past the end for
  reverb and delays; *Cut silence at the end* trims what is left quiet.

### Files and formats

All renders go to **one folder for every project**, shown in the dialog with
**Choose folder…** and **Open**. The **file name** is a pattern: **Tokens…**
inserts `{project}`, `{version}`, `{branch}`, `{track}`, `{region}`,
`{date:YYYY-MM-DD}` and the others, and a `/` makes subfolders, so
`{project}/{project}-v{version}` keeps each project's renders in a folder of
its own. **If the file exists** chooses Overwrite, Add a number (`-2`, `-3`…),
Skip, or Ask, which lists the existing files before rendering.

Each render can write up to four files of the same audio (**+ Output**): WAV
(16 or 24-bit, or 32-bit float), AIFF, FLAC, MP3 (constant or variable bit
rate, with a gapless header) or Ogg Vorbis, each with its own bit depth,
dither (TPDF or noise-shaped) and sample rate. Later outputs whose extension
repeats get a suffix (`mix.16.wav`) unless you give one.

### Loudness and delivery checks

**Loudness** normalizes to an integrated (LUFS-I), short-term or momentary
loudness, a sample or true peak, or RMS, with targets for the usual platforms
(−14 LUFS for Spotify and YouTube, −16 for Apple Music and podcasts, −23 for
EBU R128, −24 for ATSC A/85). *Only turn down* never raises the level; for
stems, *Same gain for every stem* applies the master mix's gain to all of
them, so they still add up to the mix. **Limit true peak** works with or
without normalizing. When a target or a ceiling is set, every file is measured
as written (MP3 and Vorbis decoded first) and the results show a pass or a
FAIL with the measured value; *Write a loudness report* puts a text report
beside each file.

**Processing** trims silence at the start or end, and *Seamless loop* folds
the tail back into the start so a game loop repeats without a gap.
**Metadata** writes title, artist, album, track, date, genre, ISRC, comment
and a cover image from the project folder where the format holds them (the
dialog says where it cannot), BWF timecode and loudness in WAV files, and the
project's markers and regions as WAV cue points or AIFF markers.

**After render**, *Add to project* puts the files on new tracks, and *Open
folder when done* (a preference) shows them in the file manager. **Add to
queue** pins a render to the project as it is now. Open **Queue** to review
the jobs and file count. Remove individual jobs, choose **Clear queue** or
press **Render all** to run the list.

## Agents (MCP)

Steppe is built to be driven by an AI agent as well as by hand. `steppe-mcp`
serves the running app's commands as MCP tools over stdio. What an agent
does lands in the same undo history as your own edits. The optional skill
explains how sessions, time coordinates, signal paths and Steppe's
languages work. Full Music Code examples are available separately.

The default engine catalogue has 52 tools. Even with the timeline empty,
`session_describe` can show a modular patch and its routing. `rack_list`
and `module_list` find racks and available modules. `rack_add` creates a
rack with an Out module. `rack_patch` adds modules and cables. `rack_get`
offers a compact graph (`detail: "graph"`) and can trace wiring upstream or
downstream from one module or port, or isolate a feedback loop. `rack_probe`
measures signals.

`music_examples` gives playable Lua scores, `music_write` makes editable items
and `music_list` finds existing scores. The `music.instrument` command can
turn a compatible named voice into a playable track or rack instrument.
`dsp_check` tests a custom instrument or effect without installing it.

The running GUI also exposes `gui_selection` for its selection.
`describe` with no arguments lists the command groups, one line each.
Pass `group` for a group's commands and `command` for one command's full schemas,
errors and examples, or `text` to search names and summaries in any case. Call
other commands with `exec {"command": "fx.patch.list", "args": {"fx": "fx_2"}}`,
or `query` for read-only commands. Dedicated tool definitions leave out result
schemas. `describe` provides them when needed. The Connect buttons use the
default `--tools core`. Optionally, `--tools all` on `steppe-mcp` or
`steppe-engine --mcp` exposes every public command as a dedicated tool.
The plugin sandbox has its own set of dedicated commands.

An agent can look through the studio before making an edit.
For example, `plugin_list {"feature":"reverb"}` finds reverbs.
With Ghyll installed, `query {"command":"plugin.describe","args":{"plugin":"Ghyll","filter":"width"}}`
lists both the width of the room in metres and the stereo width at
the output. This opens a temporary instance. The agent can check a
setting and see the resulting patch without putting anything on your
track or adding a step to Undo. The temporary plug-in runs inside
Steppe unless you set it to run in a bridge. For a sampler you made
with Music, check for `material_hint`. The sampler needs a recording
before you can hear it.

The proxy loads the command index once and fetches descriptions only for the
selected dedicated tools. Use `describe` for other contracts when needed; `exec`
validates through the running application. Use the proxy and application from
the same installation: startup requires exposure metadata in the command index.
After an app restart, the proxy checks the catalogue on the next tool request
and notifies the agent when it changes. If an edit loses its response, inspect
project state before deciding whether to retry it.

Saved `dsp.test` audio and `dsp.preview` pictures use readable, shortened
filenames with a hash when a plugin ID needs escaping or truncation, or ends
in the reserved `-` plus 16 hexadecimal digits suffix. Stock plugin filenames
stay the same. Use the returned `path` to open them; the `plugin` field retains
the full plugin ID.

### Connecting from the app

**Help > Connect an agent…** registers this copy's MCP server with Claude
Code, Codex, Hermes, Antigravity or Pi:

1. Choose the agent and review the command shown.
2. Click **Connect**, or **Copy command** to run it yourself. Copied commands
   are for PowerShell on Windows.
3. Restart or reconnect the agent. Start Steppe before you use the agent.

The result shows the command's exit status and output. If a server of that
name is already registered, check its path in the agent before replacing it.
Pi's `pi mcp add` would replace one silently, so for Pi Connect reads its
`mcp.json` first and leaves an existing `steppe` entry alone.

Connect also links the bundled skill into the agent's user skills folder, as
`steppe/`:

| Agent | Skills folder |
| --- | --- |
| Claude Code | `~/.claude/skills` (or `$CLAUDE_CONFIG_DIR/skills`) |
| Codex | `~/.agents/skills` |
| Hermes | `~/.hermes/skills` (or `$HERMES_HOME/skills`; `%LOCALAPPDATA%\hermes\skills` on Windows) |
| Antigravity | `~/.gemini/config/skills` (`%USERPROFILE%\.gemini\config\skills` on Windows) |
| Pi | `~/.pi/agent/skills` (or `$PI_CODING_AGENT_DIR/skills`; `%USERPROFILE%\.pi\agent\skills` on Windows) |

The dialog shows the path before you click. If a skill of that name is
already there, or in Codex's older `~/.codex/skills` (or `$CODEX_HOME/skills`),
or, for Pi, in the shared `~/.agents/skills` it also reads, Connect leaves it
as it is and says so.

**Help > MCP server…** shows this copy's absolute paths, a headless command
and stdio/JSON instructions for any MCP client. **Help > Download skill…**
copies the bundled skill into a folder you choose, under `steppe/`.
**Download skill link…** creates a symlink (a directory junction on Windows)
instead, which follows updates to the installation; keep the installation in
place when you use one. Use these for other agents, or to replace a skill
that Connect left in place. Replacing an existing skill or link asks first,
and unrelated files and folders are never touched.

On macOS, move Steppe.app into Applications before connecting an agent. If
macOS runs it from a temporary App Translocation location, Help shows how
to restart it from a stable location instead of these controls. See
[Installing Steppe](installing.md#macos-apple-silicon-macos-144) for
clearing quarantine.

### Connecting by hand

The installed MCP adapter and skill are here:

| Platform | `steppe-mcp` | Skill |
| --- | --- | --- |
| Linux | `~/.local/bin/steppe-mcp` (installed) or `bin/steppe-mcp` in the extracted tree | `share/steppe/skill` in the tree |
| macOS | `/Applications/Steppe.app/Contents/MacOS/steppe-mcp` | `Steppe.app/Contents/Resources/skill` |
| Windows | `%LOCALAPPDATA%\Programs\Steppe\steppe-mcp.exe` | `skill` in the installation folder |
| Build tree | `build/<preset>/mcp/steppe-mcp` | `build/<preset>/skill/` |

Register the adapter by its absolute path, and link the skill into the
agent's skills folder. For a build tree, from the repository root in a
POSIX shell (Linux or macOS):

```sh
claude mcp add -s user steppe -- "$PWD/build/release/mcp/steppe-mcp"
mkdir -p ~/.claude/skills
ln -s "$PWD/skill" ~/.claude/skills/steppe

codex mcp add steppe -- "$PWD/build/release/mcp/steppe-mcp"
hermes mcp add steppe --command "$PWD/build/release/mcp/steppe-mcp"
agy mcp add steppe -- "$PWD/build/release/mcp/steppe-mcp"
pi mcp add steppe -- "$PWD/build/release/mcp/steppe-mcp"
```

Start Steppe first, then the agent (in Claude Code, `/mcp` reconnects). If
Steppe restarts while the agent runs, the next tool call reconnects by itself.
To drive a second running copy, start it with `steppe --instance NAME` and
pass `--instance NAME` to `steppe-mcp`.

Replace `release` with your build preset (`macos` on macOS). On Windows,
use the app's **Copy command** button for a PowerShell command with this
installation's paths.

Without the GUI, `steppe-engine --mcp` serves the engine's project and audio
commands and can render offline. GUI-only state and actions require the app.
`steppe-engine play FILE --seconds 10` plays a saved project for ten seconds;
add `--backend dummy` to run without an audio device. Numeric options must be
complete numbers, and `--seconds` must be finite and nonnegative. Invalid values
report the option and how to correct it before playback starts.

For headless recording, stop the transport and save the project before closing
an MCP connection or stopping the socket server. Shutdown finishes capture but
does not save the project. Unsaved audio and MIDI recordings can be recovered
(File > Recover unsaved work…, or `project.recover`); other session edits are
lost when the process exits.

MIDI sends, including a rack's Note Out routes, can be recorded by their destination channel. Arm
it in MIDI replace or MIDI overdub mode, then record; loop and punch apply
as for device MIDI. The channel needs no instrument or device input, and a
selected MIDI device can record alongside the rack's notes. An explicit MIDI
record mode records these sends even if audio or a rack Out is selected.

In input record mode, an armed channel whose input is a rack Out records stereo audio through its
input FX, before its own items, inserts and fader. It uses ordinary audio
takes, loop/punch recording and recovery. Disable the live rack feed when
auditioning the recorded item to avoid doubling it.

Recorded filenames use sanitized track names and take numbers. Tracks named
`Vocal` and `vocal` receive distinct take names when recorded together, including
on case-insensitive filesystems.

Audio takes begin as ordinary WAV files and become RF64 automatically above the
32-bit size limit, without interrupting recording. Steppe can import and recover
both formats, including recordings made with the older WAV header layout.

Audio takes keep an append-only placement journal beside each WAV. After a
crash, Project recovery restores loop passes and seeks through the last complete
checkpoint; extra audio bytes are kept without guessing their placement. Stop
keeps a final placement sidecar, and the next successful save/autosave retires
the journal. The loop range at recording start is used for recovery; changing
it during the take has the same limitation as MIDI recording. Punch changes
continue to apply at stop; crash recovery restores the punch from the last
complete recording checkpoint, independently of the current transport punch.
During recording the punch must contain at least one sample and fit the
recording clock; a refused change leaves the range unchanged.

Output recording is not supported yet. If a loaded project has an armed track
in output record mode, recording fails before creating any files. Switch that
track to input mode with `track.set {track: "tr_1", record_mode: "input"}`.

### Other clients and local models

Any MCP client can use the same server. Agents without skill support can
read `skill/SKILL.md` directly. The default `--tools core` keeps the tool list
much smaller than `--tools all`. If you run a local model behind a
harness that sends every tool with each request, give the model a context of
32k tokens or more. llama.cpp's `llama-server` needs `--jinja` to accept
tools.

### Agent transport limits

Control/MCP are local same-user endpoints. RPC queues at most 1,024 pending
requests and 64 MiB globally; excess calls receive `rpc.busy` and should be
retried later. Each peer permits 64 subscriptions. Request IDs are at most 1,024
serialized bytes, and untrusted frames at most 1,000,000 JSON values.

MCP stdio uses a 64 MiB writer reservation: keep reading replies even after
closing stdin. Output backpressure pauses new commands while model service
continues. EOF drains replies before finishing capture/shutdown; an open consumer
that stops reading can defer that completion. Oversized replies return an explicit
error. If a reply is lost, inspect state before repeating an edit: it may have run.

If control-socket startup reports `rpc.path` for the product runtime directory,
choose a writable private directory owned by your user and remove any symlink
or Windows directory junction at that product directory. Steppe refuses these
aliases rather than changing their targets' permissions.
